/* Frames aligned beyond what the callers keep (anvil_mir_frame_realignment):
 * on every target whose prologue realigns (i386 on every platform, Win32's
 * 4-byte stack included, m68k, the SystemZ forms under each linkage), an
 * automatic object aligned to 64 bytes or to a page realigns the frame
 * with the target's form, one aligned within the stack's alignment does
 * not, and one beyond a page is refused; the function also reads a stack
 * argument, calls out with the object's address and keeps a floating value
 * across the call.
 * A dynamic allocation (anvil_build_alloca_dyn_aligned) takes the same
 * limit on every target, its address rounded up within the area; beside a
 * realigned object, the register that bases the frame is saved before the
 * prologue sets it.  MachineIR allocated elsewhere that writes that
 * register is refused; a shrink-wrapped i386 frame realigns at its frame
 * block with no flags read across the realignment; m68k keeps d0 across
 * the rounding; every allocation failure leaves an error or the same
 * text.  Win32 probes each page a frame or a dynamic allocation crosses,
 * and its 4-byte stack keeps a double's slot inside the frame.  MCC's
 * frame_realign_c11 runs both on every target. */
#include "anvil/anvil.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_m68k_mir.h"
#include "anvil/anvil_machine.h"
#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_x86_mir.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg)                                                                                                                             \
    do {                                                                                                                                             \
        if (!(cond)) {                                                                                                                               \
            fprintf(stderr, "[FAIL] %s: %s\n", target->name, msg);                                                                                  \
            failures++;                                                                                                                              \
        }                                                                                                                                            \
    } while (0)

typedef struct {
    const char *name;
    anvil_arch_t arch;
    anvil_abi_t abi;
    /* The stack's alignment, and the realignment to 64 bytes as printed
     * (NULL: the target does not realign). */
    size_t stack_align;
    const char *realign_64;
    /* Beside a dynamic allocation: the save of the caller's value of the
     * register that bases the realigned frame, printed before `based`, the
     * instruction that sets that register (or, on the MVS arenas, reaches
     * the frame's save area from the next one's back pointer; under the OS
     * linkage, R13, which bases the frame at the rounded NAB). */
    const char *saved;
    const char *based;
    /* Any realignment, as printed. */
    const char *realigns;
} target_t;

static const target_t targets[] = {
    {"i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, 16, "andl $-64, %esp", "movl %esi, -", "movl %esp, %esi", "andl $-"},
    {"i386 Win32", ANVIL_ARCH_X86, ANVIL_ABI_WIN64, 4, "andl $-64, %esp", "movl %esi, -", "movl %esp, %esi", "andl $-"},
    {"i386 Darwin", ANVIL_ARCH_X86, ANVIL_ABI_DARWIN, 16, "andl $-64, %esp", "movl %esi, -", "movl %esp, %esi", "andl $-"},
    {"m68k", ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT, 4, "and.l #-64,%d0", "/%a5,-", "move.l %d0,%a5", "and.l #-"},
    {"zarch Linux", ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, 8, "nill\t%r15,65472", "stmg\t%r6,%r15,", "lgr\t%r11,%r15", "nill\t%r15,"},
    {"zarch", ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, 8, "NILL  R11,65472", "STMG  R14,R12,24(R13)", "LG    R14,8(,R13)", "NILL  R11,"},
    {"s390", ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, 8, "SRL   R11,6", "STM   R14,R12,12(R13)", "L     R14,4(,R13)", "SRL   R11,"},
    {"s370-xa", ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT, 8, "SRL   R11,6", "STM   R14,R12,12(R13)", "L     R14,4(,R13)", "SRL   R11,"},
    {"s370", ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, 8, "SRL   R11,6", "STM   R14,R12,12(R13)", "L     R14,4(,R13)", "SRL   R11,"},
    {"zarch OS", ANVIL_ARCH_ZARCH, ANVIL_ABI_MVS_OS, 8, "NILL  R15,65472", "STMG  R14,R12,8(R13)", "LGR   R13,R15", "NILL  R15,"},
    {"s390 OS", ANVIL_ARCH_S390, ANVIL_ABI_MVS_OS, 8, "SRL   R15,6", "STM   R14,R12,12(R13)", "LR    R13,R15", "SRL   R15,"},
    {"s370-xa OS", ANVIL_ARCH_S370_XA, ANVIL_ABI_MVS_OS, 8, "SRL   R15,6", "STM   R14,R12,12(R13)", "LR    R13,R15", "SRL   R15,"},
    {"s370 OS", ANVIL_ARCH_S370, ANVIL_ABI_MVS_OS, 8, "SRL   R15,6", "STM   R14,R12,12(R13)", "LR    R13,R15", "SRL   R15,"},
    {"x86-64", ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
    {"x86-64 Win64", ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, 16, NULL, NULL, NULL, NULL},
    {"arm64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
    {"ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
    {"ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
    {"ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
};

enum { ARGS = 9 };
/* MachineIR register numbers: i386 EBX and ESI, m68k a2 and a5 (d0 to d7,
 * then a0 to a7), SystemZ R8 and R13. */
enum { X86_EBX_NUMBER = 3, X86_ESI_NUMBER = 6, M68K_A2_NUMBER = 10, M68K_A5_NUMBER = 13, SYSTEMZ_R8_NUMBER = 8, SYSTEMZ_R13_NUMBER = 13 };

static anvil_ctx_t *target_context(const target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (ctx && target->abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, target->abi) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    return ctx;
}

/* long f(long a0, ..., long a8, double x) { _Alignas(align) long v = a8;
 * sink(&v); return v + a7 + (long)(x * 2); } with `dynamic`, v a dynamic
 * allocation of a0 longs aligned to `align` instead, and with `fixed`, an
 * object aligned to `fixed` beside it, stored and passed to sink too. */
static bool build(anvil_ctx_t *ctx, anvil_module_t *module, size_t align, bool dynamic, size_t fixed)
{
    anvil_type_t *word = anvil_ctx_get_arch_info(ctx)->ptr_size == 8 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *f64 = anvil_type_f64(ctx), *pointer = anvil_type_ptr(ctx, word);
    anvil_type_t *params[ARGS + 1];
    for (size_t i = 0; i < ARGS; i++)
        params[i] = word;
    params[ARGS] = f64;
    anvil_func_t *sink = anvil_func_declare(module, "sink", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false));
    anvil_func_t *func = anvil_func_create(module, "realigned", anvil_type_func(ctx, word, params, ARGS + 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *slot = dynamic ? anvil_build_alloca_dyn_aligned(ctx, word, anvil_func_get_param(func, 0), align, "v")
                                  : anvil_build_alloca_aligned(ctx, word, align, "v");
    anvil_value_t *result = NULL;
    bool ok = slot && anvil_build_store(ctx, anvil_func_get_param(func, ARGS - 1), slot) &&
              anvil_build_call_checked(ctx, anvil_func_get_value(sink), &slot, 1, "", NULL);
    if (ok && fixed) {
        anvil_value_t *object = anvil_build_alloca_aligned(ctx, word, fixed, "w");
        ok = object && anvil_build_store(ctx, anvil_func_get_param(func, 1), object) &&
             anvil_build_call_checked(ctx, anvil_func_get_value(sink), &object, 1, "", NULL);
    }
    if (ok) {
        anvil_value_t *value = anvil_build_load(ctx, word, slot, "value");
        anvil_value_t *twice = anvil_build_fmul(ctx, anvil_func_get_param(func, ARGS), anvil_const_f64(ctx, 2.0), "twice");
        anvil_value_t *scaled = anvil_build_fptosi(ctx, twice, word, "scaled");
        result = anvil_build_add(ctx, anvil_build_add(ctx, value, anvil_func_get_param(func, ARGS - 2), "sum"), scaled, "result");
        ok = result && anvil_build_ret(ctx, result);
    }
    return ok;
}

static char *generate(const target_t *target, size_t align, bool dynamic, size_t fixed, bool *generated)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "realign");
    bool ok = build(ctx, module, align, dynamic, fixed);
    char *assembly = NULL;
    size_t length = 0;
    *generated = ok && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* The realigned frame with a dynamic allocation aligned to 64 and an
 * object aligned to 64 beside it, generated with each allocation failing
 * in turn (the aligned dynamic allocation's lowering, the realigned
 * slots' layout, the printer's): an error, or the text generated without
 * failures; generation completes once allocation succeeds. */
static void check_allocation_failures(const target_t *target)
{
    bool generated = false;
    char *expected = generate(target, 64, true, 64, &generated);
    bool completed = false;
    for (size_t allowance = 0; generated && !completed && allowance < 100000; allowance++) {
        anvil_ctx_t *ctx = target_context(target);
        anvil_module_t *module = anvil_module_create(ctx, "realign");
        char *assembly = NULL;
        size_t length = 0;
        bool built = build(ctx, module, 64, true, 64);
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_error_t status = built ? anvil_module_codegen(module, &assembly, &length) : ANVIL_ERR_CODEGEN;
        anvil_test_disable_alloc_fail(ctx);
        completed = status == ANVIL_OK;
        if (completed)
            CHECK(assembly && strcmp(assembly, expected) == 0, "generation after allocation failures gives the same text");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "a realigned frame generates once allocation succeeds");
    free(expected);
}

/* MachineIR allocated elsewhere: a stack save and restore (the stack
 * pointer moves) in register `reg`, beside a 64-byte slot aligned to 64
 * where `realigned`, else to the stack's alignment. */
static bool print_allocated(const target_t *target, int reg, bool realigned)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("based");
    uint16_t bits = target->arch == ANVIL_ARCH_ZARCH ? 64 : 32;
    anvil_mir_func_set_stack_alignment(mir, (uint32_t)target->stack_align);
    anvil_mir_vreg_t saved = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, bits);
    anvil_mir_set_current_block(mir, 0);
    anvil_regalloc_class_config_t configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = &reg}};
    bool ok = anvil_mir_add_frame_slot(mir, 64, realigned ? 64 : (uint32_t)target->stack_align) >= 0 &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_STACK_SAVE, saved, NULL, 0) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_STACK_RESTORE, ANVIL_MIR_NO_VREG, &saved, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_regalloc_linear_scan_classes(mir, configs, 1);
    char *assembly = NULL;
    size_t length = 0;
    if (ok && target->arch == ANVIL_ARCH_X86)
        ok = anvil_x86_emit_mir(mir, &assembly, &length);
    else if (ok && target->arch == ANVIL_ARCH_M68K)
        ok = anvil_m68k_emit_mir(mir, NULL, &assembly, &length);
    else if (ok)
        ok = anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX, &assembly, &length);
    free(assembly);
    anvil_mir_func_destroy(mir);
    return ok;
}

/* The register a realigned frame is based on (i386 ESI under a moving
 * stack pointer, m68k a5, Linux s390x R13 keeping the entry's stack
 * pointer) written by MachineIR allocated elsewhere is refused; written
 * where the frame does not realign, or another register, it prints. */
static void check_base_register(const target_t *target, int base, int other)
{
    CHECK(!print_allocated(target, base, true), "MachineIR writing the realigned frame's base register is refused");
    CHECK(print_allocated(target, base, false), "the base register prints where the frame does not realign");
    CHECK(print_allocated(target, other, true), "another register prints in the realigned frame");
}

/* The line holding `what` at or after `from` (NULL: none). */
static const char *find_line(const char *from, const char *what)
{
    const char *at = from ? strstr(from, what) : NULL;
    while (at && at > from && at[-1] != '\n')
        at--;
    return at;
}

/* From `from` on, every flag reader of `rules` (conditional branches,
 * sets and moves: the prefixes in `readers`, `unconditional` aside)
 * follows one of `setters` after `from`. */
static bool flags_set_after(const char *from, const char *const *setters, const char *const *readers, const char *unconditional)
{
    bool set = false;
    for (const char *line = from; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        if (line[0] != '\t')
            continue;
        const char *mnemonic = line + 1;
        for (const char *const *p = setters; *p; p++)
            set |= strncmp(mnemonic, *p, strlen(*p)) == 0;
        for (const char *const *p = readers; *p; p++)
            if (strncmp(mnemonic, *p, strlen(*p)) == 0 && strncmp(mnemonic, unconditional, strlen(unconditional)) != 0 && !set)
                return false;
    }
    return true;
}

/* void f(int n) (fastcall: n in ECX) { if (n == 0) return; _Alignas(64)
 * int v = n; if (sink(&v) < n) return; v = 0; }: on i386 the early return
 * runs before the frame, which the frame block sets up and realigns with
 * ECX live; no flag is read across the realignment.  On m68k (whose
 * arguments arrive on the stack, so no prefix runs without the frame) d0
 * is kept across the rounding in the area.  With `pad` bytes more in the
 * frame (an array passed to sink_area). */
static char *generate_wrapped(const target_t *target, size_t pad)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "wrapped");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_param_attr_t attrs[] = {ANVIL_PARAM_PLAIN};
    anvil_cc_t convention = target->arch == ANVIL_ARCH_X86 ? ANVIL_CC_FASTCALL : ANVIL_CC_DEFAULT;
    anvil_func_t *sink = anvil_func_declare(module, "sink", anvil_type_func(ctx, i32, &pointer, 1, false));
    anvil_type_t *area = pad ? anvil_type_array(ctx, anvil_type_i8(ctx), pad) : NULL, *area_pointer = pad ? anvil_type_ptr(ctx, area) : NULL;
    anvil_func_t *sink_area = pad ? anvil_func_declare(module, "sink_area", anvil_type_func(ctx, anvil_type_void(ctx), &area_pointer, 1, false)) : NULL;
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func_attrs(ctx, anvil_type_void(ctx), &i32, attrs, 1, false, convention), ANVIL_LINK_EXTERNAL);
    anvil_block_t *early = anvil_block_create(func, "early"), *body = anvil_block_create(func, "body");
    anvil_block_t *done = anvil_block_create(func, "done"), *clear = anvil_block_create(func, "clear");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *n = anvil_func_get_param(func, 0), *slot = NULL, *result = NULL;
    bool ok = anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, 0), "zero"), early, body);
    anvil_set_insert_point(ctx, early);
    ok &= anvil_build_ret_void(ctx);
    anvil_set_insert_point(ctx, body);
    slot = anvil_build_alloca_aligned(ctx, i32, 64, "v");
    if (pad) {
        anvil_value_t *bytes = anvil_build_alloca(ctx, area, "pad");
        ok &= bytes && anvil_build_call_checked(ctx, anvil_func_get_value(sink_area), &bytes, 1, "", NULL);
    }
    ok &= slot && anvil_build_store(ctx, n, slot) && anvil_build_call_checked(ctx, anvil_func_get_value(sink), &slot, 1, "r", &result) && result &&
          anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, result, n, "less"), done, clear);
    anvil_set_insert_point(ctx, done);
    ok &= anvil_build_ret_void(ctx);
    anvil_set_insert_point(ctx, clear);
    ok &= anvil_build_store(ctx, anvil_const_i32(ctx, 0), slot) && anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    if (!ok || anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

static void check_wrapped(const target_t *target)
{
    char *assembly = generate_wrapped(target, 0);
    CHECK(assembly != NULL, "the shrink-wrap shape generates");
    if (target->arch == ANVIL_ARCH_X86) {
        static const char *const setters[] = {"cmp", "test", NULL};
        static const char *const readers[] = {"j", "set", "cmov", NULL};
        const char *entry = find_line(assembly, "\tpushl %ebp");
        const char *realigned = find_line(entry, target->realign_64);
        const char *early = find_line(assembly, "\tret");
        CHECK(early && entry && early < entry, "the early return runs before the frame");
        CHECK(realigned && strstr(realigned, "%ecx"), "the frame block realigns with the argument's register live");
        CHECK(realigned && flags_set_after(realigned, setters, readers, "jmp"), "no flag is read across the realignment");
        if (target->abi == ANVIL_ABI_WIN64) {
            /* Probed at the frame block: EAX kept around the loop, ECX
             * untouched. */
            free(assembly);
            assembly = generate_wrapped(target, 8192);
            entry = find_line(assembly, "\tpushl %ebp");
            early = find_line(assembly, "\tret");
            const char *pushed = find_line(entry, "\tpushl %eax"), *popped = find_line(pushed, "\tpopl %eax");
            realigned = find_line(popped, target->realign_64);
            CHECK(early && entry && early < entry && pushed && popped && realigned && strstr(realigned, "%ecx") &&
                      find_line(pushed, "\ttestb $0, 4(%esp,%eax)") < popped,
                  "a probed frame block keeps EAX around the probe and the argument's register live");
        }
    } else {
        const char *kept = find_line(assembly, "\tmove.l %d0,-(%sp)");
        const char *rounded = find_line(kept, target->realign_64);
        CHECK(kept && rounded && find_line(rounded, "\tmove.l (%sp),%d0"), "d0 is kept across the rounding");
    }
    free(assembly);
}

/* Win32 (a guard page grows the stack): a frame of two pages, a frame
 * realigned to a page and a dynamic allocation each touch the pages they
 * cross, in order, before ESP reaches them; a frame within a page and
 * every frame on Linux touch none. */
static char *generate_probed(const target_t *target, size_t bytes, size_t align, bool dynamic)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "probed");
    anvil_type_t *i8 = anvil_type_i8(ctx), *pointer = anvil_type_ptr(ctx, i8), *i32 = anvil_type_i32(ctx), *array = anvil_type_array(ctx, i8, bytes);
    anvil_type_t *array_pointer = anvil_type_ptr(ctx, array);
    anvil_func_t *sink = anvil_func_declare(module, "sink", anvil_type_func(ctx, anvil_type_void(ctx), &array_pointer, 1, false));
    anvil_func_t *sink_bytes = anvil_func_declare(module, "sink_bytes", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false));
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *buffer = anvil_build_alloca_aligned(ctx, array, align, "buffer");
    bool ok = buffer && anvil_build_call_checked(ctx, anvil_func_get_value(sink), &buffer, 1, "", NULL);
    if (dynamic) {
        anvil_value_t *area = anvil_build_alloca_dyn_aligned(ctx, i8, anvil_func_get_param(func, 0), 1, "area");
        ok &= area && anvil_build_call_checked(ctx, anvil_func_get_value(sink_bytes), &area, 1, "", NULL);
    }
    ok &= anvil_build_ret(ctx, anvil_func_get_param(func, 0));
    char *assembly = NULL;
    size_t length = 0;
    if (!ok || anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

static void check_probes(const target_t *target, bool probes)
{
    char *assembly = generate_probed(target, 8192, 4, false);
    const char *probe = assembly ? strstr(assembly, "\ttestb $0, 4(%esp,%eax)") : NULL;
    const char *frame = assembly ? strstr(assembly, "\tsubl $8") : NULL;
    CHECK(assembly && (probes ? probe && frame && probe < frame && strstr(assembly, "\tcmpl $-8") : !strstr(assembly, "testb $0")),
          "a frame of two pages is probed before ESP moves (Win32 only)");
    free(assembly);
    assembly = generate_probed(target, 1024, 4, false);
    CHECK(assembly && !strstr(assembly, "testb $0"), "a frame within a page is not probed");
    free(assembly);
    assembly = generate_probed(target, 4096, ANVIL_MIR_FRAME_ALIGN_MAX, true);
    const char *entry = assembly ? strstr(assembly, "\tpushl %eax") : NULL;
    const char *realigned = assembly ? strstr(assembly, "\tandl $-4096, %esp") : NULL;
    const char *dynamic = assembly ? strstr(assembly, "\tsubl %eax, %esp\n\ttestb $0, (%esp)") : NULL;
    CHECK(assembly && (probes ? entry && realigned && entry < realigned && dynamic && strstr(assembly, "\tsubl $4096, %esp\n\ttestb $0, (%esp)")
                              : !strstr(assembly, "testb $0")),
          "a frame realigned to a page and a dynamic allocation are probed (Win32 only)");
    free(assembly);
}

/* double g(double x) { double v = x; sink(&v); return v * 2; } on Win32,
 * whose callers keep ESP 4-byte aligned: the frame does not realign, ESP
 * stays a multiple of 4, and the double's slot, the address passed and the
 * reload are one 8-byte slot inside the frame clear of the outgoing
 * argument. */
static void check_win32_double(const target_t *target)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "double");
    anvil_type_t *f64 = anvil_type_f64(ctx), *pointer = anvil_type_ptr(ctx, f64);
    anvil_func_t *sink = anvil_func_declare(module, "sink", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false));
    anvil_func_t *func = anvil_func_create(module, "g", anvil_type_func(ctx, f64, &f64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *slot = anvil_build_alloca(ctx, f64, "v");
    bool ok = slot && anvil_build_store(ctx, anvil_func_get_param(func, 0), slot) && anvil_build_call_checked(ctx, anvil_func_get_value(sink), &slot, 1, "", NULL);
    ok &= anvil_build_ret(ctx, anvil_build_fmul(ctx, anvil_build_load(ctx, f64, slot, "value"), anvil_const_f64(ctx, 2.0), "twice"));
    char *assembly = NULL;
    size_t length = 0;
    ok &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    int frame = -1, address = -1, stored = -2, reloaded = -3;
    const char *at = ok ? strstr(assembly, "\tsubl $") : NULL;
    if (at)
        sscanf(at, "\tsubl $%d, %%esp", &frame);
    at = ok ? strstr(assembly, "\tleal ") : NULL;
    if (at)
        sscanf(at, "\tleal %d(%%esp)", &address);
    at = ok ? strstr(assembly, "\tmovsd %xmm0, ") : NULL;
    if (at)
        sscanf(at, "\tmovsd %%xmm0, %d(%%esp)", &stored);
    at = at ? strstr(at, "\tcall ") : NULL;
    at = at ? strstr(at, "\tmovsd ") : NULL;
    if (at)
        sscanf(at, "\tmovsd %d(%%esp), %%xmm0", &reloaded);
    CHECK(ok && !strstr(assembly, target->realigns), "a double local does not realign a Win32 frame");
    CHECK(frame > 0 && frame % 4 == 0, "the frame keeps ESP a multiple of 4");
    CHECK(address >= 4 && address == stored && address == reloaded && address + 8 <= frame, "the double's slot is one 8-byte slot inside the frame");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* struct pair { int first, second; } make(int a) { return (struct pair){a, a}; }
 * through a result pointer (SRET): where the target returns the record in
 * registers, the callee's result object is a frame slot, aligned to at
 * most the stack's alignment, so it does not realign the frame. */
static char *generate_record(const target_t *target)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "record");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *fields[] = {i32, i32};
    anvil_type_t *pair = anvil_type_struct(ctx, NULL, fields, 2);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, pair), i32};
    anvil_param_attr_t attrs[] = {ANVIL_PARAM_SRET, ANVIL_PARAM_PLAIN};
    anvil_func_t *func = anvil_func_create(module, "make", anvil_type_func_attrs(ctx, anvil_type_void(ctx), params, attrs, 2, false, ANVIL_CC_DEFAULT),
                                           ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *result = anvil_func_get_param(func, 0), *value = anvil_func_get_param(func, 1);
    bool ok = anvil_build_store(ctx, value, anvil_build_struct_gep(ctx, pair, result, 0, "first")) &&
              anvil_build_store(ctx, value, anvil_build_struct_gep(ctx, pair, result, 1, "second")) && anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    if (!ok || anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

int main(void)
{
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        const target_t *target = &targets[t];
        bool generated = false;
        char *assembly = generate(target, target->realign_64 ? 64 : target->stack_align, true, 0, &generated);
        CHECK(generated, "a dynamic allocation aligned to the most a stack object takes generates");
        free(assembly);
        assembly = generate(target, target->realign_64 ? 2 * ANVIL_MIR_FRAME_ALIGN_MAX : 2 * target->stack_align, true, 0, &generated);
        CHECK(!generated, "a dynamic allocation aligned beyond the most a stack object takes is refused");
        free(assembly);
        assembly = generate(target, target->stack_align, false, 0, &generated);
        CHECK(generated, "an object aligned to the stack generates");
        CHECK(!target->realign_64 || (assembly && !strstr(assembly, target->realign_64)), "an object aligned to the stack does not realign");
        free(assembly);
        if (!target->realign_64)
            continue;
        assembly = generate(target, 64, false, 0, &generated);
        CHECK(generated && strstr(assembly, target->realign_64), "an object aligned beyond the stack realigns the frame");
        free(assembly);
        assembly = generate(target, ANVIL_MIR_FRAME_ALIGN_MAX, false, 0, &generated);
        CHECK(generated, "an object aligned to a page generates");
        free(assembly);
        assembly = generate(target, 2 * ANVIL_MIR_FRAME_ALIGN_MAX, false, 0, &generated);
        CHECK(!generated, "an object aligned beyond a page is refused");
        free(assembly);
        assembly = generate(target, 64, true, 64, &generated);
        CHECK(generated && strstr(assembly, target->realign_64), "a realigned frame with a dynamic allocation generates");
        const char *saved = assembly ? strstr(assembly, target->saved) : NULL;
        const char *based = assembly ? strstr(assembly, target->based) : NULL;
        CHECK(saved && based && saved < based, "the realigned frame's base register is saved before it is set");
        free(assembly);
        assembly = generate_record(target);
        CHECK(assembly && !strstr(assembly, target->realigns), "a record returned through a result object does not realign");
        free(assembly);
        check_allocation_failures(target);
        if (target->arch == ANVIL_ARCH_X86 || target->arch == ANVIL_ARCH_M68K)
            check_wrapped(target);
        if (target->arch == ANVIL_ARCH_X86)
            check_probes(target, target->abi == ANVIL_ABI_WIN64);
        if (target->arch == ANVIL_ARCH_X86 && target->abi == ANVIL_ABI_WIN64)
            check_win32_double(target);
    }
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        const target_t *target = &targets[t];
        if (target->arch == ANVIL_ARCH_X86 && target->abi == ANVIL_ABI_DEFAULT)
            check_base_register(target, X86_ESI_NUMBER, X86_EBX_NUMBER);
        else if (target->arch == ANVIL_ARCH_M68K)
            check_base_register(target, M68K_A5_NUMBER, M68K_A2_NUMBER);
        else if (target->arch == ANVIL_ARCH_ZARCH && target->abi == ANVIL_ABI_SYSV)
            check_base_register(target, SYSTEMZ_R13_NUMBER, SYSTEMZ_R8_NUMBER);
    }
    if (failures == 0)
        printf("frame_realign_regression: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
