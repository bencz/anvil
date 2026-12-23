/* The assembly text of a file without its debug information
 * (asm_strip_debug), on standard output: compiled with debug information
 * and stripped, a program's text must be its text compiled without.  The
 * shell harnesses build it with the host C compiler.
 *
 * Usage: strip_debug FILE */
#include "asm_text.h"

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: strip_debug FILE\n");
        return 2;
    }
    FILE *file = fopen(argv[1], "rb");
    if (!file) {
        perror(argv[1]);
        return 1;
    }
    size_t length = 0, capacity = 1 << 16;
    char *text = malloc(capacity);
    size_t read = 0;
    while (text && (read = fread(text + length, 1, capacity - length - 1, file)) > 0) {
        length += read;
        if (capacity - length - 1 == 0) {
            char *grown = realloc(text, capacity * 2);
            if (!grown) {
                free(text);
                text = NULL;
                break;
            }
            text = grown;
            capacity *= 2;
        }
    }
    bool failed = !text || ferror(file);
    fclose(file);
    if (failed) {
        free(text);
        fprintf(stderr, "strip_debug: cannot read %s\n", argv[1]);
        return 1;
    }
    text[length] = '\0';
    char *stripped = asm_strip_debug(text);
    free(text);
    if (!stripped || fputs(stripped, stdout) < 0) {
        free(stripped);
        return 1;
    }
    free(stripped);
    return 0;
}
