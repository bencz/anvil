/* Memory, growable arrays and diagnostics. */
#include "cobcy.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static int errors;

static void out_of_memory(void)
{
    fprintf(stderr, "cobcy: out of memory\n");
    exit(EXIT_FAILURE);
}

void *xmalloc(size_t size)
{
    void *memory = malloc(size ? size : 1);
    if (!memory)
        out_of_memory();
    return memory;
}

void *xcalloc(size_t count, size_t size)
{
    void *memory = calloc(count ? count : 1, size ? size : 1);
    if (!memory)
        out_of_memory();
    return memory;
}

void *xrealloc(void *memory, size_t size)
{
    void *grown = realloc(memory, size ? size : 1);
    if (!grown)
        out_of_memory();
    return grown;
}

char *xstrdup(const char *text)
{
    return xstrndup(text, strlen(text));
}

char *xstrndup(const char *text, size_t length)
{
    char *copy = xmalloc(length + 1);
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

char *xprintf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int length = vsnprintf(NULL, 0, format, args);
    va_end(args);
    char *text = xmalloc((size_t)length + 1);
    va_start(args, format);
    vsnprintf(text, (size_t)length + 1, format, args);
    va_end(args);
    return text;
}

void vec_push(vec *v, void *item)
{
    if (v->count == v->capacity) {
        v->capacity = v->capacity ? v->capacity * 2 : 4;
        v->items = xrealloc(v->items, v->capacity * sizeof *v->items);
    }
    v->items[v->count++] = item;
}

static void report(location loc, const char *kind, const char *format, va_list args)
{
    if (loc.file)
        fprintf(stderr, "%s:%d: %s: ", loc.file, loc.line, kind);
    else
        fprintf(stderr, "cobcy: %s: ", kind);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
}

void error_at(location loc, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    report(loc, "error", format, args);
    va_end(args);
    errors++;
}

void warning_at(location loc, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    report(loc, "warning", format, args);
    va_end(args);
}

_Noreturn void fatal_error(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    location nowhere = { NULL, 0 };
    report(nowhere, "error", format, args);
    va_end(args);
    exit(EXIT_FAILURE);
}

int error_count(void)
{
    return errors;
}
