/* cobcy: compiles a COBOL source file to assembly for an ANVIL target.  The
 * program links with coblib, the run-time library. */
#include "cobcy.h"
#include "../coblib/cob_internal.h"

#include <stdlib.h>
#include <string.h>

options cobcy_options = {
    .opt_level = ANVIL_OPT_NONE,
};

static const struct {
    const char *name;
    anvil_arch_t arch;
    anvil_abi_t abi;
} architectures[] = {
    { "x86_64", ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT },
    { "x86_64_windows", ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64 },
    { "x86", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT },
    { "arm64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT },
    { "ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT },
    { "ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT },
    { "ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT },
    { "m68k", ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT },
    { "s370", ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT },
    { "s370_xa", ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT },
    { "s390", ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT },
    { "zarch", ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT },
    /* Architecture, system and linkage. */
    { "s370-mvs", ANVIL_ARCH_S370, ANVIL_ABI_MVS_OS },
    { "s370xa-mvs", ANVIL_ARCH_S370_XA, ANVIL_ABI_MVS_OS },
    { "s390-mvs", ANVIL_ARCH_S390, ANVIL_ABI_MVS_OS },
    { "zarch-zos", ANVIL_ARCH_ZARCH, ANVIL_ABI_MVS_OS },
    { "s370-arena", ANVIL_ARCH_S370, ANVIL_ABI_MVS },
    { "s370xa-arena", ANVIL_ARCH_S370_XA, ANVIL_ABI_MVS },
    { "s390-arena", ANVIL_ARCH_S390, ANVIL_ABI_MVS },
    { "zarch-arena", ANVIL_ARCH_ZARCH, ANVIL_ABI_MVS },
};

/* The -arch name of the host's target, as its compiler predefines it (the
 * conditions of tests/platform/host_target.h, which
 * tests/check_host_conditions.py compares with these), or NULL: cobcy has no form
 * for macOS and Linux s390x programs (its zarch is the HLASM form for MVS). */
static const char *host_target(void)
{
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    return "x86_64_windows";
#elif defined(__linux__) && defined(__x86_64__) && !defined(__ILP32__)
    return "x86_64";
#elif defined(__linux__) && defined(__i386__)
    return "x86";
#elif defined(__linux__) && defined(__aarch64__) && !defined(__ILP32__) && !defined(__AARCH64EB__)
    return "arm64";
#elif defined(__linux__) && defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return "ppc64le";
#elif defined(__linux__) && defined(__powerpc64__) && (!defined(_CALL_ELF) || _CALL_ELF == 1)
    return "ppc64";
#elif defined(__linux__) && defined(__powerpc__) && !defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return "ppc32";
#elif defined(__linux__) && defined(__m68k__)
    return "m68k";
#else
    return NULL;
#endif
}

static void print_usage(FILE *out)
{
    fprintf(out, "Usage: cobcy [options] program.cob\n"
                 "Options:\n"
                 "  -o <file>             output assembly (default: the source name with .s)\n"
                 "  -arch=<arch>, --target=<arch>\n"
                 "                        target: x86_64, x86_64_windows, x86, arm64, ppc32, ppc64,\n"
                 "                        ppc64le, m68k, s370, s370_xa, s390, zarch (default: the host);\n"
                 "                        s370-mvs, s370xa-mvs, s390-mvs, zarch-zos: the OS linkage of MVS and z/OS;\n"
                 "                        s370-arena, s370xa-arena, s390-arena, zarch-arena: the arena linkage (the default)\n"
                 "  -print-arch           print the target's -arch name (without -arch: the host's) and exit\n"
                 "  -mcpu=<cpu>[+<feature>|+no<feature>...]\n"
                 "                        CPU model of the target and feature changes (default: the target's)\n"
                 "  -O0 -O1 -O2 -O3       optimization level (default: -O0)\n"
                 "  -fixed, -free         source format (default: chosen per file)\n"
                 "  -I <dir>              a directory COPY searches (after the source's own)\n"
                 "  -no-main              no main function: the programs are called from others\n"
                 "  -fdebugging-line      compile the debugging lines (D in column 7)\n"
                 "  -g                    source-level debug information: the line of each paragraph and statement\n"
                 "  -print-spool=<file>   the file PRINTER output goes to (default: /tmp/cobol.prn;\n"
                 "                        on Windows cobol.prn)\n"
                 "  -print-command=<cmd>  command run on the spool when it closes (default: lpr -h;\n"
                 "                        on Windows none; empty: none, and the spool is kept)\n"
                 "  -screen=<driver>      the screen's driver: vt, console (the Windows console), dump (the\n"
                 "                        screen as text, for tests), stream (plain text) or auto (default:\n"
                 "                        console on a Windows console, vt on a terminal, else stream)\n"
                 "  -compile-time=<time>  the compilation time WHEN-COMPILED returns, YYYYMMDDHHMMSS in UTC with a\n"
                 "                        year from 1601 to 9999, for a reproducible build (default: the time\n"
                 "                        of the compilation)\n"
                 "  -dump-ir              print the ANVIL IR on standard error\n");
}

/* A time YYYYMMDDHHMMSS: 14 digits naming a day the date functions take and
 * a time of that day. */
static bool valid_compile_time(const char *text)
{
    int64_t fields[6] = { 0 };
    static const unsigned widths[6] = { 4, 2, 2, 2, 2, 2 };
    for (size_t f = 0; f < 6; f++) {
        for (unsigned d = 0; d < widths[f]; d++, text++) {
            if (*text < '0' || *text > '9')
                return false;
            fields[f] = fields[f] * 10 + (*text - '0');
        }
    }
    return !*text && cob_valid_date(fields[0], fields[1], fields[2]) && fields[3] <= 23 && fields[4] <= 59 && fields[5] <= 59;
}

static const char *architecture_name(void)
{
    for (size_t i = 0; i < sizeof architectures / sizeof architectures[0]; i++) {
        if (architectures[i].arch == cobcy_options.arch && architectures[i].abi == cobcy_options.abi)
            return architectures[i].name;
    }
    return NULL;
}

static bool parse_architecture(const char *name)
{
    for (size_t i = 0; i < sizeof architectures / sizeof architectures[0]; i++) {
        if (strcmp(name, architectures[i].name) == 0) {
            cobcy_options.arch = architectures[i].arch;
            cobcy_options.abi = architectures[i].abi;
            return true;
        }
    }
    fprintf(stderr, "cobcy: unknown architecture '%s'\n", name);
    return false;
}

static void add_copy_path(const char *path)
{
    cobcy_options.copy_paths = xrealloc(cobcy_options.copy_paths, (cobcy_options.copy_path_count + 1) * sizeof *cobcy_options.copy_paths);
    cobcy_options.copy_paths[cobcy_options.copy_path_count++] = path;
}

static bool parse_arguments(int argc, char **argv)
{
    bool print_arch = false;
    cobcy_options.arch = ANVIL_ARCH_NONE;
    if (host_target() && !parse_architecture(host_target()))
        return false;
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "-o") == 0 && i + 1 < argc)
            cobcy_options.output = argv[++i];
        else if (strncmp(arg, "-arch=", 6) == 0 || strncmp(arg, "--target=", 9) == 0) {
            if (!parse_architecture(strchr(arg, '=') + 1))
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
        else if (strcmp(arg, "-fixed") == 0)
            cobcy_options.format = FORMAT_FIXED;
        else if (strcmp(arg, "-free") == 0)
            cobcy_options.format = FORMAT_FREE;
        else if (strcmp(arg, "-I") == 0 && i + 1 < argc)
            add_copy_path(argv[++i]);
        else if (strncmp(arg, "-I", 2) == 0 && arg[2])
            add_copy_path(arg + 2);
        else if (strcmp(arg, "-no-main") == 0)
            cobcy_options.no_main = true;
        else if (strcmp(arg, "-fdebugging-line") == 0)
            cobcy_options.debugging_lines = true;
        else if (strcmp(arg, "-g") == 0)
            cobcy_options.debug_info = true;
        else if (strncmp(arg, "-print-spool=", 13) == 0)
            cobcy_options.print_spool = arg + 13;
        else if (strncmp(arg, "-print-command=", 15) == 0)
            cobcy_options.print_command = arg + 15;
        else if (strncmp(arg, "-compile-time=", 14) == 0) {
            if (!valid_compile_time(arg + 14)) {
                fprintf(stderr, "cobcy: -compile-time= takes a time YYYYMMDDHHMMSS, not '%s'\n", arg + 14);
                return false;
            }
            cobcy_options.compile_time = arg + 14;
        } else if (strcmp(arg, "-dump-ir") == 0)
            cobcy_options.dump_ir = true;
        else if (strncmp(arg, "-screen=", 8) == 0) {
            static const struct {
                const char *name;
                int driver;
            } drivers[] = {
                { "auto", COB_SCREEN_DRIVER_AUTO }, { "vt", COB_SCREEN_DRIVER_VT },
                { "dump", COB_SCREEN_DRIVER_DUMP }, { "stream", COB_SCREEN_DRIVER_STREAM },
                { "console", COB_SCREEN_DRIVER_CONSOLE },
            };
            size_t d = 0;
            while (d < sizeof drivers / sizeof drivers[0] && strcmp(drivers[d].name, arg + 8) != 0)
                d++;
            if (d == sizeof drivers / sizeof drivers[0]) {
                fprintf(stderr, "cobcy: unknown screen driver '%s' (vt, console, dump, stream or auto)\n", arg + 8);
                exit(EXIT_FAILURE);
            }
            cobcy_options.screen_driver = drivers[d].driver;
        }
        else if (strcmp(arg, "-print-arch") == 0)
            print_arch = true;
        else if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(stdout);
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
    if (cobcy_options.arch == ANVIL_ARCH_NONE) {
        fprintf(stderr, "cobcy: no target for this host: give -arch=\n");
        return false;
    }
    if (print_arch) {
        printf("%s\n", architecture_name());
        exit(EXIT_SUCCESS);
    }
    if (!cobcy_options.source) {
        print_usage(stderr);
        return false;
    }
    /* Windows has no spool directory or print command every system has: the spool is kept in the current one. */
    bool windows = cobcy_options.abi == ANVIL_ABI_WIN64;
    if (!cobcy_options.print_spool)
        cobcy_options.print_spool = windows ? "cobol.prn" : "/tmp/cobol.prn";
    if (!cobcy_options.print_command)
        cobcy_options.print_command = windows ? "" : "lpr -h";
    return true;
}

static char *default_output(const char *source)
{
    const char *base = strrchr(source, '/');
    base = base ? base + 1 : source;
    const char *dot = strrchr(base, '.');
    size_t length = dot ? (size_t)(dot - base) : strlen(base);
    char *output = xmalloc(length + 3);
    memcpy(output, base, length);
    strcpy(output + length, ".s");
    return output;
}

int main(int argc, char **argv)
{
    if (!parse_arguments(argc, argv))
        return EXIT_FAILURE;
    if (!cobcy_options.output)
        cobcy_options.output = default_output(cobcy_options.source);
    vec programs = parse_source(cobcy_options.source);
    if (error_count() || !programs.count)
        return EXIT_FAILURE;
    return codegen_program_set(&programs) && !error_count() ? EXIT_SUCCESS : EXIT_FAILURE;
}
