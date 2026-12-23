/* Generates f(p, q), *q = *p with a call of g between, for a PowerPC
 * target on POWER8: the vector stays in v20, which calls preserve, so f
 * saves and restores it.  tests/vector_call_shim.c checks under qemu that
 * the copy is right and that f gives its caller v20 back.
 * Usage: vector_call_codegen OUTPUT.s ppc64|ppc64le OPT */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 4)
        return 1;
    anvil_arch_t arch = strcmp(argv[2], "ppc64le") == 0 ? ANVIL_ARCH_PPC64LE : ANVIL_ARCH_PPC64;
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx || anvil_ctx_set_cpu(ctx, ANVIL_CPU_PPC64_POWER8) != ANVIL_OK)
        return 1;
    anvil_ctx_set_opt_level(ctx, atoi(argv[3]) ? ANVIL_OPT_STANDARD : ANVIL_OPT_NONE);
    anvil_module_t *module = anvil_module_create(ctx, "vector_call");
    anvil_type_t *lanes = anvil_type_vector(ctx, anvil_type_i32(ctx), 4), *pointer = anvil_type_ptr(ctx, lanes);
    anvil_type_t *void_type = anvil_type_void(ctx), *params[] = {pointer, pointer};
    anvil_func_t *g = anvil_func_declare(module, "g", anvil_type_func(ctx, void_type, NULL, 0, false));
    anvil_func_t *f = anvil_func_create(module, "f", anvil_type_func(ctx, void_type, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(f));
    anvil_value_t *value = anvil_build_load(ctx, lanes, anvil_func_get_param(f, 0), "value");
    bool valid = anvil_build_call_checked(ctx, anvil_func_get_value(g), NULL, 0, NULL, NULL) &&
                 anvil_build_store(ctx, value, anvil_func_get_param(f, 1)) && anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    valid = valid && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
    FILE *output = valid ? fopen(argv[1], "w") : NULL;
    valid = output && fwrite(assembly, 1, length, output) == length;
    if (output)
        valid = fclose(output) == 0 && valid;
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid ? 0 : 1;
}
