/* The console, sequential files, the record I/O of relative and indexed
 * files, and the field-level READ, WRITE, ACCEPT and DISPLAY routines. */
#include "cob_internal.h"

enum { STREAM_BUFFER = 4096, KEY_MAX = 256 };

typedef struct stream {
    int fd;
    bool writing;
    bool eof;
    uint32_t start;
    uint32_t end;
    unsigned char buffer[STREAM_BUFFER];
} stream;

typedef enum file_kind {
    KIND_CONSOLE,
    KIND_SEQUENTIAL,
    KIND_DBF
} file_kind;

/* The console reads `in` and writes `out`; a sequential file uses `out`
 * both ways. */
struct cob_file {
    const cob_file_desc *desc;
    file_kind kind;
    int32_t mode;
    stream in;
    stream out;
    cob_dbf dbf;
    cob_index index;
    unsigned char *record;
    int32_t cursor;
    /* Between a record's begin and end: its fields are padded to their
     * pictures' width when written, and for a sequential file `line_ended`
     * says the record's line is consumed (its other fields read blank). */
    bool in_record;
    bool line_ended;
    bool at_end;
    /* The record a sequential READ reads next, and the record last read or
     * written (-1 when none). */
    uint32_t next_record;
    int64_t current_record;
    int64_t target_record;
    bool key_set;
    int64_t key_number;
    int32_t key_length;
    unsigned char key[KEY_MAX];
    cob_file *next_open;
};

static cob_file console = {
    .kind = KIND_CONSOLE,
    .in = { .fd = COB_OS_STDIN },
    .out = { .fd = COB_OS_STDOUT, .writing = true },
};
static cob_file *open_files;

static void stream_flush(stream *s)
{
    if (s->writing && s->end > 0) {
        cob_os_write(s->fd, s->buffer, s->end);
        s->end = 0;
    }
}

/* A stream used both ways (I-O) drops what it read ahead before writing,
 * and writes out what it buffered before reading. */
static void stream_set_writing(stream *s, bool writing)
{
    if (s->writing == writing)
        return;
    if (writing) {
        if (s->end > s->start)
            cob_os_seek(s->fd, -(int64_t)(s->end - s->start), COB_OS_SEEK_CUR);
        s->start = 0;
        s->end = 0;
    } else
        stream_flush(s);
    s->writing = writing;
}

static void stream_put(stream *s, const char *data, size_t size)
{
    stream_set_writing(s, true);
    for (size_t i = 0; i < size; i++) {
        if (s->end == STREAM_BUFFER)
            stream_flush(s);
        s->buffer[s->end++] = (unsigned char)data[i];
    }
}

static int stream_peek(stream *s)
{
    stream_set_writing(s, false);
    if (s->start == s->end) {
        int64_t got = s->eof ? 0 : cob_os_read(s->fd, s->buffer, STREAM_BUFFER);
        if (got <= 0) {
            s->eof = true;
            return -1;
        }
        s->start = 0;
        s->end = (uint32_t)got;
    }
    return s->buffer[s->start];
}

static int stream_get(stream *s)
{
    int c = stream_peek(s);
    if (c >= 0)
        s->start++;
    return c;
}

static void write_error_text(const char *text)
{
    cob_os_write(COB_OS_STDERR, text, cob_strlen(text));
}

/* What the program wrote before the error reaches its files. */
_Noreturn void cob_runtime_error_name(const char *before, const char *name, const char *after)
{
    for (cob_file *file = open_files; file; file = file->next_open)
        if (file->kind == KIND_SEQUENTIAL)
            stream_flush(&file->out);
    stream_flush(&console.out);
    write_error_text("\nRuntime error:");
    write_error_text(before);
    if (name) {
        write_error_text(name);
        write_error_text(after);
    }
    write_error_text("!\n\n");
    cob_os_exit(1);
}

_Noreturn void cob_runtime_error(const char *message)
{
    cob_runtime_error_name(message, NULL, NULL);
}

cob_file *cob_console(void)
{
    return &console;
}

static cob_file *checked(cob_file *file)
{
    if (!file)
        cob_runtime_error("file is not open");
    return file;
}

static void file_put(cob_file *file, const char *data, size_t size)
{
    switch (checked(file)->kind) {
    case KIND_CONSOLE:
    case KIND_SEQUENTIAL:
        if (file->kind == KIND_SEQUENTIAL && file->mode == COB_OPEN_INPUT)
            cob_runtime_error_name("file '", file->desc->name, "' is not open for output");
        stream_put(&file->out, data, size);
        break;
    case KIND_DBF:
        if (!file->in_record)
            cob_runtime_error_name("file '", file->desc->name, "' is written outside a record");
        for (size_t i = 0; i < size && file->cursor < file->dbf.record_length; i++)
            file->record[file->cursor++] = (unsigned char)data[i];
        break;
    }
}

static int file_get(cob_file *file)
{
    switch (checked(file)->kind) {
    case KIND_CONSOLE:
        stream_flush(&file->out);
        return stream_get(&file->in);
    case KIND_SEQUENTIAL:
        if (file->mode == COB_OPEN_OUTPUT || file->mode == COB_OPEN_EXTEND)
            cob_runtime_error_name("file '", file->desc->name, "' is not open for input");
        return stream_get(&file->out);
    case KIND_DBF:
        if (!file->in_record || file->cursor >= file->dbf.record_length)
            return -1;
        return file->record[file->cursor++];
    }
    return -1;
}

void cob_write_text(cob_file *file, const char *text, int32_t length)
{
    file_put(file, text, (size_t)length);
}

/* The characters a field prints: every picture character but 'v' and 'p',
 * which mark the point and the scale without a position. */
static bool prints(char picture_character)
{
    return picture_character != 'v' && picture_character != 'p';
}

/* A field of a record takes its picture's width: what a field wrote short
 * (an item ending at a NUL) is padded with blanks, so the record's later
 * fields keep their columns. */

static void pad_field(cob_file *file, size_t written, const char *picture)
{
    if (!file->in_record)
        return;
    size_t width = 0;
    for (const char *p = picture; *p; p++)
        width += prints(*p);
    for (; written < width; written++)
        file_put(file, " ", 1);
}

/* An alphanumeric(-edited) item: 'x', 'a' and '9' positions take the next
 * character of the item; 'b' prints a blank, '0' and '/' insert
 * themselves.  The text ends at the item's end or its first NUL. */
void cob_write_alnum(cob_file *file, const char *data, int32_t length, const char *picture)
{
    int32_t next = 0;
    size_t written = 0;
    for (const char *p = picture; *p; p++) {
        char c = *p;
        if (c == 'x' || c == 'a' || c == '9') {
            if (next >= length || !data[next])
                break;
            c = data[next++];
        } else if (c == 'b')
            c = ' ';
        file_put(file, &c, 1);
        written++;
    }
    pad_field(checked(file), written, picture);
}

void cob_write_int(cob_file *file, int64_t value, const char *picture)
{
    char edited[COB_NUMERIC_PICTURE_MAX];
    int32_t length = cob_edit_int(edited, value, picture);
    file_put(file, edited, (size_t)length);
    pad_field(file, (size_t)length, picture);
}

void cob_write_float(cob_file *file, double value, const char *picture)
{
    char edited[COB_NUMERIC_PICTURE_MAX];
    int32_t length = cob_edit_float(edited, value, picture);
    file_put(file, edited, (size_t)length);
    pad_field(file, (size_t)length, picture);
}

static bool is_insertion(char c)
{
    return cob_in_set(c, COB_INSERTION_CHARACTERS);
}

/* Reads one character per printed picture position, up to a newline, a NUL
 * or the end of the file, and keeps those of the positions that are not
 * insertion characters (`all`: every position, for a numeric field to
 * de-edit); the positions not read stay blank.  Returns the number kept.
 * In a sequential file's record or a console ACCEPT (cob_read_begin), the
 * newline or the end of the file ends the line: its remaining fields read
 * blank. */
static int32_t read_positions(cob_file *file, char *data, int32_t capacity, const char *picture, bool all)
{
    int32_t positions = 0;
    for (const char *p = picture; *p; p++)
        if (prints(*p) && (all || !is_insertion(*p)))
            positions++;
    if (positions > capacity)
        positions = capacity;
    cob_fill(data, ' ', (size_t)positions);
    bool line = checked(file)->kind != KIND_DBF && file->in_record;
    if (line && file->line_ended)
        return positions;
    int32_t next = 0;
    for (const char *p = picture; *p && next < positions; p++) {
        if (!prints(*p))
            continue;
        int c = file_get(file);
        if (c < 0 || c == '\n')
            file->line_ended = line;
        if (c < 0 || c == '\n' || c == '\0')
            break;
        if (all || !is_insertion(*p))
            data[next++] = (char)c;
    }
    return positions;
}

/* A record's numeric field, as cob_edit_int and cob_edit_float print it,
 * de-edited by position: the digits of its digit positions (a blank one is
 * 0; the last COB_INTEGER_DIGITS_MAX kept), insertion characters skipped,
 * a '-', "CR" or "DB" making it negative.  The picture's decimals are the
 * last digits. */
static int64_t de_edit(const char *text, int32_t length, const char *picture)
{
    uint64_t digits = 0;
    bool negative = false;
    cob_picture_walk walk = cob_picture_walk_start(picture);
    int32_t next = 0;
    for (const char *p = picture; *p && next < length; p++) {
        bool digit = cob_picture_digit(&walk, *p);
        if (!prints(*p))
            continue;
        char c = text[next++];
        if (digit)
            digits = cob_append_digit(digits, c >= '0' && c <= '9' ? c : '0');
        negative |= c == '-' || ((*p == 'c' || *p == 'd') && (c == 'C' || c == 'D'));
    }
    return negative ? -(int64_t)digits : (int64_t)digits;
}

/* A READ that found no record leaves the record area as it was. */
static bool no_record(cob_file *file)
{
    return checked(file)->kind != KIND_CONSOLE && file->at_end;
}

void cob_read_alnum(cob_file *file, char *data, int32_t length, const char *picture)
{
    if (no_record(file))
        return;
    read_positions(file, data, length, picture, false);
}

/* A numeric field of a record (or of a group ACCEPTed from the console)
 * read into an item: de-edited, fitted to the item's picture. */
void cob_read_int(cob_file *file, int64_t *value, const char *picture)
{
    if (no_record(file))
        return;
    char text[COB_NUMERIC_PICTURE_MAX];
    int32_t length = read_positions(file, text, (int32_t)sizeof text, picture, true);
    cob_picture_digits digits = cob_picture_scan(picture);
    *value = cob_fit_int(de_edit(text, length, picture), (int32_t)digits.before, digits.is_signed);
}

void cob_read_float(cob_file *file, double *value, const char *picture)
{
    if (no_record(file))
        return;
    char text[COB_NUMERIC_PICTURE_MAX];
    int32_t length = read_positions(file, text, (int32_t)sizeof text, picture, true);
    cob_picture_digits digits = cob_picture_scan(picture);
    double number = (double)de_edit(text, length, picture) / cob_power_of_ten((int32_t)digits.after);
    *value = cob_fit_float(number, (int32_t)digits.before, (int32_t)digits.after, digits.is_signed);
}

/* One console input line, up to its newline or the end of the input, the
 * first `capacity` characters kept. */
static int32_t read_console_line(char *data, int32_t capacity)
{
    int32_t length = 0;
    for (int c = file_get(&console); c >= 0 && c != '\n'; c = file_get(&console))
        if (length < capacity)
            data[length++] = (char)c;
    return length;
}

/* ACCEPT of a numeric item: its line read as a MOVE of an alphanumeric item
 * reads it (cob_parse_int, cob_parse_float), fitted to the item. */
void cob_accept_int(int64_t *value, const char *picture)
{
    char text[COB_NUMERIC_PICTURE_MAX];
    int32_t length = read_console_line(text, (int32_t)sizeof text);
    cob_picture_digits digits = cob_picture_scan(picture);
    *value = cob_fit_int(cob_parse_int(text, length), (int32_t)digits.before, digits.is_signed);
}

void cob_accept_float(double *value, const char *picture)
{
    char text[COB_NUMERIC_PICTURE_MAX];
    int32_t length = read_console_line(text, (int32_t)sizeof text);
    cob_picture_digits digits = cob_picture_scan(picture);
    *value = cob_fit_float(cob_parse_float(text, length), (int32_t)digits.before, (int32_t)digits.after, digits.is_signed);
}

static bool organization_is_dbf(int32_t organization)
{
    return organization == COB_ORG_RELATIVE || organization == COB_ORG_INDEXED;
}

static void open_sequential(cob_file *file, int32_t mode)
{
    static const int flags[] = {
        [COB_OPEN_INPUT] = COB_OS_READ,
        [COB_OPEN_OUTPUT] = COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE,
        [COB_OPEN_EXTEND] = COB_OS_WRITE | COB_OS_CREATE | COB_OS_APPEND,
        [COB_OPEN_IO] = COB_OS_READ | COB_OS_WRITE,
    };
    file->kind = KIND_SEQUENTIAL;
    file->out.fd = cob_os_open(file->desc->name, flags[mode]);
    file->out.writing = mode != COB_OPEN_INPUT;
    if (file->out.fd < 0)
        cob_runtime_error_name("could not open file '", file->desc->name, "'");
}

static void open_dbf(cob_file *file, int32_t mode)
{
    const cob_file_desc *desc = file->desc;
    bool indexed = desc->organization == COB_ORG_INDEXED;
    file->kind = KIND_DBF;
    bool exists = cob_os_exists(desc->name);
    if (mode == COB_OPEN_INPUT || mode == COB_OPEN_IO) {
        if (!exists)
            cob_runtime_error_name("file '", desc->name, "' does not exist");
    }
    if (mode == COB_OPEN_OUTPUT || !exists) {
        if (!cob_dbf_create(&file->dbf, desc->name, desc->record_signature))
            cob_runtime_error_name("could not create data file '", desc->name, "'");
        if (indexed)
            cob_index_create(&file->index, desc->index_name);
    } else {
        if (!cob_dbf_open(&file->dbf, desc->name, mode != COB_OPEN_INPUT))
            cob_runtime_error_name("could not open data file '", desc->name, "'");
        uint32_t record_length;
        if (cob_dbf_encode_fields(NULL, desc->record_signature, &record_length) <= 0 ||
            record_length != file->dbf.record_length)
            cob_runtime_error_name("the records of '", desc->name, "' do not match the file description");
        if (indexed && !cob_index_load(&file->index, desc->index_name))
            cob_runtime_error_name("could not open index file '", desc->index_name, "'");
    }
    file->record = cob_alloc(file->dbf.record_length);
    file->current_record = -1;
}

void cob_open(cob_file **slot, const cob_file_desc *desc, int32_t mode)
{
    if (*slot)
        cob_runtime_error_name("file '", desc->name, "' is already open");
    if (mode < COB_OPEN_INPUT || mode > COB_OPEN_IO)
        cob_runtime_error("invalid OPEN mode");
    cob_file *file = cob_alloc(sizeof *file);
    file->desc = desc;
    file->mode = mode;
    if (organization_is_dbf(desc->organization))
        open_dbf(file, mode);
    else
        open_sequential(file, mode);
    file->next_open = open_files;
    open_files = file;
    *slot = file;
}

static void close_file(cob_file *file)
{
    const cob_file_desc *desc = file->desc;
    if (file->kind == KIND_DBF) {
        if (desc->organization == COB_ORG_INDEXED) {
            if (!cob_index_save(&file->index))
                cob_runtime_error_name("could not write index file '", desc->index_name, "'");
            cob_index_free(&file->index);
        }
        cob_dbf_close(&file->dbf);
        cob_os_free(file->record);
    } else {
        stream_flush(&file->out);
        cob_os_close(file->out.fd);
    }
    if (desc->print_command && desc->print_command[0]) {
        size_t command_length = cob_strlen(desc->print_command);
        size_t name_length = cob_strlen(desc->name);
        char *command = cob_alloc(command_length + name_length + 2);
        cob_copy(command, desc->print_command, command_length);
        command[command_length] = ' ';
        cob_copy(command + command_length + 1, desc->name, name_length);
        if (cob_os_system(command) == 0)
            cob_os_remove(desc->name);
        cob_os_free(command);
    }
    cob_os_free(file);
}

void cob_close(cob_file **slot)
{
    cob_file *file = *slot;
    if (!file)
        cob_runtime_error("CLOSE of a file that is not open");
    for (cob_file **link = &open_files; *link; link = &(*link)->next_open) {
        if (*link == file) {
            *link = file->next_open;
            break;
        }
    }
    *slot = NULL;
    close_file(file);
}

void cob_finish(void)
{
    while (open_files) {
        cob_file *file = open_files;
        open_files = file->next_open;
        close_file(file);
    }
    stream_flush(&console.out);
}

_Noreturn void cob_stop_run(void)
{
    cob_finish();
    cob_os_exit(0);
}

void cob_set_key_int(cob_file *file, int64_t value, const char *picture)
{
    checked(file);
    if (file->desc->organization == COB_ORG_INDEXED) {
        char edited[COB_NUMERIC_PICTURE_MAX];
        cob_set_key_alnum(file, edited, cob_edit_int(edited, value, picture));
        return;
    }
    file->key_number = value;
    file->key_set = true;
}

void cob_set_key_alnum(cob_file *file, const char *data, int32_t length)
{
    checked(file);
    if (length > KEY_MAX)
        cob_runtime_error_name("record key of '", file->desc->name, "' too long");
    cob_copy(file->key, data, (size_t)length);
    file->key_length = length;
    file->key_set = true;
}

/* The record the key designates, or -1. */
static int64_t keyed_record(cob_file *file)
{
    if (!file->key_set)
        cob_runtime_error_name("no record key set for '", file->desc->name, "'");
    if (file->desc->organization == COB_ORG_INDEXED)
        return cob_index_lookup(&file->index, file->key, file->key_length);
    if (file->key_number < 1 || (uint64_t)file->key_number > file->dbf.records)
        return -1;
    return file->key_number - 1;
}

static bool random_access(const cob_file *file)
{
    return file->desc->access != COB_ACCESS_SEQUENTIAL;
}

static void start_record(cob_file *file, int64_t target)
{
    if (file->mode == COB_OPEN_INPUT)
        cob_runtime_error_name("file '", file->desc->name, "' is not open for output");
    cob_fill(file->record, ' ', file->dbf.record_length);
    file->cursor = 1;
    file->in_record = true;
    file->target_record = target;
}

void cob_write_begin(cob_file *file)
{
    if (checked(file)->kind != KIND_DBF) {
        file->in_record = true;
        return;
    }
    uint32_t target = file->dbf.records;
    if (file->desc->organization == COB_ORG_INDEXED) {
        if (file->mode == COB_OPEN_INPUT)
            cob_runtime_error_name("file '", file->desc->name, "' is not open for output");
        if (!file->key_set)
            cob_runtime_error_name("no record key set for '", file->desc->name, "'");
        if (!cob_index_insert(&file->index, file->key, file->key_length, target))
            cob_runtime_error_name("duplicate record key in '", file->desc->name, "'");
    }
    start_record(file, target);
}

/* The compiler rejects REWRITE of a sequential file. */
void cob_rewrite_begin(cob_file *file)
{
    if (checked(file)->kind != KIND_DBF)
        cob_runtime_error_name("REWRITE of the sequential file '", file->desc->name, "'");
    int64_t target = random_access(file) ? keyed_record(file) : file->current_record;
    if (target < 0)
        cob_runtime_error_name("no record to rewrite in '", file->desc->name, "'");
    start_record(file, target);
}

void cob_write_end(cob_file *file)
{
    checked(file);
    if (file->kind != KIND_DBF) {
        file_put(file, "\n", 1);
        file->in_record = false;
        return;
    }
    file->in_record = false;
    if (!cob_dbf_write(&file->dbf, (uint32_t)file->target_record, file->record))
        cob_runtime_error_name("could not write a record of '", file->desc->name, "'");
    file->current_record = file->target_record;
}

/* A sequential READ is at end when no character is left where it starts. */
static void begin_line(cob_file *file)
{
    if (file->mode == COB_OPEN_OUTPUT || file->mode == COB_OPEN_EXTEND)
        cob_runtime_error_name("file '", file->desc->name, "' is not open for input");
    file->at_end = stream_peek(&file->out) < 0;
    file->line_ended = file->at_end;
    file->in_record = true;
}

/* A READ, or an ACCEPT from the console: one line, the fields after its
 * end blank, the rest of a long line skipped at cob_read_end. */
void cob_read_begin(cob_file *file)
{
    if (checked(file)->kind == KIND_CONSOLE) {
        file->line_ended = false;
        file->in_record = true;
        return;
    }
    if (file->kind != KIND_DBF) {
        begin_line(file);
        return;
    }
    int64_t target;
    if (random_access(file))
        target = keyed_record(file);
    else {
        target = -1;
        while (file->next_record < file->dbf.records) {
            if (!cob_dbf_read(&file->dbf, file->next_record, file->record))
                cob_runtime_error_name("could not read a record of '", file->desc->name, "'");
            if (file->record[0] != '*') {
                target = file->next_record;
                break;
            }
            file->next_record++;
        }
    }
    file->at_end = target < 0;
    file->in_record = !file->at_end;
    file->cursor = 1;
    if (file->at_end)
        return;
    if (!cob_dbf_read(&file->dbf, (uint32_t)target, file->record))
        cob_runtime_error_name("could not read a record of '", file->desc->name, "'");
    file->current_record = target;
}

/* A sequential record ends with its line: what the fields left of it, and
 * the newline, are consumed. */
void cob_read_end(cob_file *file)
{
    checked(file);
    file->in_record = false;
    if (file->kind != KIND_DBF) {
        while (!file->line_ended) {
            int c = file_get(file);
            file->line_ended = c < 0 || c == '\n';
        }
        return;
    }
    if (!file->at_end)
        file->next_record = (uint32_t)file->current_record + 1;
}

int32_t cob_at_end(cob_file *file)
{
    checked(file);
    if (file->kind == KIND_CONSOLE)
        return file->in.eof;
    return file->at_end;
}
