/* The source reader: a file's lines in reference (fixed) or free format,
 * turned into program text.
 *
 * Fixed format: columns 1-6 are the sequence area and are ignored; column 7
 * is the indicator: '*' and '/' make a comment line, 'D' a debugging line
 * (program text only WITH DEBUGGING MODE or -fdebugging-line), '-' a
 * continuation line; the program text is in columns 8-72 and columns 73-80
 * (the identification area) are ignored.  A continuation line continues the
 * word or literal the previous line ended with: an open literal runs to
 * column 72 and resumes after the first quote of the continuation line; a
 * word resumes at its first nonblank character.
 *
 * Free format: the whole line is program text.
 *
 * In free format a line whose first nonblank character is '*' is a comment,
 * in fixed format one with '*' in column 8 (an extension: area A, where no
 * statement starts).
 * In both, "*>" starts a comment that runs to the end of the line, and a
 * line starting with ">>SOURCE [FORMAT] [IS] FIXED|FREE" switches the format
 * of the lines that follow.  Tabs advance to the next multiple of 8 columns.
 *
 * Without -fixed or -free the format is chosen per file: fixed when every
 * line has blanks or digits in columns 1-6 and a blank or an indicator in
 * column 7, free otherwise.  A fixed-format file has no identification area
 * when one of its program lines runs past column 80, or would be cut at
 * column 72 inside a word (text in both columns 72 and 73) or inside a
 * literal that the next line does not continue, unless at least half of
 * its lines reach column 73 (an identification area on every line): its
 * lines are then read to their end. */
#include "cobcy.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum { TAB_WIDTH = 8, SEQUENCE_COLUMNS = 6, INDICATOR_COLUMN = 6, TEXT_COLUMN = 7, RIGHT_MARGIN = 72, LINE_WIDTH = 80 };

typedef struct line {
    char *text;
    size_t length;
    int number;
} line;

typedef struct builder {
    char *text;
    int *lines;
    bool *debug;
    size_t length;
    size_t capacity;
} builder;

static void put(builder *b, char c, int line_number, bool debug)
{
    if (b->length == b->capacity) {
        b->capacity = b->capacity ? b->capacity * 2 : 4096;
        b->text = xrealloc(b->text, b->capacity + 1);
        b->lines = xrealloc(b->lines, (b->capacity + 1) * sizeof *b->lines);
        b->debug = xrealloc(b->debug, (b->capacity + 1) * sizeof *b->debug);
    }
    b->text[b->length] = c;
    b->lines[b->length] = line_number;
    b->debug[b->length] = debug;
    b->length++;
}

static char *read_file(const char *path, size_t *size)
{
    FILE *in = fopen(path, "rb");
    if (!in)
        return NULL;
    size_t capacity = 65536;
    size_t length = 0;
    char *data = xmalloc(capacity);
    size_t got;
    while ((got = fread(data + length, 1, capacity - length, in)) > 0) {
        length += got;
        if (length == capacity) {
            capacity *= 2;
            data = xrealloc(data, capacity);
        }
    }
    fclose(in);
    *size = length;
    return data;
}

static line *split_lines(const char *data, size_t size, size_t *count)
{
    size_t capacity = 256;
    line *lines = xmalloc(capacity * sizeof *lines);
    *count = 0;
    size_t start = 0;
    int number = 1;
    while (start < size) {
        size_t end = start;
        while (end < size && data[end] != '\n')
            end++;
        size_t raw_end = end;
        if (raw_end > start && data[raw_end - 1] == '\r')
            raw_end--;
        size_t expanded = 0;
        for (size_t i = start; i < raw_end; i++)
            expanded += data[i] == '\t' ? TAB_WIDTH - expanded % TAB_WIDTH : 1;
        char *text = xmalloc(expanded + 1);
        size_t column = 0;
        for (size_t i = start; i < raw_end; i++) {
            if (data[i] == '\t') {
                do
                    text[column++] = ' ';
                while (column % TAB_WIDTH);
            } else
                text[column++] = data[i];
        }
        text[column] = '\0';
        while (column > 0 && text[column - 1] == ' ')
            text[--column] = '\0';
        if (*count == capacity) {
            capacity *= 2;
            lines = xrealloc(lines, capacity * sizeof *lines);
        }
        lines[*count].text = text;
        lines[*count].length = column;
        lines[*count].number = number++;
        (*count)++;
        start = end + 1;
    }
    return lines;
}

static bool is_indicator(char c)
{
    return c == ' ' || c == '*' || c == '/' || c == '-' || c == 'D' || c == 'd';
}

static bool fits_fixed(const line *l)
{
    for (size_t i = 0; i < SEQUENCE_COLUMNS && i < l->length; i++)
        if (l->text[i] != ' ' && (l->text[i] < '0' || l->text[i] > '9'))
            return false;
    return l->length <= INDICATOR_COLUMN || is_indicator(l->text[INDICATOR_COLUMN]);
}

static bool is_comment_indicator(char c)
{
    return c == '*' || c == '/';
}

/* The length of a ">>D" debugging indicator starting `text` (after blanks), and the blank after it: the rest of the
 * line is a debugging line (ISO 2002); 0 when the line has none. */
static size_t debugging_prefix(const char *text, size_t length)
{
    size_t at = 0;
    while (at < length && text[at] == ' ')
        at++;
    if (at + 3 > length || text[at] != '>' || text[at + 1] != '>' || (text[at + 2] != 'D' && text[at + 2] != 'd'))
        return 0;
    if (at + 3 < length && text[at + 3] != ' ')
        return 0;
    return at + 3 < length ? at + 4 : at + 3;
}

/* A directive line: ">>SOURCE [FORMAT] [IS] FIXED|FREE" switches the format;
 * returns true when `text` is a directive (handled or ignored). */
static bool directive(const char *text, source_format *format, const char *file, int number)
{
    while (*text == ' ')
        text++;
    if (text[0] != '>' || text[1] != '>')
        return false;
    char words[4][16];
    int count = 0;
    const char *p = text + 2;
    while (*p && count < 4) {
        while (*p == ' ')
            p++;
        size_t length = 0;
        while (p[length] && p[length] != ' ')
            length++;
        if (!length)
            break;
        size_t copy = length < sizeof words[0] - 1 ? length : sizeof words[0] - 1;
        for (size_t i = 0; i < copy; i++)
            words[count][i] = (char)(p[i] >= 'a' && p[i] <= 'z' ? p[i] - 'a' + 'A' : p[i]);
        words[count][copy] = '\0';
        count++;
        p += length;
    }
    location loc = { file, number };
    if (count && strcmp(words[0], "SOURCE") == 0) {
        for (int i = 1; i < count; i++) {
            if (strcmp(words[i], "FREE") == 0) {
                *format = FORMAT_FREE;
                return true;
            }
            if (strcmp(words[i], "FIXED") == 0) {
                *format = FORMAT_FIXED;
                return true;
            }
        }
    }
    warning_at(loc, "compiler directive ignored");
    return true;
}

/* Whether the margin would cut a program line inside a word (text in
 * both columns 72 and 73) or inside a literal the next line does not
 * continue. */
static bool cut_at_margin(const line *l, const line *next)
{
    if (l->length > LINE_WIDTH || (l->text[RIGHT_MARGIN - 1] != ' ' && l->text[RIGHT_MARGIN] != ' '))
        return true;
    char quote = '\0';
    size_t start = TEXT_COLUMN;
    if (l->text[INDICATOR_COLUMN] == '-') {
        while (start < RIGHT_MARGIN && l->text[start] == ' ')
            start++;
        if (start < RIGHT_MARGIN && (l->text[start] == '"' || l->text[start] == '\''))
            quote = l->text[start++];
    }
    for (size_t i = start; i < RIGHT_MARGIN; i++) {
        char c = l->text[i];
        if (quote) {
            if (c == quote)
                quote = '\0';
        } else if (c == '"' || c == '\'')
            quote = c;
    }
    bool continued = next && next->length > INDICATOR_COLUMN && next->text[INDICATOR_COLUMN] == '-';
    return quote && !continued;
}

/* Appends program text, dropping a floating comment ("*>" outside a literal). */
static void put_text(builder *b, const char *text, size_t length, int number, bool debug, char *quote)
{
    for (size_t i = 0; i < length; i++) {
        char c = text[i];
        if (*quote) {
            if (c == *quote)
                *quote = '\0';
        } else if (c == '"' || c == '\'')
            *quote = c;
        else if (c == '*' && i + 1 < length && text[i + 1] == '>')
            break;
        put(b, c, number, debug);
    }
}

/* A literal still open at the end of a line goes on to column 72, blanks
 * included (the line's own blanks past its last character too). */
static void pad_open_literal(builder *b, const line *l, size_t margin, char quote, bool debug)
{
    if (!quote)
        return;
    for (size_t column = l->length; column < margin && column < RIGHT_MARGIN; column++)
        put(b, ' ', l->number, debug);
}

bool source_read(const char *path, source_format forced, source_text *out)
{
    size_t size;
    char *data = read_file(path, &size);
    if (!data)
        return false;
    size_t count;
    line *lines = split_lines(data, size, &count);
    free(data);

    source_format format = forced;
    size_t margin = RIGHT_MARGIN;
    if (format == FORMAT_AUTO) {
        format = FORMAT_FIXED;
        for (size_t i = 0; i < count && format == FORMAT_FIXED; i++)
            if (!fits_fixed(&lines[i]))
                format = FORMAT_FREE;
        size_t written = 0;
        size_t long_lines = 0;
        bool cut = false;
        for (size_t i = 0; i < count && format == FORMAT_FIXED; i++) {
            const line *l = &lines[i];
            if (l->length <= INDICATOR_COLUMN)
                continue;
            written++;
            if (l->length <= RIGHT_MARGIN)
                continue;
            long_lines++;
            if (!is_comment_indicator(l->text[INDICATOR_COLUMN]) && cut_at_margin(l, i + 1 < count ? &lines[i + 1] : NULL))
                cut = true;
        }
        if (cut && long_lines * 2 < written)
            margin = SIZE_MAX;
    }

    builder b = { 0 };
    char quote = '\0';
    bool previous_debug = false;
    for (size_t i = 0; i < count; i++) {
        line *l = &lines[i];
        if (format == FORMAT_FREE) {
            const char *text = l->text;
            size_t skip = 0;
            while (skip < l->length && text[skip] == ' ')
                skip++;
            quote = '\0';
            put(&b, '\n', l->number, false);
            if (skip < l->length && text[skip] == '*' && !(skip + 1 < l->length && text[skip + 1] == '>'))
                continue;
            size_t debugging = debugging_prefix(text, l->length);
            if (!debugging && directive(text, &format, path, l->number))
                continue;
            put_text(&b, text + debugging, l->length - debugging, l->number, debugging != 0, &quote);
            continue;
        }
        size_t end = l->length < margin ? l->length : margin;
        char indicator = l->length > INDICATOR_COLUMN ? l->text[INDICATOR_COLUMN] : ' ';
        const char *text = l->length > TEXT_COLUMN ? l->text + TEXT_COLUMN : "";
        size_t length = end > TEXT_COLUMN ? end - TEXT_COLUMN : 0;
        bool blank = indicator == ' ';
        for (size_t k = 0; blank && k < length; k++)
            blank = text[k] == ' ';
        /* Comment and blank lines may stand between a literal and its continuation (ISO 1989): they leave it open. */
        if (quote && (is_comment_indicator(indicator) || blank))
            continue;
        if (is_comment_indicator(indicator)) {
            put(&b, '\n', l->number, false);
            continue;
        }
        bool debug = indicator == 'D' || indicator == 'd';
        if (indicator == '-') {
            size_t first = 0;
            while (first < length && text[first] == ' ')
                first++;
            if (quote) {
                if (first < length && (text[first] == '"' || text[first] == '\''))
                    first++;
            } else {
                while (b.length && b.text[b.length - 1] == ' ')
                    b.length--;
            }
            put_text(&b, text + first, length - first, l->number, previous_debug, &quote);
            pad_open_literal(&b, l, margin, quote, previous_debug);
            continue;
        }
        quote = '\0';
        put(&b, '\n', l->number, false);
        if (indicator != ' ' && !debug) {
            location loc = { path, l->number };
            error_at(loc, "invalid indicator '%c' in column 7", indicator);
        }
        size_t debugging = debugging_prefix(text, length);
        if (!debugging && directive(text, &format, path, l->number))
            continue;
        /* cobcy's extension: '*' in column 8 (area A, where no statement
         * starts) also makes a comment line. */
        if (length && text[0] == '*' && !(length > 1 && text[1] == '>'))
            continue;
        debug |= debugging != 0;
        put_text(&b, text + debugging, length - debugging, l->number, debug, &quote);
        previous_debug = debug;
        pad_open_literal(&b, l, margin, quote, debug);
    }
    put(&b, '\n', count ? lines[count - 1].number + 1 : 1, false);
    for (size_t i = 0; i < count; i++)
        free(lines[i].text);
    free(lines);
    out->file = xstrdup(path);
    out->text = b.text;
    out->text[b.length] = '\0';
    out->lines = b.lines;
    out->debug = b.debug;
    out->length = b.length;
    return true;
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static char *try_names(const char *directory, const char *name)
{
    static const char *const extensions[] = { "", ".cpy", ".CPY", ".cbl", ".CBL", ".cob", ".COB" };
    for (size_t e = 0; e < sizeof extensions / sizeof extensions[0]; e++) {
        char *path = directory && *directory ? xprintf("%s/%s%s", directory, name, extensions[e]) : xprintf("%s%s", name, extensions[e]);
        if (exists(path))
            return path;
        free(path);
    }
    return NULL;
}

static char *try_cases(const char *directory, const char *name)
{
    char *found = try_names(directory, name);
    if (found)
        return found;
    char *upper = xstrdup(name);
    for (char *c = upper; *c; c++)
        if (*c >= 'a' && *c <= 'z')
            *c = (char)(*c - 'a' + 'A');
    found = try_names(directory, upper);
    free(upper);
    return found;
}

char *source_find_copybook(const char *name, const char *library, const char *including)
{
    char *full = library ? xprintf("%s/%s", library, name) : xstrdup(name);
    char *found = NULL;
    if (full[0] == '/')
        found = try_cases(NULL, full);
    if (!found) {
        const char *slash = strrchr(including, '/');
        char *directory = slash ? xstrndup(including, (size_t)(slash - including)) : xstrdup(".");
        found = try_cases(directory, full);
        free(directory);
    }
    for (size_t i = 0; !found && i < cobcy_options.copy_path_count; i++)
        found = try_cases(cobcy_options.copy_paths[i], full);
    free(full);
    /* A library that is not a directory: the text name alone. */
    if (!found && library)
        found = source_find_copybook(name, NULL, including);
    return found;
}
