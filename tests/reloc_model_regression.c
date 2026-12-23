/* Relocation models: which targets offer position independence, and how
 * each spells references to symbols that may live in another module. */
#include <anvil/anvil.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_x86_64_mir.h>
#include "platform/host.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    const char *assembler_target;  /* NULL: no cross assembly */
    const char *got_load;          /* spelling of a GOT-relative access */
    const char *own_symbol;        /* this module's own internal global */
    const char *call_external;     /* how the external function is called */
} reloc_case_t;

/* int extern_value; static int own_value; int ext_fn(int);
 * int use(void) { return extern_value + own_value + ext_fn(1); } */
static char *build(const reloc_case_t *c, anvil_reloc_model_t model, anvil_error_t *set_result)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    char *text = NULL;
    if (!ctx || anvil_ctx_set_target(ctx, c->arch) != ANVIL_OK || anvil_ctx_set_abi(ctx, c->abi) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    *set_result = anvil_ctx_set_reloc_model(ctx, model);
    if (*set_result == ANVIL_OK) {
        anvil_module_t *mod = anvil_module_create(ctx, "reloc");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_value_t *ext = anvil_module_add_extern(mod, "extern_value", i32);
        anvil_value_t *own = anvil_module_add_global(mod, "own_value", i32, ANVIL_LINK_INTERNAL);
        anvil_global_set_initializer(own, anvil_const_i32(ctx, 3));
        anvil_type_t *params[] = { i32 };
        anvil_func_t *ext_fn = anvil_func_declare(mod, "ext_fn", anvil_type_func(ctx, i32, params, 1, false));
        anvil_func_t *use = anvil_func_create(mod, "use", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(use));
        anvil_value_t *zero = anvil_const_i32(ctx, 0);
        anvil_value_t *ext_ptr = anvil_build_gep(ctx, i32, ext, &zero, 1, "ext.ptr");
        anvil_value_t *own_ptr = anvil_build_gep(ctx, i32, own, &zero, 1, "own.ptr");
        anvil_value_t *arg = anvil_const_i32(ctx, 1), *called = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(ext_fn), &arg, 1, "called", &called);
        anvil_value_t *sum = anvil_build_add(ctx, anvil_build_load(ctx, i32, ext_ptr, "e"), anvil_build_load(ctx, i32, own_ptr, "o"), "s");
        anvil_build_ret(ctx, anvil_build_add(ctx, sum, called, "r"));
        size_t len = 0;
        if (anvil_module_codegen(mod, &text, &len) != ANVIL_OK)
            text = NULL;
    }
    anvil_ctx_destroy(ctx);
    return text;
}

static void test_reloc_models(void)
{
    static const reloc_case_t cases[] = {
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, NULL, "extern_value@GOTPCREL(%rip)", "own_value(%rip)", "call ext_fn@PLT" },
        { ANVIL_ARCH_X86, ANVIL_ABI_SYSV, NULL, "extern_value@GOT(", "own_value@GOTOFF(", "call *ext_fn@GOT(%eax)" },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "aarch64-linux-gnu", ":got:extern_value", ":lo12:own_value", "bl ext_fn" },
        { ANVIL_ARCH_PPC64LE, ANVIL_ABI_SYSV, "powerpc64le-linux-gnu", "extern_value@got@ha", "own_value@toc@ha", "bl ext_fn" },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_SYSV, "powerpc-linux-gnu", "extern_value@got(", "(own_value-.L", "ext_fn@got(%r12)" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const reloc_case_t *c = &cases[i];
        anvil_error_t set = ANVIL_OK;
        char *pic = build(c, ANVIL_RELOC_PIC, &set);
        CHECK(set == ANVIL_OK && pic, "ELF targets should produce shared-object code");
        if (pic) {
            CHECK(strstr(pic, c->got_load) != NULL, "a symbol another module defines is reached through the GOT");
            CHECK(strstr(pic, c->own_symbol) != NULL, "an internal symbol is reached directly, position-independently");
            CHECK(strstr(pic, c->call_external) != NULL, "an external function is called through the PLT or GOT");
            if (c->assembler_target)
                CHECK(anvil_test_host.cross_assemble(pic, c->assembler_target) <= 0, "position-independent code should assemble");
            free(pic);
        }
        char *fixed = build(c, ANVIL_RELOC_STATIC, &set);
        CHECK(fixed && strstr(fixed, "GOT") == NULL && strstr(fixed, ":got:") == NULL && strstr(fixed, "@got") == NULL,
              "static code does not use the GOT");
        free(fixed);
    }
}

static void test_model_selection(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    CHECK(anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC) == ANVIL_ERR_NO_TARGET, "a target comes first");
    CHECK(anvil_ctx_set_target(ctx, ANVIL_ARCH_X86_64) == ANVIL_OK, "x86-64 should be selectable");
    CHECK(anvil_ctx_get_reloc_model(ctx) == ANVIL_RELOC_STATIC, "ELF defaults to static code");
    CHECK(anvil_ctx_set_abi(ctx, ANVIL_ABI_DARWIN) == ANVIL_OK && anvil_ctx_get_reloc_model(ctx) == ANVIL_RELOC_PIE,
          "Mach-O code is always position-independent");
    CHECK(anvil_ctx_set_abi(ctx, ANVIL_ABI_WIN64) == ANVIL_OK && anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC) == ANVIL_ERR_INVALID_ARG,
          "Win64 has no GOT-based model");
    anvil_ctx_destroy(ctx);

    ctx = anvil_ctx_create();
    CHECK(anvil_ctx_set_target(ctx, ANVIL_ARCH_ZARCH) == ANVIL_OK &&
          anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC) == ANVIL_ERR_INVALID_ARG &&
          anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_STATIC) == ANVIL_OK, "HLASM output stays static (the binder relocates)");
    anvil_ctx_destroy(ctx);
}

/* Position-independent code returning the address of byte `addend` of an
 * extern byte array (8 GiB, so every addend below stays inside it), under
 * `abi` (Mach-O is position-independent already). */
static char *far_got_code_abi(anvil_arch_t arch, anvil_abi_t abi, int64_t addend)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    char *text = NULL;
    size_t len = 0;
    bool ready = ctx && (abi == ANVIL_ABI_DEFAULT || anvil_ctx_set_abi(ctx, abi) == ANVIL_OK) &&
                 (abi == ANVIL_ABI_DARWIN || anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC) == ANVIL_OK);
    if (ready) {
        anvil_module_t *mod = anvil_module_create(ctx, "far");
        anvil_type_t *i8 = anvil_type_i8(ctx);
        anvil_type_t *array = anvil_type_array(ctx, i8, (size_t)1 << 33);
        anvil_value_t *bytes = anvil_module_add_extern(mod, "far_bytes", array);
        anvil_value_t *index[] = {anvil_const_i32(ctx, 0), anvil_const_i64(ctx, addend)};
        anvil_value_t *element = bytes ? anvil_const_gep(anvil_const_symbol_addr(bytes), array, index, 2) : NULL;
        anvil_func_t *far = anvil_func_create(mod, "far", anvil_type_func(ctx, anvil_type_ptr(ctx, i8), NULL, 0, false), ANVIL_LINK_EXTERNAL);
        if (far)
            anvil_set_insert_point(ctx, anvil_func_get_entry(far));
        if (!element || !far || !anvil_build_ret(ctx, element) || anvil_module_codegen(mod, &text, &len) != ANVIL_OK)
            text = NULL;
    }
    anvil_ctx_destroy(ctx);
    return text;
}

static char *far_got_code(anvil_arch_t arch, int64_t addend)
{
    return far_got_code_abi(arch, ANVIL_ABI_DEFAULT, addend);
}

/* x86-64 MachineIR keeping twelve far GOT addresses (each past 32 bits
 * from the symbol) live across a call, more than the callee-saved
 * registers hold: the allocator spills some and reloads them.  It would not
 * recompute one at a reload, where the instruction's R11 temporary could be
 * the reload's register (the rematerialization rule refuses an instruction
 * with printer scratch). */
static void test_far_got_addend_spilled(void)
{
    enum { LIVE = 12 };
    anvil_mir_func_t *mir = anvil_mir_func_create("far_live");
    anvil_mir_vreg_t addresses[LIVE];
    bool built = mir != NULL;
    for (int i = 0; built && i < LIVE; i++) {
        addresses[i] = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
        built = anvil_mir_add_instr_symbol_imm(mir, ANVIL_MIR_OP_SYMBOL_ADDR, addresses[i], NULL, 0, "far_bytes", (INT64_C(1) << 32) + i) &&
                anvil_mir_set_instr_symbol_got(mir, anvil_mir_num_instrs(mir) - 1, true);
    }
    built = built && anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "sink", ANVIL_CC_SYSV, false, 0);
    for (int i = 0; built && i < LIVE; i++) {
        anvil_mir_vreg_t stored[] = {addresses[i], addresses[(i + 1) % LIVE]};
        built = anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2);
    }
    built = built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(built, "the far GOT addresses MachineIR should build");
    char *text = NULL;
    size_t len = 0;
    bool printed = built && anvil_x86_64_regalloc_mir(mir) && anvil_x86_64_emit_mir(mir, &text, &len) && text;
    CHECK(printed, "far GOT addresses live across a call allocate and print");
    if (text) {
        CHECK(!strstr(text, "%r11, %r11"), "no far GOT address is built in its own temporary");
        CHECK(anvil_test_host.cross_assemble(text, "x86_64-linux-gnu") <= 0, "the far GOT addresses assemble");
    }
    free(text);
    anvil_mir_func_destroy(mir);
}

/* PowerPC adds a GOT address's addend right after the load: nothing for 0,
 * one addi within 16 signed bits, otherwise addis with the high half
 * (rounded for the low half's sign) and addi with the low half, addis alone
 * for a multiple of 2^16.  PPC32 adds modulo 2^32, so every offset takes
 * one addi or that pair, by its 32-bit value; PPC64 builds an offset beyond
 * the pair's reach (-0x80008000 to 0x7fff7fff) in r0. */
static void test_far_got_addend_ppc(void)
{
    enum { ALL, PPC32_ONLY, PPC64_ONLY };
    static const struct {
        int64_t addend;
        int targets;
        const char *add;
    } cases[] = {
        {0, ALL, ""},
        {32767, ALL, "\taddi %r3, %r3, 32767\n"},
        {-32768, ALL, "\taddi %r3, %r3, -32768\n"},
        {32768, ALL, "\taddis %r3, %r3, 1\n\taddi %r3, %r3, -32768\n"},
        {-32769, ALL, "\taddis %r3, %r3, -1\n\taddi %r3, %r3, 32767\n"},
        {65536, ALL, "\taddis %r3, %r3, 1\n"},
        {48000, ALL, "\taddis %r3, %r3, 1\n\taddi %r3, %r3, -17536\n"},
        {-48000, ALL, "\taddis %r3, %r3, -1\n\taddi %r3, %r3, 17536\n"},
        {INT64_C(0x7fff8000), PPC32_ONLY, "\taddis %r3, %r3, -32768\n\taddi %r3, %r3, -32768\n"},
        {INT64_C(0xfffffff0), PPC32_ONLY, "\taddi %r3, %r3, -16\n"},
        {INT64_C(0x100000005), PPC32_ONLY, "\taddi %r3, %r3, 5\n"},
        {-INT64_C(0x80008000), PPC64_ONLY, "\taddis %r3, %r3, -32768\n\taddi %r3, %r3, -32768\n"},
        {-INT64_C(0x80008001), PPC64_ONLY, "\tli %r0, -1\n\tsldi %r0, %r0, 32\n\toris %r0, %r0, 32767\n\tori %r0, %r0, 32767\n\tadd %r3, %r3, %r0\n"},
        {INT64_C(0x7fff8000), PPC64_ONLY, "\tlis %r0, 32767\n\tori %r0, %r0, 32768\n\tadd %r3, %r3, %r0\n"},
        {INT64_C(0x100000000), PPC64_ONLY, "\tli %r0, 1\n\tsldi %r0, %r0, 32\n\tadd %r3, %r3, %r0\n"},
    };
    static const struct {
        anvil_arch_t arch;
        bool is_64;
        const char *assembler_target;
        const char *gnu_as;
        const char *gnu_flags;
        const char *got_load;
    } targets[] = {
        {ANVIL_ARCH_PPC32, false, "powerpc-linux-gnu", "powerpc64-linux-gnu-as", "-a32 -mbig", "\tlwz %r3, far_bytes@got(%r3)\n"},
        {ANVIL_ARCH_PPC64, true, "powerpc64-linux-gnu", "powerpc64-linux-gnu-as", "-a64 -mbig", "\tld %r3, far_bytes@got@l(%r3)\n"},
        {ANVIL_ARCH_PPC64LE, true, "powerpc64le-linux-gnu", "powerpc64le-linux-gnu-as", "-a64 -mlittle", "\tld %r3, far_bytes@got@l(%r3)\n"},
    };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            if (cases[c].targets == (targets[t].is_64 ? PPC32_ONLY : PPC64_ONLY))
                continue;
            char *text = far_got_code(targets[t].arch, cases[c].addend);
            const char *load = text ? strstr(text, targets[t].got_load) : NULL;
            const char *after = load ? load + strlen(targets[t].got_load) : NULL;
            size_t add = strlen(cases[c].add);
            /* The addend is then complete: no further add on the result. */
            bool added = after && strncmp(after, cases[c].add, add) == 0 && strncmp(after + add, "\tadd", 4) != 0;
            char message[160];
            snprintf(message, sizeof(message), "PowerPC GOT address %lld bytes on: the load, then the add that holds it", (long long)cases[c].addend);
            CHECK(added, message);
            if (text && !added)
                fprintf(stderr, "%s\n", text);
            if (text) {
                CHECK(anvil_test_host.cross_assemble(text, targets[t].assembler_target) <= 0, "the GOT addend assembles");
                CHECK(anvil_test_host.gnu_assemble(text, targets[t].gnu_as, targets[t].gnu_flags) <= 0, "the GOT addend assembles with GNU as");
            }
            free(text);
        }
    }
}

/* ARM64 adds a GOT address's addend right after the load (ELF and Mach-O):
 * nothing for 0, one ADD or SUB when its 12-bit field holds the magnitude
 * plain or shifted left 12, two below 2^24 when building the magnitude takes
 * more than one instruction, otherwise the magnitude of a negative offset
 * built in x16 and subtracted, or a positive one built and added. */
static void test_far_got_addend_arm64(void)
{
    static const struct {
        anvil_abi_t abi;
        const char *assembler_target;
        const char *got_load;
    } abis[] = {
        {ANVIL_ABI_SYSV, "aarch64-linux-gnu", "\tldr x0, [x0, :got_lo12:far_bytes]\n"},
        {ANVIL_ABI_DARWIN, "arm64-apple-macos13", "\tldr x0, [x0, _far_bytes@GOTPAGEOFF]\n"},
    };
    static const struct {
        int64_t addend;
        const char *add;
    } cases[] = {
        {0, ""},
        {4095, "\tadd x0, x0, #4095\n"},
        {-4095, "\tsub x0, x0, #4095\n"},
        {4096, "\tadd x0, x0, #1, lsl #12\n"},
        {-8192, "\tsub x0, x0, #2, lsl #12\n"},
        {0x12345, "\tadd x0, x0, #18, lsl #12\n\tadd x0, x0, #837\n"},
        {-0x12345, "\tsub x0, x0, #18, lsl #12\n\tsub x0, x0, #837\n"},
        {48000, "\tmov x16, #48000\n\tadd x0, x0, x16\n"},
        {-48000, "\tmov x16, #48000\n\tsub x0, x0, x16\n"},
        {0xffffff, "\torr x16, xzr, #0xffffff\n\tadd x0, x0, x16\n"},
        {0x1000000, "\tmov x16, #16777216\n\tadd x0, x0, x16\n"},
        {INT64_C(0x123456789), "\tmov x16, #26505\n\tmovk x16, #9029, lsl #16\n\tmovk x16, #1, lsl #32\n\tadd x0, x0, x16\n"},
    };
    const size_t count = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < count * (sizeof(abis) / sizeof(abis[0])); i++) {
        size_t a = i / count, c = i % count;
        char *text = far_got_code_abi(ANVIL_ARCH_ARM64, abis[a].abi, cases[c].addend);
        const char *load = text ? strstr(text, abis[a].got_load) : NULL;
        const char *after = load ? load + strlen(abis[a].got_load) : NULL;
        size_t add = strlen(cases[c].add);
        bool added = after && strncmp(after, cases[c].add, add) == 0 && strncmp(after + add, "\tadd", 4) != 0 && strncmp(after + add, "\tsub", 4) != 0;
        char message[160];
        snprintf(message, sizeof(message), "ARM64 GOT address %lld bytes on: the load, then the add that holds it", (long long)cases[c].addend);
        CHECK(added, message);
        if (text && !added)
            fprintf(stderr, "%s\n", text);
        if (text)
            CHECK(anvil_test_host.cross_assemble(text, abis[a].assembler_target) <= 0, "the ARM64 GOT addend assembles");
        free(text);
    }
}

/* x86 adds a far GOT addend through a 32-bit field, in either direction;
 * x86-64 one past 32 bits through R11, and i386 an addend past 32 bits
 * modulo 2^32 (the address is 32 bits). */
static void test_far_got_addend(void)
{
    char *narrow = far_got_code(ANVIL_ARCH_X86, INT64_C(0x100000005));
    CHECK(narrow && strstr(narrow, "@GOT(") && strstr(narrow, "\taddl $5, %") && !strstr(narrow, "4294967301"),
          "i386 adds a GOT addend modulo 2^32");
    if (narrow)
        CHECK(anvil_test_host.cross_assemble(narrow, "i386-linux-gnu") <= 0, "the wrapped i386 GOT addend assembles");
    free(narrow);

    char *wide = far_got_code(ANVIL_ARCH_X86_64, INT64_C(0x100000000));
    CHECK(wide && strstr(wide, "\tmovq far_bytes@GOTPCREL(%rip), %rax\n\tmovabsq $4294967296, %r11\n\taddq %r11, %rax\n"),
          "x86-64 adds a GOT addend past 32 bits through R11");
    if (wide && failures)
        fprintf(stderr, "%s\n", wide);
    if (wide)
        CHECK(anvil_test_host.cross_assemble(wide, "x86_64-linux-gnu") <= 0, "the wide x86-64 GOT addend assembles");
    free(wide);
    test_far_got_addend_spilled();

    static const struct {
        anvil_arch_t arch;
        const char *assembler_target;
        const char *got;
        const char *offset[2];
    } cases[] = {
        {ANVIL_ARCH_X86_64, "x86_64-linux-gnu", "far_bytes@GOTPCREL(%rip)", {"48000", "-48000"}},
        {ANVIL_ARCH_X86, "i386-linux-gnu", "far_bytes@GOT(", {"48000", "-48000"}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (int negative = 0; negative < 2; negative++) {
            char *text = far_got_code(cases[i].arch, negative ? -48000 : 48000);
            size_t offsets = 0;
            for (const char *at = text ? strstr(text, "48000") : NULL; at; at = strstr(at + 1, "48000"))
                offsets++;
            bool spelled = text && offsets == 1 && strstr(text, cases[i].offset[negative]) && (negative || !strstr(text, "-48000"));
            CHECK(text && strstr(text, cases[i].got), "the external symbol's address comes from the GOT");
            CHECK(spelled, "the 48000-byte offset is added once after the GOT load, with its sign, in a form that holds it");
            if (text && !spelled)
                fprintf(stderr, "%s\n", text);
            if (text)
                CHECK(anvil_test_host.cross_assemble(text, cases[i].assembler_target) <= 0, "the far GOT addend assembles");
            free(text);
        }
    }
}

int main(void)
{
    test_model_selection();
    test_reloc_models();
    test_far_got_addend_ppc();
    test_far_got_addend_arm64();
    test_far_got_addend();
    if (failures) {
        fprintf(stderr, "%d relocation model check(s) failed\n", failures);
        return 1;
    }
    printf("relocation model regression tests passed\n");
    return 0;
}
