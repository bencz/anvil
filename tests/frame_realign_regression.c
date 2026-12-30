/* Frames aligned beyond what the callers keep (anvil_mir_frame_realignment):
 * on every target whose prologue realigns (i386 on every platform, Win32's
 * 4-byte stack included, m68k, the SystemZ forms), an automatic object
 * aligned to 64 bytes or to a page realigns the frame with the target's
 * form, one aligned within the stack's alignment does not, and one beyond
 * a page is refused; the function also reads a stack argument, calls out
 * with the object's address and keeps a floating value across the call.
 * A dynamic allocation (anvil_build_alloca_dyn_aligned) takes the same
 * limit on every target, its address rounded up within the area; beside a
 * realigned object, the register that bases the frame is saved before the
 * prologue sets it.  MCC's frame_realign_c11 runs both on every target. */
#include "anvil/anvil.h"
#include "anvil/anvil_machine.h"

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
     * the frame's save area from the next one's back pointer). */
    const char *saved;
    const char *based;
    /* Any realignment, as printed. */
    const char *realigns;
} target_t;

static const target_t targets[] = {
    {"i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, 16, "andl $-64, %esp", "movl %esi, -", "movl %esp, %esi", "andl $-"},
    {"i386 Win32", ANVIL_ARCH_X86, ANVIL_ABI_WIN64, 4, "andl $-64, %esp", "movl %esi, -", "movl %esp, %esi", "andl $-"},
    {"m68k", ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT, 4, "and.l #-64,%d0", "/%a5,-", "move.l %d0,%a5", "and.l #-"},
    {"zarch Linux", ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, 8, "nill\t%r15,65472", "stmg\t%r6,%r15,", "lgr\t%r11,%r15", "nill\t%r15,"},
    {"zarch", ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, 8, "SRLG  R11,R11,6", "STMG  R14,R12,24(R13)", "LG    R14,8(,R13)", "SRLG  R11,"},
    {"s390", ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, 8, "SRL   R11,6", "STM   R14,R12,12(R13)", "L     R14,4(,R13)", "SRL   R11,"},
    {"s370-xa", ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT, 8, "SRL   R11,6", "STM   R14,R12,12(R13)", "L     R14,4(,R13)", "SRL   R11,"},
    {"s370", ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, 8, "SRL   R11,6", "STM   R14,R12,12(R13)", "L     R14,4(,R13)", "SRL   R11,"},
    {"x86-64", ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
    {"x86-64 Win64", ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, 16, NULL, NULL, NULL, NULL},
    {"arm64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
    {"ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
    {"ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
    {"ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, 16, NULL, NULL, NULL, NULL},
};

enum { ARGS = 9 };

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
static char *generate(const target_t *target, size_t align, bool dynamic, size_t fixed, bool *generated)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "realign");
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
    char *assembly = NULL;
    size_t length = 0;
    *generated = ok && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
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
    }
    if (failures == 0)
        printf("frame_realign_regression: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
