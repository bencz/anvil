/* Alignment beyond a type's own (C's _Alignas): record members
 * (anvil_type_struct_set_body_aligned / anvil_type_union_set_body_aligned),
 * globals (anvil_global_set_alignment) and allocas
 * (anvil_build_alloca_aligned), on every target, within the limits the
 * target reports (anvil_ctx_max_stack_alignment,
 * anvil_ctx_max_global_alignment) and refused beyond them; and the frame
 * layout aligning each slot's address over a frame base that lies off an
 * aligned boundary (anvil_mir_layout_frame_slots). */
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
    /* The most an object on the stack (an automatic one, a by-value
     * argument's copy) and a global take (anvil_ctx_max_stack_alignment: a
     * page where the prologue realigns the frame). */
    size_t stack_align, global_align;
    const char *aligned_16; /* how the printer aligns a global to 16 (NULL: refused) */
    anvil_abi_t abi;
} target_t;

enum { PAGE = ANVIL_MIR_FRAME_ALIGN_MAX };

static const target_t targets[] = {
    {"x86-64", ANVIL_ARCH_X86_64, 16, 65536, "\t.p2align 4\n", ANVIL_ABI_DEFAULT},
    {"i386", ANVIL_ARCH_X86, PAGE, 65536, "\t.p2align 4\n", ANVIL_ABI_DEFAULT},
    {"i386 Win32", ANVIL_ARCH_X86, PAGE, 8192, "\t.p2align 4\n", ANVIL_ABI_WIN64},
    {"arm64", ANVIL_ARCH_ARM64, 16, 65536, "\t.p2align 4\n", ANVIL_ABI_DEFAULT},
    {"ppc32", ANVIL_ARCH_PPC32, 16, 65536, "\t.p2align 4\n", ANVIL_ABI_DEFAULT},
    {"ppc64", ANVIL_ARCH_PPC64, 16, 65536, "\t.p2align 4\n", ANVIL_ABI_DEFAULT},
    {"ppc64le", ANVIL_ARCH_PPC64LE, 16, 65536, "\t.p2align 4\n", ANVIL_ABI_DEFAULT},
    {"s370", ANVIL_ARCH_S370, PAGE, 8, NULL, ANVIL_ABI_DEFAULT},
    {"s370-xa", ANVIL_ARCH_S370_XA, PAGE, 8, NULL, ANVIL_ABI_DEFAULT},
    {"s390", ANVIL_ARCH_S390, PAGE, 8, NULL, ANVIL_ABI_DEFAULT},
    {"zarch", ANVIL_ARCH_ZARCH, PAGE, 8, NULL, ANVIL_ABI_DEFAULT},
    {"zarch Linux", ANVIL_ARCH_ZARCH, PAGE, 65536, "\t.p2align 4\n", ANVIL_ABI_SYSV},
    {"m68k", ANVIL_ARCH_M68K, PAGE, 65536, "\t.p2align 4\n", ANVIL_ABI_DEFAULT},
    {"x86-64 Win64", ANVIL_ARCH_X86_64, 16, 8192, "\t.p2align 4\n", ANVIL_ABI_WIN64},
    {"x86-64 Darwin", ANVIL_ARCH_X86_64, 16, 32768, "\t.p2align 4\n", ANVIL_ABI_DARWIN},
    {"arm64 Darwin", ANVIL_ARCH_ARM64, 16, 32768, "\t.p2align 4\n", ANVIL_ABI_DARWIN},
};

static anvil_ctx_t *target_context(const target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (ctx && target->abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, target->abi) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    return ctx;
}

/* { i8; _Alignas(16) i32; i8 } and union { _Alignas(16) i8; i32 }. */
static void check_records(const target_t *target, anvil_ctx_t *ctx)
{
    anvil_type_t *i8 = anvil_type_i8(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *fields[] = {i8, i32, i8};
    size_t aligns[] = {0, 16, 0};
    anvil_type_t *record = anvil_type_named_struct(ctx, "aligned_record");
    CHECK(anvil_type_struct_set_body_aligned(record, fields, aligns, 3), "a struct with an aligned member takes its body");
    CHECK(anvil_type_struct_field_offset(record, 1) == 16 && anvil_type_struct_field_offset(record, 2) == 20 && anvil_type_size(record) == 32 &&
              anvil_type_align(record) == 16,
          "the aligned member starts on its alignment, which the struct takes");
    anvil_type_t *members[] = {i8, i32};
    size_t member_aligns[] = {16, 0};
    anvil_type_t *both = anvil_type_named_struct(ctx, "aligned_union");
    CHECK(anvil_type_union_set_body_aligned(both, members, member_aligns, 2) && anvil_type_size(both) == 16 && anvil_type_align(both) == 16,
          "a union takes its aligned member's alignment and rounds its size to it");
    size_t odd[] = {0, 3, 0}, weaker[] = {0, anvil_type_align(i32) / 2, 0};
    CHECK(!anvil_type_struct_set_body_aligned(anvil_type_named_struct(ctx, "odd"), fields, odd, 3) &&
              !anvil_type_struct_set_body_aligned(anvil_type_named_struct(ctx, "weaker"), fields, weaker, 3),
          "an alignment that is not a power of two, or below the member's own, is refused");
}

/* A global aligned to `align`; whether code generation succeeds, and its
 * assembly. */
static bool generate_global(const target_t *target, size_t align, char **assembly)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "aligned_globals");
    anvil_value_t *global = anvil_module_add_global(module, "aligned", anvil_type_i32(ctx), ANVIL_LINK_EXTERNAL);
    bool ok = global && anvil_global_set_initializer(global, anvil_const_i32(ctx, 7)) && anvil_global_set_alignment(global, align) &&
              anvil_global_alignment(global) == align;
    size_t length = 0;
    *assembly = NULL;
    ok = ok && anvil_module_codegen(module, assembly, &length) == ANVIL_OK && *assembly;
    if (global && anvil_global_alignment(global) == align && !ok)
        CHECK(strstr(anvil_ctx_get_error(ctx), "aligned to"), "a refused global's error keeps its cause");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* int f(void) { _Alignas(align) int x = 1; return ((uintptr_t)&x & (align - 1)) + x; } */
static bool generate_alloca(const target_t *target, size_t align)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "aligned_locals");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *word = anvil_ctx_get_arch_info(ctx)->ptr_size == 8 ? anvil_type_i64(ctx) : i32;
    anvil_func_t *func = anvil_func_create(module, "aligned_local", anvil_type_func(ctx, word, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *slot = anvil_build_alloca_aligned(ctx, i32, align, "x");
    bool ok = slot != NULL;
    if (ok) {
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), slot);
        anvil_value_t *address = anvil_build_ptrtoint(ctx, slot, word, "address");
        anvil_value_t *mask = word == i32 ? anvil_const_i32(ctx, (int32_t)(align - 1)) : anvil_const_i64(ctx, (int64_t)(align - 1));
        anvil_value_t *low = anvil_build_and(ctx, address, mask, "low");
        anvil_value_t *value = anvil_build_load(ctx, i32, slot, "value");
        anvil_value_t *wide = word == i32 ? value : anvil_build_zext(ctx, value, word, "wide");
        anvil_build_ret(ctx, anvil_build_add(ctx, low, wide, "sum"));
    }
    char *assembly = NULL;
    size_t length = 0;
    ok = ok && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    if (slot && !ok)
        CHECK(strstr(anvil_ctx_get_error(ctx), "lowering failed for function aligned_local: An object on the stack aligned to"),
              "a refused alloca's error names the function and keeps its cause");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* int f(struct { i8; _Alignas(align) i8 } v) { return v.second; }, the
 * record passed by value (BYVAL): its copy lands in a frame slot, so its
 * alignment too is at most the stack's. */
static bool generate_parameter(const target_t *target, size_t align)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = anvil_module_create(ctx, "aligned_parameters");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *fields[] = {i8, i8};
    size_t aligns[] = {0, align};
    anvil_type_t *record = anvil_type_named_struct(ctx, "aligned_parameter");
    bool ok = anvil_type_struct_set_body_aligned(record, fields, aligns, 2);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, record)};
    anvil_param_attr_t attrs[] = {ANVIL_PARAM_BYVAL};
    anvil_func_t *func = ok ? anvil_func_create(module, "take", anvil_type_func_attrs(ctx, i32, params, attrs, 1, false, ANVIL_CC_DEFAULT), ANVIL_LINK_EXTERNAL) : NULL;
    if (func) {
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *second = anvil_build_struct_gep(ctx, record, anvil_func_get_param(func, 0), 1, "second");
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_load(ctx, i8, second, "byte"), i32, "value"));
    }
    char *assembly = NULL;
    size_t length = 0;
    ok = func && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    if (func && !ok)
        CHECK(strstr(anvil_ctx_get_error(ctx), "A value passed or returned aligned to"), "a refused parameter's error keeps its cause");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* Slots of 3 bytes on 1, 16 and 8, then 4 on 16, over a base `misalign`
 * bytes above a 16-byte boundary: every slot's address (the base plus its
 * start, or minus its end when addressed downward) on its alignment. */
static void check_frame_layout(void)
{
    const target_t *target = &(const target_t){"frame layout", ANVIL_ARCH_X86, 0, 0, NULL, ANVIL_ABI_DEFAULT};
    static const uint32_t aligns[] = {1, 16, 8, 16};
    static const size_t sizes[] = {3, 3, 3, 4};
    anvil_mir_func_t *mir = anvil_mir_func_create("frame");
    CHECK(mir != NULL, "a MachineIR function is created");
    if (!mir)
        return;
    for (size_t i = 0; i < 4; i++)
        CHECK(anvil_mir_add_frame_slot(mir, sizes[i], aligns[i]) == (int)i, "a frame slot is added");
    for (uint32_t misalign = 0; misalign < 16; misalign += 4) {
        for (int downward = 0; downward < 2; downward++) {
            int offsets[4], end = 0;
            bool laid = anvil_mir_layout_frame_slots(mir, 4, 4, 16, misalign, downward != 0, offsets, &end);
            CHECK(laid, "the frame slots are laid out");
            int previous_end = 4;
            for (size_t i = 0; laid && i < 4; i++) {
                long start = downward ? offsets[i] - (long)sizes[i] : offsets[i];
                long address = downward ? (long)misalign + 64 - offsets[i] : (long)misalign + offsets[i];
                CHECK(address % aligns[i] == 0, "each slot's address is on its alignment");
                CHECK(start >= previous_end, "the slots do not overlap");
                previous_end = (int)(start + (long)sizes[i]);
            }
            CHECK(!laid || end >= previous_end, "the frame ends after its last slot");
        }
    }
    CHECK(!anvil_mir_layout_frame_slots(mir, 0, 4, 8, 0, true, (int[4]){0}, &(int){0}), "a slot aligned beyond the stack's alignment is refused");
    anvil_mir_func_destroy(mir);
}

int main(void)
{
    check_frame_layout();
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        const target_t *target = &targets[t];
        anvil_ctx_t *ctx = target_context(target);
        CHECK(anvil_ctx_max_stack_alignment(ctx) == target->stack_align && anvil_ctx_max_global_alignment(ctx) == target->global_align,
              "the target reports its stack's and its object format's alignment");
        check_records(target, ctx);
        anvil_ctx_destroy(ctx);

        char *assembly = NULL;
        bool generated = generate_global(target, 16, &assembly);
        if (target->aligned_16) {
            const char *label = assembly ? strstr(assembly, "aligned:") : NULL;
            const char *align = assembly ? strstr(assembly, target->aligned_16) : NULL;
            CHECK(generated && label && align && align < label, "a global aligned to 16 is laid out on 16 bytes");
        } else {
            CHECK(!generated, "a global aligned beyond what HLASM places is refused");
        }
        free(assembly);
        generated = generate_global(target, 8, &assembly);
        CHECK(generated, "a global aligned to 8 generates");
        if (!target->aligned_16) {
            const char *label = assembly ? strstr(assembly, "ALIGNED  EQU") : NULL;
            const char *doubleword = assembly ? strstr(assembly, "DS    0D\nALIGNED") : NULL;
            CHECK(label && doubleword, "HLASM aligns a global aligned to 8 on a doubleword");
        }
        free(assembly);

        generated = generate_global(target, target->global_align * 2, &assembly);
        CHECK(!generated, "a global aligned beyond the object format's limit is refused");
        free(assembly);
        CHECK(generate_alloca(target, target->stack_align), "an object on the stack aligned to the stack's alignment generates");
        CHECK(!generate_alloca(target, target->stack_align * 2), "an object on the stack aligned beyond the stack's alignment is refused");
        CHECK(generate_parameter(target, target->stack_align), "a parameter aligned to the stack's alignment generates");
        CHECK(!generate_parameter(target, target->stack_align * 2), "a parameter aligned beyond the stack's alignment is refused");
    }
    if (failures == 0)
        printf("alignment_regression: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
