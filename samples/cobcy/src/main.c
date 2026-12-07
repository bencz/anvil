/* cobcy: compiles a COBOL program to assembly for an ANVIL target.  The
 * program links with coblib, the run-time library. */
#include "cobcy.h"

#include <stdlib.h>
#include <string.h>

options cobcy_options = {
    .opt_level = ANVIL_OPT_NONE,
    .print_spool = "/tmp/cobol.prn",
    .print_command = "lpr -h",
};

static const struct {
    const char *name;
    anvil_arch_t arch;
} architectures[] = {
    { "x86_64", ANVIL_ARCH_X86_64 },
    { "x86", ANVIL_ARCH_X86 },
    { "arm64", ANVIL_ARCH_ARM64 },
    { "ppc32", ANVIL_ARCH_PPC32 },
    { "ppc64", ANVIL_ARCH_PPC64 },
    { "ppc64le", ANVIL_ARCH_PPC64LE },
    { "s370", ANVIL_ARCH_S370 },
    { "s370_xa", ANVIL_ARCH_S370_XA },
    { "s390", ANVIL_ARCH_S390 },
    { "zarch", ANVIL_ARCH_ZARCH },
};

static anvil_arch_t host_architecture(void)
{
#if defined(__aarch64__)
    return ANVIL_ARCH_ARM64;
#elif defined(__powerpc64__) && defined(__LITTLE_ENDIAN__)
    return ANVIL_ARCH_PPC64LE;
#elif defined(__powerpc64__)
    return ANVIL_ARCH_PPC64;
#elif defined(__powerpc__)
    return ANVIL_ARCH_PPC32;
#elif defined(__i386__)
    return ANVIL_ARCH_X86;
#elif defined(__x86_64__)
    return ANVIL_ARCH_X86_64;
#elif defined(__s390x__)
    return ANVIL_ARCH_ZARCH;
#else
    return ANVIL_ARCH_NONE;
#endif
}

static void usage(FILE *out)
{
    fprintf(out, "Usage: cobcy [options] program.cob\n"
                 "Options:\n"
                 "  -o <file>             output assembly (default: the source name with .s)\n"
                 "  -arch=<arch>          target: x86_64, x86, arm64, ppc32, ppc64, ppc64le,\n"
                 "                        s370, s370_xa, s390, zarch (default: the host)\n"
                 "  -mcpu=<cpu>           CPU model of the target (default: the target's)\n"
                 "  -O0 -O1 -O2 -O3       optimization level (default: -O0)\n"
                 "  -print-spool=<file>   the file PRINTER output goes to (default: /tmp/cobol.prn)\n"
                 "  -print-command=<cmd>  command run on the spool when it closes (default: lpr -h;\n"
                 "                        empty: none, and the spool is kept)\n"
                 "  -dump-ir              print the ANVIL IR on standard error\n");
}

static bool parse_architecture(const char *name)
{
    for (size_t i = 0; i < sizeof architectures / sizeof architectures[0]; i++) {
        if (strcmp(name, architectures[i].name) == 0) {
            cobcy_options.arch = architectures[i].arch;
            return true;
        }
    }
    fprintf(stderr, "cobcy: unknown architecture '%s'\n", name);
    return false;
}

static bool parse_arguments(int argc, char **argv)
{
    cobcy_options.arch = host_architecture();
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "-o") == 0 && i + 1 < argc)
            cobcy_options.output = argv[++i];
        else if (strncmp(arg, "-arch=", 6) == 0) {
            if (!parse_architecture(arg + 6))
                return false;
        } else if (strncmp(arg, "-mcpu=", 6) == 0)
            cobcy_options.cpu = arg + 6;
        else if (strcmp(arg, "-O0") == 0)
            cobcy_options.opt_level = ANVIL_OPT_NONE;
        else if (strcmp(arg, "-O1") == 0)
            cobcy_options.opt_level = ANVIL_OPT_BASIC;
        else if (strcmp(arg, "-O2") == 0)
            cobcy_options.opt_level = ANVIL_OPT_STANDARD;
        else if (strcmp(arg, "-O3") == 0)
            cobcy_options.opt_level = ANVIL_OPT_AGGRESSIVE;
        else if (strncmp(arg, "-print-spool=", 13) == 0)
            cobcy_options.print_spool = arg + 13;
        else if (strncmp(arg, "-print-command=", 15) == 0)
            cobcy_options.print_command = arg + 15;
        else if (strcmp(arg, "-dump-ir") == 0)
            cobcy_options.dump_ir = true;
        else if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            usage(stdout);
            exit(EXIT_SUCCESS);
        } else if (arg[0] == '-') {
            fprintf(stderr, "cobcy: unknown option '%s'\n", arg);
            return false;
        } else if (!cobcy_options.source)
            cobcy_options.source = arg;
        else {
            fprintf(stderr, "cobcy: more than one source file\n");
            return false;
        }
    }
    if (!cobcy_options.source) {
        usage(stderr);
        return false;
    }
    if (cobcy_options.arch == ANVIL_ARCH_NONE) {
        fprintf(stderr, "cobcy: unknown host architecture: give -arch=\n");
        return false;
    }
    return true;
}

static char *default_output(const char *source)
{
    const char *base = strrchr(source, '/');
    base = base ? base + 1 : source;
    const char *dot = strrchr(base, '.');
    size_t length = dot ? (size_t)(dot - base) : strlen(base);
    char *output = xcalloc(length + 3, 1);
    memcpy(output, base, length);
    strcpy(output + length, ".s");
    return output;
}

int main(int argc, char **argv)
{
    if (!parse_arguments(argc, argv))
        return EXIT_FAILURE;
    char *output = NULL;
    if (!cobcy_options.output)
        cobcy_options.output = output = default_output(cobcy_options.source);
    yyin = fopen(cobcy_options.source, "r");
    if (!yyin) {
        fprintf(stderr, "cobcy: cannot open '%s'\n", cobcy_options.source);
        free(output);
        return EXIT_FAILURE;
    }
    bool ok = codegen_init();
    if (ok)
        ok = yyparse() == 0 && !cob_error_occurred();
    ok = codegen_finish() && ok;
    fclose(yyin);
    yylex_destroy();
    clear_stack();
    symbols_free();
    free(output);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
