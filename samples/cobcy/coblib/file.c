/* The console, DISPLAY and ACCEPT, the file statements and their FILE
 * STATUS codes, sequential, line sequential and print files, and the run's
 * end and fatal errors.  Relative and indexed files are tables (cob_rdd.h). */
#include "io.h"

enum { ACCEPT_LINE = 8192 };

static cob_file console_out = { .kind = COB_KIND_CONSOLE, .stream = { .fd = COB_OS_STDOUT, .writing = true } };
static cob_file console_err = { .kind = COB_KIND_CONSOLE, .stream = { .fd = COB_OS_STDERR, .writing = true } };
static cob_stream console_in = { .fd = COB_OS_STDIN };
static cob_file *open_files;

void cob_stream_init(cob_stream *s, int fd, bool writing)
{
    s->fd = fd;
    s->writing = writing;
    s->eof = false;
    s->error = 0;
    s->start = 0;
    s->end = 0;
    s->position = 0;
}

void cob_stream_flush(cob_stream *s)
{
    if (s->writing && s->end > 0) {
        int64_t written = cob_os_write(s->fd, s->buffer, s->end);
        if (written != (int64_t)s->end && !s->error)
            s->error = written == COB_OS_FULL ? COB_STATUS_FULL : COB_STATUS_PERMANENT;
        s->end = 0;
    }
}

int32_t cob_stream_error(cob_stream *s)
{
    int32_t error = s->error;
    s->error = 0;
    return error;
}

/* Reading ahead moved the descriptor past the logical position: writing
 * starts from the logical position again. */
static void stream_set_writing(cob_stream *s, bool writing)
{
    if (s->writing == writing)
        return;
    if (writing) {
        if (s->end > s->start)
            cob_os_seek(s->fd, s->position, COB_OS_SEEK_SET);
        s->start = 0;
        s->end = 0;
    } else
        cob_stream_flush(s);
    s->writing = writing;
}

void cob_stream_put(cob_stream *s, const void *data, size_t size)
{
    const unsigned char *bytes = data;
    stream_set_writing(s, true);
    while (size > 0) {
        if (s->end == COB_STREAM_BUFFER)
            cob_stream_flush(s);
        size_t room = COB_STREAM_BUFFER - s->end;
        size_t count = size < room ? size : room;
        cob_copy(s->buffer + s->end, bytes, count);
        s->end += (uint32_t)count;
        s->position += (int64_t)count;
        bytes += count;
        size -= count;
    }
}

static bool stream_fill(cob_stream *s)
{
    stream_set_writing(s, false);
    if (s->start < s->end)
        return true;
    if (s->eof)
        return false;
    int64_t got = cob_os_read(s->fd, s->buffer, COB_STREAM_BUFFER);
    if (got <= 0) {
        /* A failed read is no end of file: the statement reports it (cob_stream_error). */
        if (got < 0)
            s->error = COB_STATUS_PERMANENT;
        s->eof = true;
        return false;
    }
    s->start = 0;
    s->end = (uint32_t)got;
    return true;
}

int cob_stream_peek(cob_stream *s)
{
    return stream_fill(s) ? s->buffer[s->start] : -1;
}

int cob_stream_get(cob_stream *s)
{
    if (!stream_fill(s))
        return -1;
    s->position++;
    return s->buffer[s->start++];
}

size_t cob_stream_read(cob_stream *s, void *data, size_t size)
{
    unsigned char *out = data;
    size_t done = 0;
    while (done < size && stream_fill(s)) {
        size_t available = s->end - s->start;
        size_t count = size - done < available ? size - done : available;
        cob_copy(out + done, s->buffer + s->start, count);
        s->start += (uint32_t)count;
        s->position += (int64_t)count;
        done += count;
    }
    return done;
}

bool cob_stream_seek(cob_stream *s, int64_t offset)
{
    cob_stream_flush(s);
    s->start = 0;
    s->end = 0;
    s->eof = false;
    s->position = offset;
    return cob_os_seek(s->fd, offset, COB_OS_SEEK_SET) == offset;
}

const cob_terminal_console *cob_terminal;

void cob_console_flush(void)
{
    cob_stream_flush(&console_out.stream);
}

size_t cob_console_take_input(unsigned char *out, size_t size)
{
    size_t available = console_in.end - console_in.start;
    size_t count = available < size ? available : size;
    cob_copy(out, console_in.buffer + console_in.start, count);
    console_in.start += (uint32_t)count;
    return count;
}

static void write_error_text(const char *text)
{
    cob_os_write(COB_OS_STDERR, text, cob_strlen(text));
}

static void flush_all(void)
{
    for (cob_file *file = open_files; file; file = file->next_open)
        if (file->kind == COB_KIND_RECORD || file->kind == COB_KIND_LINE)
            cob_stream_flush(&file->stream);
    cob_stream_flush(&console_out.stream);
    cob_stream_flush(&console_err.stream);
}

/* What the program wrote before the error reaches its files. */
_Noreturn void cob_runtime_error_name(const char *before, const char *name, const char *after)
{
    if (cob_terminal)
        cob_terminal->end();
    cob_sort_finish();
    flush_all();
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

_Noreturn void cob_fatal(const char *message)
{
    cob_runtime_error_name(message, NULL, NULL);
}

cob_file *cob_console(int32_t which)
{
    return which == 1 ? &console_err : &console_out;
}

static void put(cob_file *file, const void *data, size_t size)
{
    if (file == &console_out && cob_terminal) {
        cob_terminal->write(data, size);
        return;
    }
    if (file == &console_err)
        cob_stream_flush(&console_out.stream);
    cob_stream_put(&file->stream, data, size);
}

void cob_display(cob_file *target, const cob_field *field)
{
    if (!target || target->kind == COB_KIND_KEYED || target->kind == COB_KIND_ABSENT || target->kind == COB_KIND_SORT)
        cob_runtime_error("file is not open");
    switch (field->attr->type) {
    case COB_TYPE_NUMERIC_BINARY:
    case COB_TYPE_NUMERIC_COMP5:
    case COB_TYPE_NUMERIC_PACKED:
    case COB_TYPE_NUMERIC_FLOAT:
    case COB_TYPE_NUMERIC_DOUBLE:
    case COB_TYPE_NUMERIC_DECIMAL:
    case COB_TYPE_POINTER: {
        unsigned char text[COB_DISPLAY_TEXT_MAX];
        int32_t length = cob_display_text(field, text);
        put(target, text, (size_t)length);
        break;
    }
    default:
        put(target, field->data, (size_t)(field->size > 0 ? field->size : 0));
        break;
    }
}

void cob_display_end(cob_file *target, int32_t advance)
{
    if (!target || target->kind == COB_KIND_KEYED || target->kind == COB_KIND_ABSENT || target->kind == COB_KIND_SORT)
        cob_runtime_error("file is not open");
    if (advance)
        put(target, "\n", 1);
    if (target == &console_err)
        cob_stream_flush(&target->stream);
}

static const cob_attr alphanumeric_attr = { COB_TYPE_ALPHANUMERIC, 0, 0, 0, '$', NULL };

int32_t cob_accept(cob_field *field)
{
    cob_stream_flush(&console_out.stream);
    static unsigned char buffer[ACCEPT_LINE];
    int32_t capacity = field->size > ACCEPT_LINE ? field->size : ACCEPT_LINE;
    unsigned char *line = capacity > ACCEPT_LINE ? cob_alloc((size_t)capacity) : buffer;
    int32_t length = 0;
    if (cob_terminal) {
        length = cob_terminal->read_line(line, capacity);
    } else if (cob_stream_peek(&console_in) < 0) {
        length = -1;
    } else {
        for (int c = cob_stream_get(&console_in); c >= 0 && c != '\n'; c = cob_stream_get(&console_in))
            if (length < capacity)
                line[length++] = (unsigned char)c;
        if (length > 0 && line[length - 1] == '\r')
            length--;
    }
    if (length < 0) {
        if (line != buffer)
            cob_free(line);
        return 1;
    }
    cob_field source = { line, &alphanumeric_attr, length };
    cob_move(&source, field);
    if (line != buffer)
        cob_free(line);
    return 0;
}

static void set_status(const cob_file_desc *desc, int32_t status)
{
    if (!desc->status)
        return;
    unsigned char text[2] = { (unsigned char)('0' + status / COB_STATUS_CLASS % 10), (unsigned char)('0' + status % COB_STATUS_CLASS) };
    cob_field source = { text, &alphanumeric_attr, 2 };
    cob_move(&source, desc->status);
}

/* The name the description gives a file: its ASSIGN literal, else its SELECT name. */
static const char *assigned_name(const cob_file_desc *desc)
{
    return desc->assign ? desc->assign : desc->select_name ? desc->select_name : "";
}

static const char *file_name(const cob_file *file, const cob_file_desc *desc)
{
    if (file && file->name[0])
        return file->name;
    return assigned_name(desc);
}

_Noreturn static void status_error(const cob_file *file, const cob_file_desc *desc, int32_t status)
{
    const char *name = file_name(file, desc);
    switch (status) {
    case COB_STATUS_AT_END:
        cob_runtime_error_name("end of file '", name, "'");
    case COB_STATUS_RELATIVE_TOO_LARGE:
        cob_runtime_error_name("relative record number out of range in '", name, "'");
    case COB_STATUS_SEQUENCE:
        cob_runtime_error_name("record key out of sequence in '", name, "'");
    case COB_STATUS_DUPLICATE_KEY:
        cob_runtime_error_name("duplicate record key in '", name, "'");
    case COB_STATUS_NOT_FOUND:
        cob_runtime_error_name("record not found in '", name, "'");
    case COB_STATUS_BOUNDARY:
        cob_runtime_error_name("record number out of range in '", name, "'");
    case COB_STATUS_FULL:
        cob_runtime_error_name("no space left for '", name, "'");
    case COB_STATUS_ABSENT:
        cob_runtime_error_name("file '", name, "' does not exist");
    case COB_STATUS_MODE_DENIED:
        cob_runtime_error_name("could not open file '", name, "'");
    case COB_STATUS_ATTRIBUTES:
        cob_runtime_error_name("file '", name, "' does not match its description");
    case COB_STATUS_ALREADY_OPEN:
        cob_runtime_error_name("file '", name, "' is already open");
    case COB_STATUS_NO_READ:
        cob_runtime_error_name("no record read before REWRITE or DELETE in '", name, "'");
    case COB_STATUS_RECORD_SIZE:
        cob_runtime_error_name("record size out of range for '", name, "'");
    case COB_STATUS_NO_NEXT:
        cob_runtime_error_name("READ after the end of file '", name, "'");
    case COB_STATUS_SHARING:
        cob_runtime_error_name("file '", name, "' is already open through another file");
    case COB_STATUS_NOT_HELD:
        cob_runtime_error_name("a numeric item of the record holds no number the table of '", name, "' can hold");
    case COB_STATUS_NOT_OPEN:
    case COB_STATUS_NOT_INPUT:
    case COB_STATUS_NOT_OUTPUT:
    case COB_STATUS_NOT_I_O:
        if (!file)
            cob_runtime_error("file is not open");
        cob_runtime_error_name("file '", name,
                               status == COB_STATUS_NOT_INPUT    ? "' is not open for input"
                               : status == COB_STATUS_NOT_OUTPUT ? "' is not open for output"
                                                                 : "' is not open for I-O");
    default:
        cob_runtime_error_name("I/O error on '", name, "'");
    }
}

/* Sets the FILE STATUS item and decides whether an unsuccessful status
 * ends the run. */
static int32_t conclude(const cob_file *file, const cob_file_desc *desc, int32_t status, int32_t handled)
{
    set_status(desc, status);
    if (status < COB_STATUS_AT_END || desc->status || (handled & COB_HANDLES_ERROR))
        return status;
    if (file && file->kind != COB_KIND_SORT && (handled & (COB_HANDLES_IN_MODE << file->mode)))
        return status;
    if (status / COB_STATUS_CLASS == COB_STATUS_CLASS_AT_END && (handled & COB_HANDLES_AT_END))
        return status;
    if (status / COB_STATUS_CLASS == COB_STATUS_CLASS_INVALID_KEY && (handled & COB_HANDLES_INVALID_KEY))
        return status;
    status_error(file, desc, status);
}

static void resolve_name(const cob_file_desc *desc, char *name)
{
    const char *source = assigned_name(desc);
    size_t length = cob_strlen(source);
    if (desc->assign_field) {
        source = (const char *)desc->assign_field->data;
        length = (size_t)desc->assign_field->size;
        while (length > 0 && (source[length - 1] == ' ' || source[length - 1] == '\0'))
            length--;
        while (length > 0 && source[0] == ' ') {
            source++;
            length--;
        }
    }
    if (length >= COB_FILE_NAME_MAX)
        length = COB_FILE_NAME_MAX - 1;
    cob_copy(name, source, length);
    name[length] = '\0';
}

/* Closed files are kept for reuse: the freestanding allocator reclaims only
 * the most recent block. */
static cob_file *free_files;

static cob_file *new_file(void)
{
    cob_file *file = free_files;
    if (!file)
        return cob_alloc(sizeof *file);
    free_files = file->next_open;
    cob_fill(file, 0, sizeof *file);
    return file;
}

static void release_file(cob_file *file)
{
    file->next_open = free_files;
    free_files = file;
}

static bool is_keyed(const cob_file_desc *desc)
{
    return desc->organization == COB_ORG_RELATIVE || desc->organization == COB_ORG_INDEXED;
}

static bool is_line(const cob_file_desc *desc)
{
    return desc->organization == COB_ORG_LINE_SEQUENTIAL || (desc->flags & COB_FILE_PRINT);
}

/* Whether a text file ends in a line without its line feed: the next line written after it starts a line of its own. */
static bool last_line_open(const char *name)
{
    int fd = cob_os_open(name, COB_OS_READ);
    if (fd < 0)
        return false;
    unsigned char last = '\n';
    if (cob_os_seek(fd, -1, COB_OS_SEEK_END) >= 0 && cob_os_read(fd, &last, 1) != 1)
        last = '\n';
    cob_os_close(fd);
    return last != '\n';
}

static int32_t open_stream(cob_file *file, int32_t mode, bool exists, bool optional)
{
    int flags = COB_OS_READ;
    int32_t status = 0;
    if (!exists && mode != COB_OPEN_OUTPUT) {
        if (!optional)
            return COB_STATUS_ABSENT;
        status = COB_STATUS_OPTIONAL_ABSENT;
        if (mode == COB_OPEN_INPUT) {
            file->kind = COB_KIND_ABSENT;
            return status;
        }
    }
    switch (mode) {
    case COB_OPEN_OUTPUT:
        flags = COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE;
        break;
    case COB_OPEN_EXTEND:
        flags = COB_OS_WRITE | COB_OS_CREATE | COB_OS_APPEND;
        break;
    case COB_OPEN_IO:
        flags = COB_OS_READ | COB_OS_WRITE | COB_OS_CREATE;
        break;
    default:
        break;
    }
    int fd = cob_os_open(file->name, flags);
    if (fd < 0)
        return COB_STATUS_MODE_DENIED;
    cob_stream_init(&file->stream, fd, mode == COB_OPEN_OUTPUT || mode == COB_OPEN_EXTEND);
    if (mode == COB_OPEN_EXTEND) {
        int64_t end = cob_os_seek(fd, 0, COB_OS_SEEK_END);
        file->stream.position = end > 0 ? end : 0;
    }
    file->kind = is_line(file->desc) ? COB_KIND_LINE : COB_KIND_RECORD;
    file->line_open = file->kind == COB_KIND_LINE && mode == COB_OPEN_EXTEND && exists && last_line_open(file->name);
    file->line_returned = false;
    return status;
}

/* The files closed WITH LOCK: they are not opened again in the run. */
static const cob_file_desc **locked_files;
static size_t locked_capacity;
static size_t locked_count;

static bool is_locked(const cob_file_desc *desc)
{
    for (size_t i = 0; i < locked_count; i++)
        if (locked_files[i] == desc)
            return true;
    return false;
}

int32_t cob_open(cob_file **slot, const cob_file_desc *desc, int32_t mode, int32_t handled)
{
    bool no_rewind = (mode & COB_OPEN_NO_REWIND) != 0;
    mode &= ~COB_OPEN_NO_REWIND;
    if (*slot)
        return conclude(*slot, desc, COB_STATUS_ALREADY_OPEN, handled);
    if (is_locked(desc))
        return conclude(NULL, desc, COB_STATUS_LOCKED, handled);
    if (mode < COB_OPEN_INPUT || mode > COB_OPEN_IO)
        return conclude(NULL, desc, COB_STATUS_PERMANENT, handled);
    cob_file *file = new_file();
    file->desc = desc;
    file->mode = mode;
    resolve_name(desc, file->name);
    bool optional = (desc->flags & COB_FILE_OPTIONAL) != 0;
    bool exists = cob_os_exists(file->name) != 0;
    int32_t status;
    if (is_keyed(desc)) {
        file->kind = COB_KIND_KEYED;
        file->rdd_desc = *desc->rdd;
        file->rdd_desc.name = file->name;
        file->rdd_desc.optional = optional;
        file->rdd_desc.organization = desc->organization;
        file->rdd_desc.access = desc->access;
        file->rdd = NULL;
        status = cob_rdd_open(&file->rdd, &file->rdd_desc, mode);
    } else
        status = open_stream(file, mode, exists, optional);
    if (status >= COB_STATUS_AT_END) {
        release_file(file);
        return conclude(file, desc, status, handled);
    }
    file->next_open = open_files;
    open_files = file;
    *slot = file;
    /* WITH NO REWIND on a medium that has no rewinding: open, status 07. */
    if (no_rewind && status == COB_STATUS_OK)
        status = COB_STATUS_NO_REEL;
    return conclude(file, desc, status, handled);
}

/* The PRINTER spool: "command name" runs after CLOSE, and the file is
 * removed when it succeeds. */
static void run_print_command(const cob_file *file)
{
    const char *command_text = file->desc->print_command;
    if (!command_text || !command_text[0])
        return;
    size_t command_length = cob_strlen(command_text);
    size_t name_length = cob_strlen(file->name);
    char *command = cob_alloc(command_length + name_length + 2);
    cob_copy(command, command_text, command_length);
    command[command_length] = ' ';
    cob_copy(command + command_length + 1, file->name, name_length);
    if (cob_os_system(command) == 0)
        cob_os_remove(file->name);
    cob_free(command);
}

static int32_t close_file(cob_file *file)
{
    int32_t status = 0;
    switch (file->kind) {
    case COB_KIND_LINE:
        if (file->line_open)
            cob_stream_put(&file->stream, "\n", 1);
        cob_stream_flush(&file->stream);
        status = cob_stream_error(&file->stream);
        cob_os_close(file->stream.fd);
        break;
    case COB_KIND_RECORD:
        cob_stream_flush(&file->stream);
        status = cob_stream_error(&file->stream);
        cob_os_close(file->stream.fd);
        break;
    case COB_KIND_KEYED:
        status = cob_rdd_close(&file->rdd);
        break;
    default:
        break;
    }
    run_print_command(file);
    return status;
}

static void unlink_open(cob_file *file)
{
    for (cob_file **link = &open_files; *link; link = &(*link)->next_open) {
        if (*link == file) {
            *link = file->next_open;
            break;
        }
    }
}

int32_t cob_close(cob_file **slot, const cob_file_desc *desc, int32_t options, int32_t handled)
{
    cob_file *file = *slot;
    if (!file || file->kind == COB_KIND_SORT)
        return conclude(NULL, desc, COB_STATUS_NOT_OPEN, handled);
    if (options == COB_CLOSE_REEL)
        return conclude(file, desc, COB_STATUS_NO_REEL, handled);
    bool no_rewind = options == COB_CLOSE_NO_REWIND;
    if (options == COB_CLOSE_LOCK && !is_locked(desc)) {
        void *list = locked_files;
        if (!cob_reserve(&list, &locked_capacity, locked_count + 1, sizeof *locked_files, locked_count * sizeof *locked_files))
            cob_runtime_error("no memory for the files closed WITH LOCK");
        locked_files = list;
        locked_files[locked_count++] = desc;
    }
    unlink_open(file);
    *slot = NULL;
    int32_t status = close_file(file);
    release_file(file);
    /* WITH NO REWIND on a medium that has no rewinding (every file here): closed, status 07. */
    if (no_rewind && status == COB_STATUS_OK)
        status = COB_STATUS_NO_REEL;
    return conclude(file, desc, status, handled);
}

int32_t cob_file_open_mode(cob_file **slot)
{
    return *slot && (*slot)->kind != COB_KIND_SORT ? (*slot)->mode : -1;
}

void cob_finish(void)
{
    if (cob_terminal)
        cob_terminal->end();
    while (open_files) {
        cob_file *file = open_files;
        open_files = file->next_open;
        close_file(file);
    }
    cob_rdd_finish();
    cob_sort_finish();
    cob_stream_flush(&console_out.stream);
    cob_stream_flush(&console_err.stream);
}

_Noreturn void cob_stop_run(int32_t status)
{
    cob_finish();
    cob_os_exit(status);
}

static void set_number(cob_field *field, int64_t value)
{
    if (field)
        cob_set_int(field, value, 0, 0);
}

static int64_t relative_number(const cob_file_desc *desc)
{
    if (!desc->relative_key)
        return 0;
    int64_t value = cob_get_int(desc->relative_key);
    for (int scale = desc->relative_key->attr->scale; scale > 0; scale--)
        value /= 10;
    return value;
}

static bool readable(const cob_file *file)
{
    return cob_mode_reads(file->mode);
}

/* One line into the record area, padded with spaces: 04 when it is longer
 * than the area (the rest is skipped). */
static int32_t read_line(cob_file *file, unsigned char *area, int32_t capacity)
{
    if (cob_stream_peek(&file->stream) < 0)
        return COB_STATUS_AT_END;
    file->last_offset = file->stream.position;
    int32_t length = 0;
    int32_t status = 0;
    for (int c = cob_stream_get(&file->stream); c >= 0 && c != '\n'; c = cob_stream_get(&file->stream)) {
        if (c == '\r' && cob_stream_peek(&file->stream) == '\n')
            continue;
        if (length < capacity)
            area[length++] = (unsigned char)c;
        else
            status = COB_STATUS_LENGTH;
    }
    cob_fill(area + length, ' ', (size_t)(capacity - length));
    file->last_size = length;
    return status;
}

static int32_t read_record(cob_file *file, unsigned char *area, int32_t capacity)
{
    const cob_file_desc *desc = file->desc;
    int32_t status = 0;
    int32_t length = capacity;
    if (desc->flags & COB_FILE_VARIABLE) {
        unsigned char prefix[4];
        size_t got = cob_stream_read(&file->stream, prefix, sizeof prefix);
        if (got == 0)
            return COB_STATUS_AT_END;
        if (got < sizeof prefix)
            return COB_STATUS_PERMANENT;
        uint32_t stored = cob_get_be32(prefix);
        file->last_offset = file->stream.position;
        length = stored < (uint32_t)capacity ? (int32_t)stored : capacity;
        if (cob_stream_read(&file->stream, area, (size_t)length) < (size_t)length)
            return COB_STATUS_PERMANENT;
        for (uint32_t skip = stored - (uint32_t)length; skip > 0; skip--)
            if (cob_stream_get(&file->stream) < 0)
                return COB_STATUS_PERMANENT;
        if (stored > (uint32_t)capacity || (int32_t)stored < desc->record_min)
            status = COB_STATUS_LENGTH;
    } else {
        if (cob_stream_peek(&file->stream) < 0)
            return COB_STATUS_AT_END;
        file->last_offset = file->stream.position;
        length = (int32_t)cob_stream_read(&file->stream, area, (size_t)capacity);
        if (length < capacity)
            status = COB_STATUS_LENGTH;
    }
    cob_fill(area + length, ' ', (size_t)(capacity - length));
    file->last_size = length;
    return status;
}

int32_t cob_read(cob_file **slot, const cob_file_desc *desc, int32_t how, int32_t key, int32_t handled)
{
    cob_file *file = *slot;
    if (!file || file->kind == COB_KIND_SORT)
        return conclude(NULL, desc, COB_STATUS_NOT_INPUT, handled);
    if (!readable(file))
        return conclude(file, desc, COB_STATUS_NOT_INPUT, handled);
    unsigned char *area = desc->record->data;
    int32_t capacity = desc->record->size;
    int32_t status;
    file->read_ok = false;
    if (file->kind == COB_KIND_ABSENT || ((file->kind == COB_KIND_LINE || file->kind == COB_KIND_RECORD) && file->at_end)) {
        status = file->at_end ? COB_STATUS_NO_NEXT : COB_STATUS_AT_END;
        file->at_end = true;
    } else if (file->kind == COB_KIND_LINE || file->kind == COB_KIND_RECORD) {
        status = file->kind == COB_KIND_LINE ? read_line(file, area, capacity) : read_record(file, area, capacity);
        int32_t error = cob_stream_error(&file->stream);
        if (error)
            status = error;
        file->at_end = status == COB_STATUS_AT_END;
    } else {
        int64_t number = 0;
        if (how == COB_READ_KEY)
            status = cob_rdd_read_key(file->rdd, area, key, relative_number(desc));
        else
            status = cob_rdd_read(file->rdd, area, how, &number);
        if (status < COB_STATUS_AT_END && how != COB_READ_KEY && desc->organization == COB_ORG_RELATIVE)
            set_number(desc->relative_key, number);
        file->last_size = cob_rdd_record_length(file->rdd);
    }
    if (status < COB_STATUS_AT_END) {
        file->read_ok = true;
        set_number(desc->record_depending, file->last_size);
    }
    return conclude(file, desc, status, handled);
}

/* A line placed by the ADVANCING phrase: AFTER n starts n lines below the
 * current one (n - 1 line feeds when the last line has already ended), BEFORE
 * n ends the record with n line feeds, PAGE is a form feed, and a WRITE
 * without ADVANCING writes a line of its own. */
static void write_line(cob_file *file, const unsigned char *data, int32_t size, int32_t advancing, int32_t lines)
{
    cob_stream *s = &file->stream;
    if (lines < 0)
        lines = 0;
    /* After BEFORE ADVANCING 0 the device stands at the start of the line it did not leave (`returned`): a record
     * placed on that line (AFTER 0, BEFORE) prints over it, AFTER n goes n lines on from it. */
    bool returned = file->line_returned;
    file->line_returned = false;
    switch (advancing) {
    case COB_ADVANCE_AFTER:
        if (lines == 0 && file->line_open && !returned)
            cob_stream_put(s, "\r", 1);
        for (int32_t i = file->line_open ? 0 : 1; i < lines; i++)
            cob_stream_put(s, "\n", 1);
        cob_stream_put(s, data, (size_t)size);
        file->line_open = true;
        break;
    case COB_ADVANCE_AFTER_PAGE:
        if (file->line_open)
            cob_stream_put(s, "\n", 1);
        cob_stream_put(s, "\f", 1);
        cob_stream_put(s, data, (size_t)size);
        file->line_open = true;
        break;
    case COB_ADVANCE_BEFORE:
        if (file->line_open && !returned)
            cob_stream_put(s, "\n", 1);
        cob_stream_put(s, data, (size_t)size);
        if (lines == 0) {
            /* No advance: back to the start of the same line, which stays open. */
            cob_stream_put(s, "\r", 1);
            file->line_open = true;
            file->line_returned = true;
            break;
        }
        for (int32_t i = 0; i < lines; i++)
            cob_stream_put(s, "\n", 1);
        file->line_open = false;
        break;
    case COB_ADVANCE_BEFORE_PAGE:
        if (file->line_open)
            cob_stream_put(s, "\n", 1);
        cob_stream_put(s, data, (size_t)size);
        cob_stream_put(s, "\n\f", 2);
        file->line_open = false;
        break;
    default:
        if (file->line_open)
            cob_stream_put(s, "\n", 1);
        cob_stream_put(s, data, (size_t)size);
        cob_stream_put(s, "\n", 1);
        file->line_open = false;
        break;
    }
}

static void write_record(cob_file *file, const unsigned char *data, int32_t size)
{
    cob_stream *s = &file->stream;
    int32_t capacity = file->desc->record->size;
    if (file->desc->flags & COB_FILE_VARIABLE) {
        unsigned char prefix[4];
        cob_put_be32(prefix, (uint32_t)size);
        cob_stream_put(s, prefix, sizeof prefix);
        cob_stream_put(s, data, (size_t)size);
        return;
    }
    cob_stream_put(s, data, (size_t)size);
    unsigned char spaces[64];
    cob_fill(spaces, ' ', sizeof spaces);
    for (int32_t pad = capacity - size; pad > 0; pad -= (int32_t)sizeof spaces)
        cob_stream_put(s, spaces, (size_t)(pad < (int32_t)sizeof spaces ? pad : (int32_t)sizeof spaces));
}

static bool size_fits(const cob_file_desc *desc, int32_t size)
{
    return size > 0 && size <= desc->record->size && size >= desc->record_min;
}

int32_t cob_write(cob_file **slot, const cob_file_desc *desc, int32_t size, int32_t advancing, int32_t lines, int32_t handled)
{
    cob_file *file = *slot;
    if (!file || file->kind == COB_KIND_SORT)
        return conclude(NULL, desc, COB_STATUS_NOT_OUTPUT, handled);
    file->read_ok = false;
    const unsigned char *data = desc->record->data;
    if (file->kind == COB_KIND_KEYED) {
        int64_t number = relative_number(desc);
        int32_t status = cob_rdd_write(file->rdd, data, size, &number);
        if (status < COB_STATUS_AT_END && desc->organization == COB_ORG_RELATIVE && desc->access == COB_ACCESS_SEQUENTIAL)
            set_number(desc->relative_key, number);
        return conclude(file, desc, status, handled);
    }
    if (file->mode == COB_OPEN_INPUT || file->mode == COB_OPEN_IO)
        return conclude(file, desc, COB_STATUS_NOT_OUTPUT, handled);
    if (!size_fits(desc, size))
        return conclude(file, desc, COB_STATUS_RECORD_SIZE, handled);
    if (file->kind == COB_KIND_LINE)
        write_line(file, data, size, advancing, lines);
    else
        write_record(file, data, size);
    return conclude(file, desc, cob_stream_error(&file->stream), handled);
}

static int32_t rewrite_stream(cob_file *file, const unsigned char *data, int32_t size)
{
    if (!file->read_ok)
        return COB_STATUS_NO_READ;
    if (size != file->last_size)
        return COB_STATUS_RECORD_SIZE;
    int64_t resume = file->stream.position;
    if (!cob_stream_seek(&file->stream, file->last_offset))
        return COB_STATUS_PERMANENT;
    cob_stream_put(&file->stream, data, (size_t)size);
    cob_stream_flush(&file->stream);
    cob_stream_seek(&file->stream, resume);
    return cob_stream_error(&file->stream);
}

int32_t cob_rewrite(cob_file **slot, const cob_file_desc *desc, int32_t size, int32_t handled)
{
    cob_file *file = *slot;
    if (!file || file->kind == COB_KIND_SORT)
        return conclude(NULL, desc, COB_STATUS_NOT_I_O, handled);
    int32_t status;
    if (file->kind == COB_KIND_KEYED)
        status = cob_rdd_rewrite(file->rdd, desc->record->data, size, relative_number(desc));
    else if (file->mode != COB_OPEN_IO || file->kind == COB_KIND_ABSENT)
        status = COB_STATUS_NOT_I_O;
    else
        status = rewrite_stream(file, desc->record->data, size);
    file->read_ok = false;
    return conclude(file, desc, status, handled);
}

int32_t cob_delete(cob_file **slot, const cob_file_desc *desc, int32_t handled)
{
    cob_file *file = *slot;
    if (!file || file->kind == COB_KIND_SORT)
        return conclude(NULL, desc, COB_STATUS_NOT_I_O, handled);
    int32_t status = file->kind == COB_KIND_KEYED ? cob_rdd_delete(file->rdd, desc->record->data, relative_number(desc)) : COB_STATUS_NOT_I_O;
    file->read_ok = false;
    return conclude(file, desc, status, handled);
}

int32_t cob_start(cob_file **slot, const cob_file_desc *desc, int32_t relation, int32_t key, int32_t length, int32_t handled)
{
    cob_file *file = *slot;
    if (!file || file->kind == COB_KIND_SORT)
        return conclude(NULL, desc, COB_STATUS_NOT_INPUT, handled);
    file->read_ok = false;
    int32_t status = file->kind == COB_KIND_KEYED ? cob_rdd_start(file->rdd, desc->record->data, key, relation, length, relative_number(desc))
                     : readable(file) ? COB_STATUS_PERMANENT : COB_STATUS_NOT_INPUT;
    return conclude(file, desc, status, handled);
}
