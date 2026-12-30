#include "../host.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

/* The GNU assemblers (<triple>-as, the whole triple) the host's own `as`
 * is: the Linux ELF ones of the host's processor family (it takes the
 * family's widths and byte orders through flags such as --32, -a32 and
 * -mbig), never one of another object format (COFF, Mach-O). */
#if defined(ANVIL_TEST_HOST_X86_64) || defined(ANVIL_TEST_HOST_X86)
static const char *const host_as_tools[] = {"x86_64-linux-gnu-as", "i386-linux-gnu-as", "i486-linux-gnu-as", "i586-linux-gnu-as",
                                            "i686-linux-gnu-as"};
#elif defined(ANVIL_TEST_HOST_ARM64)
static const char *const host_as_tools[] = {"aarch64-linux-gnu-as"};
#elif defined(ANVIL_TEST_HOST_PPC64LE) || defined(ANVIL_TEST_HOST_PPC64) || defined(ANVIL_TEST_HOST_PPC32)
static const char *const host_as_tools[] = {"powerpc-linux-gnu-as", "powerpc64-linux-gnu-as", "powerpc64le-linux-gnu-as"};
#elif defined(ANVIL_TEST_HOST_S390X)
static const char *const host_as_tools[] = {"s390x-linux-gnu-as"};
#elif defined(ANVIL_TEST_HOST_M68K)
static const char *const host_as_tools[] = {"m68k-linux-gnu-as"};
#else
static const char *const host_as_tools[] = {NULL};
#endif

/* Whether `command` (a shell command line) runs and exits with status 0. */
static bool command_succeeds(const char *command)
{
    return system(command) == 0;
}

/* Runs `assembler` (a command line that takes the source, then -o and the
 * object) on `assembly` in a temporary file; on failure, prints the
 * assembler's diagnostics, and the text when `message` is not NULL. */
static int assemble_with(const char *assembly, const char *assembler, const char *message)
{
    char source[] = "/tmp/anvil-assemble-XXXXXX.s";
    int fd = mkstemps(source, 2);
    if (fd < 0)
    {
        return 1;
    }
    FILE *out = fdopen(fd, "wb");
    bool write_ok = out != NULL && fputs(assembly, out) != EOF;
    bool close_ok = out ? fclose(out) == 0 : false;
    if (!out || !write_ok || !close_ok)
    {
        if (!out)
            close(fd);
        unlink(source);
        return 1;
    }
    char object[128], errors[128], command[512];
    snprintf(object, sizeof(object), "%s.o", source);
    snprintf(errors, sizeof(errors), "%s.err", source);
    snprintf(command, sizeof(command), "%s %s -o %s >%s 2>&1", assembler, source, object, errors);
    bool ok = command_succeeds(command);
    if (!ok)
    {
        if (message)
            fprintf(stderr, "==== %s failed for: %s ====\n%s\n", assembler, message, assembly);
        else
            fprintf(stderr, "==== %s failed ====\n", assembler);
        FILE *diagnostics = fopen(errors, "rb");
        if (diagnostics)
        {
            char line[512];
            while (fgets(line, sizeof(line), diagnostics))
                fputs(line, stderr);
            fclose(diagnostics);
        }
    }
    unlink(source);
    unlink(object);
    unlink(errors);
    return ok ? 0 : 1;
}

static int g_have_clang = -1;

static int cross_assemble(const char *assembly, const char *target)
{
    if (!assembly)
        return 1;

    if (g_have_clang < 0)
        g_have_clang = command_succeeds("clang --version >/dev/null 2>&1") ? 1 : 0;
    if (!g_have_clang)
    {
        fprintf(stderr, "[skip] cross-assembly (%s; Clang unavailable)\n", target);
        return -1;
    }
    char assembler[160];
    snprintf(assembler, sizeof(assembler), "clang --target=%s -c", target);
    return assemble_with(assembly, assembler, NULL);
}

/* The GNU assembler `tool` (<triple>-as) names: `tool` itself when it is on
 * the path, else the host's `as` when that is the assembler of its triple
 * (host_as_tools);
 * NULL when neither is available. */
static const char *find_gnu_assembler(const char *tool)
{
    char probe[160];
    snprintf(probe, sizeof(probe), "%s --version >/dev/null 2>&1", tool);
    if (command_succeeds(probe))
        return tool;
    for (size_t i = 0; i < sizeof(host_as_tools) / sizeof(host_as_tools[0]); i++)
        if (host_as_tools[i] && strcmp(tool, host_as_tools[i]) == 0 && command_succeeds("as --version >/dev/null 2>&1"))
            return "as";
    return NULL;
}

/* find_gnu_assembler, probed once per tool: the tests name a handful. */
static const char *gnu_assembler(const char *tool)
{
    static struct
    {
        const char *tool;
        const char *assembler;
    } found[8];
    static size_t count;
    for (size_t i = 0; i < count; i++)
        if (strcmp(found[i].tool, tool) == 0)
            return found[i].assembler;
    const char *assembler = find_gnu_assembler(tool);
    if (count < sizeof(found) / sizeof(found[0]))
    {
        found[count].tool = tool;
        found[count].assembler = assembler;
        count++;
    }
    return assembler;
}

static int gnu_assemble(const char *assembly, const char *tool, const char *flags)
{
    if (!assembly)
        return 1;

    const char *assembler_tool = gnu_assembler(tool);
    if (!assembler_tool)
    {
        fprintf(stderr, "[skip] GNU assembly (%s unavailable)\n", tool);
        return -1;
    }
    char assembler[160];
    snprintf(assembler, sizeof(assembler), "%s %s", assembler_tool, flags);
    return assemble_with(assembly, assembler, NULL);
}

/* i386 text: GNU as for i386 (the host's on an x86 host, else the cross
 * binutils), else Clang's integrated assembler. */
static int assemble_i386(const char *asm_text, const char *msg)
{
    if (!asm_text)
    {
        return 1;
    }
    const char *tool = gnu_assembler("i686-linux-gnu-as");
    if (!tool)
        return cross_assemble(asm_text, "i386-linux-gnu");
    char assembler[160];
    snprintf(assembler, sizeof(assembler), "%s --32", tool);
    return assemble_with(asm_text, assembler, msg);
}

#if defined(ANVIL_TEST_HOST_X86_64) || defined(ANVIL_TEST_HOST_X86)
static int g_have_m32 = -1;

static int have_m32(void)
{
    if (g_have_m32 < 0)
    {
        g_have_m32 = command_succeeds("printf 'int main(void){return 0;}' "
                                      "| gcc -m32 -x c - -o /tmp/anvil_m32_probe >/dev/null 2>&1")
                         ? 1
                         : 0;
        remove("/tmp/anvil_m32_probe");
    }
    return g_have_m32;
}

/* Assembles `asm_text` (`as_flag`), links it with the C `driver` (`cc_flag`)
 * and runs the program: its exit status.  The tests' code has ANVIL's default
 * relocation model, static on these targets, so the program is a
 * position-dependent executable whatever the compiler's default (the rule of
 * static_link_flags in tests/host_arch.sh). */
static int run_x86(const char *asm_text, const char *driver, const char *as_flag, const char *cc_flag)
{
    char as_src[] = "/tmp/anvil_x86_run_XXXXXX";
    int fd = mkstemp(as_src);
    if (fd < 0)
    {
        return 1;
    }
    FILE *f = fdopen(fd, "w");
    if (!f)
    {
        close(fd);
        return 1;
    }
    fputs(asm_text, f);
    fclose(f);

    char drv_src[] = "/tmp/anvil_x86_drv_XXXXXX";
    int dfd = mkstemp(drv_src);
    if (dfd < 0)
    {
        remove(as_src);
        return 1;
    }
    FILE *df = fdopen(dfd, "w");
    if (!df)
    {
        close(dfd);
        remove(as_src);
        return 1;
    }
    fputs(driver, df);
    fclose(df);

    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "as %s %s -o %s.o 2>/dev/null && "
             "gcc %s -no-pie -x c %s -x none %s.o -o %s.bin -lm 2>/dev/null && "
             "%s.bin",
             as_flag, as_src, as_src, cc_flag, drv_src, as_src, as_src, as_src);
    int rc = system(cmd);

    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.o", as_src);
    remove(tmp);
    snprintf(tmp, sizeof(tmp), "%s.bin", as_src);
    remove(tmp);
    remove(as_src);
    remove(drv_src);

    return rc != -1 && WIFEXITED(rc) ? WEXITSTATUS(rc) : 1;
}
#endif

/* A text that is missing (its code generation failed) fails the check. */
static int no_text(const char *msg)
{
    fprintf(stderr, "%s: no text to run\n", msg);
    return 1;
}

/* The rule of host_runs in tests/host_arch.sh: an x86 or x86-64 host runs
 * i386 programs (-m32). */
static int run_i386(const char *asm_text, const char *driver, const char *msg)
{
    if (!asm_text)
        return no_text(msg);
#if defined(ANVIL_TEST_HOST_X86_64) || defined(ANVIL_TEST_HOST_X86)
    if (!have_m32())
    {
        fprintf(stderr, "[skip] %s (no 32-bit toolchain)\n", msg);
        return -1;
    }
    return run_x86(asm_text, driver, "--32", "-m32");
#else
    (void)driver;
    fprintf(stderr, "[skip] %s (not an x86 Linux host)\n", msg);
    return -1;
#endif
}

static int run_x86_64(const char *asm_text, const char *driver, const char *msg)
{
    if (!asm_text)
        return no_text(msg);
#if defined(ANVIL_TEST_HOST_X86_64)
    return run_x86(asm_text, driver, "--64", "-m64");
#else
    (void)driver;
    fprintf(stderr, "[skip] %s (not an x86-64 Linux host)\n", msg);
    return -1;
#endif
}

const anvil_test_host_ops_t anvil_test_host = {
    .cross_assemble = cross_assemble,
    .gnu_assemble = gnu_assemble,
    .assemble_i386 = assemble_i386,
    .run_i386 = run_i386,
    .run_x86_64 = run_x86_64,
};
