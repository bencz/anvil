/* x86 16-bit immediates on CPU models whose decoder stalls on a
 * length-changing prefix (x86_tuning_length_changing_prefixes): a 16-bit
 * compare, arithmetic memory update or move whose immediate would take 16
 * bits takes the constant from a register on such a model (a storage
 * compare through an extension loads extended and compares at 32 bits),
 * and keeps the immediate on a model without the stall, or when it fits
 * imm8 (arithmetic and compares only: a move has no imm8 form).  An
 * unsigned compare keeps c where c + 1 would stall (x u> 127 stays
 * `cmpw $127`).  Checked
 * at O0 (the storage compare through the extension) and O2 (where the
 * optimizer narrows that compare to 16 bits) on x86-64 and i386. */
#include "anvil/anvil.h"
#include "anvil/anvil_opt.h"
#include "asm_text.h"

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

typedef enum {
    STORAGE,  /* zext(*p) u< 1000, a u32 compare */
    REGISTER, /* x u< 1000 on u16 */
    SMALL,    /* x u< 100 on u16: imm8 */
    STORE,    /* *p = 1000 */
    UPDATE,   /* *p += 1000 */
    UPDATE_SMALL, /* *p += 100: imm8 */
    ABOVE     /* x u> 127 on u16: x u>= 128 leaves imm8 */
} shape_t;

static char *generate(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_opt_level_t level, shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx)
        return NULL;
    anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, level);
    anvil_module_t *module = anvil_module_create(ctx, "LCP");
    anvil_type_t *u16 = anvil_type_u16(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u16), u16};
    bool returns = shape == STORAGE || shape == REGISTER || shape == SMALL || shape == ABOVE;
    anvil_func_t *func = anvil_func_create(module, "lcp", anvil_type_func(ctx, returns ? i32 : anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *p = anvil_func_get_param(func, 0), *x = anvil_func_get_param(func, 1);
    switch (shape) {
    case STORAGE: {
        anvil_value_t *wide = anvil_build_zext(ctx, anvil_build_load(ctx, u16, p, "v"), anvil_type_u32(ctx), "w");
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, wide, anvil_const_u32(ctx, 1000), "c"), i32, "r"));
        break;
    }
    case REGISTER:
    case SMALL:
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, x, anvil_const_u16(ctx, shape == SMALL ? 100 : 1000), "c"), i32, "r"));
        break;
    case ABOVE:
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_ugt(ctx, x, anvil_const_u16(ctx, 127), "c"), i32, "r"));
        break;
    case STORE:
        anvil_build_store(ctx, anvil_const_u16(ctx, 1000), p);
        anvil_build_ret_void(ctx);
        break;
    case UPDATE:
    case UPDATE_SMALL:
        anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, u16, p, "v"), anvil_const_u16(ctx, shape == UPDATE ? 1000 : 100), "s"), p);
        anvil_build_ret_void(ctx);
        break;
    }
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        fprintf(stderr, "codegen: %s\n", anvil_ctx_get_error(ctx));
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    unsigned stalls; /* 1: arithmetic and compares, 2: moves */
} model_case_t;

/* Agner Fog's findings (x86_tuning.c): Haswell stalls on arithmetic
 * only, Core 2, Ice Lake, Rocket Lake and the Pentium III on moves too, Zen and the
 * Pentium 4 on neither; the generic x86-64 level as the Intel union. */
static const model_case_t models[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 1},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_CORE2, 3},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ICELAKE, 3},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ROCKETLAKE, 3},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, 3},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ZEN, 0},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM3, 3},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 0},
};

typedef struct {
    shape_t shape;
    unsigned stall;     /* the model's stall kind it depends on (0: none) */
    const char *kept;   /* printed without that stall */
    const char *stalled; /* printed with it */
    const char *narrowed; /* printed with it once the optimizer narrowed the compare (NULL: stalled) */
} shape_case_t;

static const shape_case_t shapes[] = {
    {STORAGE, 1, "\tcmpw $1000,", "\tcmpl $1000,", "\tcmpw %"},
    {REGISTER, 1, "\tcmpw $1000,", "\tcmpw %", NULL},
    {SMALL, 0, "\tcmpw $100,", "\tcmpw $100,", NULL},
    {STORE, 2, "\tmovw $1000,", "\tmovw %", NULL},
    {UPDATE, 1, "\taddw $1000,", "\taddw %", NULL},
    {UPDATE_SMALL, 0, "\taddw $100,", "\taddw $100,", NULL},
    {ABOVE, 1, "\tcmpw $128,", "\tcmpw $127,", NULL},
};

int main(void)
{
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t m = 0; m < sizeof(models) / sizeof(models[0]); m++) {
        for (size_t s = 0; s < sizeof(shapes) / sizeof(shapes[0]); s++) {
            for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
                const shape_case_t *shape = &shapes[s];
                char *assembly = generate(models[m].arch, models[m].cpu, levels[l], shape->shape);
                bool stalls = (models[m].stalls & shape->stall) != 0;
                const char *stalled = levels[l] != ANVIL_OPT_NONE && shape->narrowed ? shape->narrowed : shape->stalled;
                const char *expected = stalls ? stalled : shape->kept;
                bool ok = assembly && has_line(assembly, expected, NULL) && (!stalls || !has_line(assembly, shape->kept, NULL));
                char message[160];
                snprintf(message, sizeof(message), "arch %d cpu %d O%d shape %d: `%s`", (int)models[m].arch, (int)models[m].cpu, (int)levels[l], (int)shape->shape,
                         expected + 1);
                CHECK(ok, message);
                if (!ok && assembly)
                    fprintf(stderr, "%s\n", assembly);
                free(assembly);
            }
        }
    }
    if (failures) {
        fprintf(stderr, "length_changing_prefix_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("length_changing_prefix_regression: all checks passed\n");
    return 0;
}
