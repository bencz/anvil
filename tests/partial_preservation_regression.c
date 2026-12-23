/* Values wider than the bits a call preserves of a register (Win64 xmm6 to
 * xmm15 keep 128 bits, AAPCS64 v8 to v15 keep 64) do not survive the call
 * there, a spilled value reloaded into such a register included: after the
 * call it is reloaded, not read from the register.  Twenty vectors live
 * across a call spill; after the call, every register that holds none of
 * them must be written before it is read: the partially preserved ones
 * (Win64 xmm6 to xmm15, the spill scratch xmm13 to xmm15 among them;
 * ARM64 v8 to v15) and ARM64's clobbered spill scratch v16 to v19. */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VALUES 20

static int failures;

static void check(bool condition, const char *message, const char *assembly)
{
    if (!condition) {
        fprintf(stderr, "[FAIL] %s\n%s\n", message, assembly ? assembly : "(no assembly)");
        failures++;
    }
}

/* void wide(v *p, v *q, v *r, int c) { v[0..19] = p[0..19]; if (c) { *q = v19 * ... * v0; touch(); *r = v0 + ... + v19; } } */
static char *wide_across_call(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_abi_t abi, unsigned lanes, anvil_opt_level_t level)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx || (cpu && anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK) || (abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, abi) != ANVIL_OK) ||
        anvil_ctx_set_opt_level(ctx, level) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_module_t *module = anvil_module_create(ctx, "partial");
    anvil_type_t *vector = anvil_type_vector(ctx, anvil_type_f32(ctx), lanes), *pointer = anvil_type_ptr(ctx, vector);
    anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
    anvil_type_t *params[] = {pointer, pointer, pointer, i32};
    anvil_func_t *touch = anvil_func_declare(module, "touch", anvil_type_func(ctx, void_type, NULL, 0, false));
    anvil_func_t *func = anvil_func_create(module, "wide", anvil_type_func(ctx, void_type, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_tail_calls(func, false);
    anvil_block_t *body = anvil_block_create(func, "body"), *out = anvil_block_create(func, "out");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *values[VALUES];
    bool built = true;
    for (int i = 0; i < VALUES; i++) {
        anvil_value_t *index = anvil_const_i32(ctx, i);
        anvil_value_t *address = anvil_build_gep(ctx, vector, anvil_func_get_param(func, 0), &index, 1, "address");
        values[i] = anvil_build_load(ctx, vector, address, "value");
        built &= values[i] != NULL;
    }
    built = built && anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, anvil_func_get_param(func, 3), anvil_const_i32(ctx, 0), "taken"), body, out);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *product = values[VALUES - 1];
    for (int i = VALUES - 2; i >= 0; i--)
        product = anvil_build_fmul(ctx, product, values[i], "product");
    built = built && anvil_build_store(ctx, product, anvil_func_get_param(func, 1));
    anvil_value_t *result = NULL;
    built = built && anvil_build_call_checked(ctx, anvil_func_get_value(touch), NULL, 0, "", &result);
    anvil_value_t *sum = values[0];
    for (int i = 1; i < VALUES; i++)
        sum = anvil_build_fadd(ctx, sum, values[i], "sum");
    built = built && anvil_build_store(ctx, sum, anvil_func_get_param(func, 2)) && anvil_build_br(ctx, out);
    anvil_set_insert_point(ctx, out);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    if (!built || anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* The vector register an operand names (x86 %xmmN/%ymmN; ARM64 vN, qN,
 * dN, sN), -1 for another operand. */
static int vector_register(const char *operand, bool att)
{
    while (*operand == ' ' || *operand == '[' || *operand == '{')
        operand++;
    const char *digits = NULL;
    if (att && (strncmp(operand, "%xmm", 4) == 0 || strncmp(operand, "%ymm", 4) == 0))
        digits = operand + 4;
    else if (!att && strchr("vqds", operand[0]) && operand[1] >= '0' && operand[1] <= '9')
        digits = operand + 1;
    return digits && *digits >= '0' && *digits <= '9' ? atoi(digits) : -1;
}

/* Whether, after the first line starting with `call`, every read of a
 * register in `scratch` follows a write of it.  AT&T names the destination
 * last; ARM64 first (two in a load pair), none in stores.  A destination
 * also read (an accumulating form) counts as a read. */
static bool scratch_written_before_read(const char *assembly, const char *call, uint64_t scratch, bool att)
{
    const char *line = assembly ? strstr(assembly, call) : NULL;
    if (!line)
        return false;
    uint64_t written = 0;
    for (line = strchr(line, '\n'); line && line[1]; line = strchr(line + 1, '\n')) {
        const char *start = line + 1, *end = strchr(start, '\n');
        size_t length = end ? (size_t)(end - start) : strlen(start);
        char text[256];
        if (start[0] != '\t' || start[1] == '.')
            continue;
        if (length >= sizeof(text))
            return false;
        memcpy(text, start + 1, length - 1);
        text[length - 1] = '\0';
        char *operands = strchr(text, ' ');
        if (!operands)
            continue;
        *operands++ = '\0';
        bool store = !att && strncmp(text, "st", 2) == 0;
        bool pair = !att && strcmp(text, "ldp") == 0;
        bool accumulates = strstr(text, "fma") || strstr(text, "fml") || strcmp(text, "ins") == 0 || strncmp(text, "bs", 2) == 0;
        int registers[8], count = 0;
        for (char *operand = strtok(operands, ","); operand && count < 8; operand = strtok(NULL, ","))
            registers[count++] = vector_register(operand, att);
        int destination = store || count < 2 ? -1 : att ? count - 1 : 0;
        for (int i = 0; i < count; i++) {
            bool read = (i != destination || accumulates) && !(pair && i == 1);
            if (read && registers[i] >= 0 && (scratch >> registers[i] & 1) && !(written >> registers[i] & 1))
                return false;
        }
        for (int i = 0; i < count; i++) {
            if ((i == destination || (pair && i == 1)) && registers[i] >= 0)
                written |= UINT64_C(1) << registers[i];
        }
    }
    return true;
}

int main(void)
{
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
        char message[160];
        char *assembly = wide_across_call(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_ABI_WIN64, 8, levels[l]);
        snprintf(message, sizeof(message), "Win64 AVX at level %d: a YMM value in xmm6 to xmm15 does not survive the call", (int)levels[l]);
        check(assembly && strstr(assembly, "%ymm") && scratch_written_before_read(assembly, "\tcall touch", UINT64_C(0xffc0), true), message, assembly);
        free(assembly);
        assembly = wide_across_call(ANVIL_ARCH_ARM64, 0, ANVIL_ABI_DEFAULT, 4, levels[l]);
        snprintf(message, sizeof(message), "ARM64 at level %d: a 128-bit value in v8 to v15 or the scratch v16 to v19 is reloaded after the call", (int)levels[l]);
        check(assembly && scratch_written_before_read(assembly, "\tbl touch", UINT64_C(0xfff00), false), message, assembly);
        free(assembly);
    }
    if (failures)
        fprintf(stderr, "partial_preservation_regression: %d failures\n", failures);
    else
        printf("partial_preservation_regression: all checks passed\n");
    return failures ? 1 : 0;
}
