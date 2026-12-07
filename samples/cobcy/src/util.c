/* Diagnostics, memory and the token stack. */
#include "cobcy.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static bool error_occurred;

static void report(const char *kind, const char *format, va_list args)
{
    fprintf(stderr, "%s:%d: %s: ", cobcy_options.source, current_line, kind);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
}

void cob_error(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    report("error", format, args);
    va_end(args);
    error_occurred = true;
}

void cob_warning(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    report("warning", format, args);
    va_end(args);
}

void sem_not_implemented(const char *what)
{
    cob_warning("%s is not implemented and is ignored", what);
}

bool cob_error_occurred(void)
{
    return error_occurred;
}

static void out_of_memory(void)
{
    fputs("cobcy: out of memory\n", stderr);
    exit(EXIT_FAILURE);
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
    memory = realloc(memory, size ? size : 1);
    if (!memory)
        out_of_memory();
    return memory;
}

char *xstrdup(const char *text)
{
    size_t length = strlen(text) + 1;
    char *copy = xcalloc(length, 1);
    memcpy(copy, text, length);
    return copy;
}

static stack_entry *stack;
static size_t stack_count;
static size_t stack_capacity;

static stack_entry *push_entry(stack_kind kind)
{
    if (stack_count == stack_capacity) {
        stack_capacity = stack_capacity ? stack_capacity * 2 : 32;
        stack = xrealloc(stack, stack_capacity * sizeof *stack);
    }
    stack_entry *entry = &stack[stack_count++];
    memset(entry, 0, sizeof *entry);
    entry->kind = kind;
    return entry;
}

void push_token(stack_kind kind)
{
    stack_entry *entry = push_entry(kind);
    switch (kind) {
    case SE_INTEGER:
        entry->ival = scanner_integer;
        entry->text = xstrdup(scanner_text);
        break;
    case SE_FLOAT:
        entry->fval = scanner_float;
        entry->text = xstrdup(scanner_text);
        break;
    case SE_STRING:
    case SE_IDENTIFIER:
    case SE_PICTURE:
        entry->text = xstrdup(scanner_text);
        break;
    default:
        break;
    }
}

void push_text(stack_kind kind, const char *text, int64_t value)
{
    stack_entry *entry = push_entry(kind);
    entry->text = xstrdup(text);
    entry->ival = value;
}

void push_operator(operator_kind op)
{
    push_entry(SE_OPERATOR)->op = op;
}

stack_entry *top_token(void)
{
    return stack_count ? &stack[stack_count - 1] : NULL;
}

stack_entry pop_token(void)
{
    if (!stack_count) {
        stack_entry error = { .kind = SE_ERROR };
        return error;
    }
    return stack[--stack_count];
}

stack_entry *pop_list(size_t *count)
{
    size_t mark = stack_count;
    while (mark > 0 && stack[mark - 1].kind != SE_MARK)
        mark--;
    *count = stack_count - mark;
    stack_entry *list = xcalloc(*count, sizeof *list);
    memcpy(list, stack + mark, *count * sizeof *list);
    stack_count = mark ? mark - 1 : 0;
    return list;
}

void free_token(stack_entry *entry)
{
    free(entry->text);
    entry->text = NULL;
}

void free_list(stack_entry *list, size_t count)
{
    for (size_t i = 0; i < count; i++)
        free_token(&list[i]);
    free(list);
}

void clear_stack(void)
{
    while (stack_count)
        free_token(&stack[--stack_count]);
    free(stack);
    stack = NULL;
    stack_capacity = 0;
}
