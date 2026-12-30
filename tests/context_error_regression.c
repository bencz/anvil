/* What a client learns when a context cannot be made: anvil_ctx_create_for_target
 * reports its cause through its error argument (no context is left to hold
 * one): an unknown architecture, or the error a backend's initialization
 * gave; anvil_ctx_set_target names an unknown architecture in the context's
 * message, and anvil_error_string describes every code.  The allocation
 * failures cannot be injected: anvil_test_fail_alloc_after works on a
 * context, and none exists yet. */
#include "anvil/anvil.h"

#include <stdio.h>
#include <string.h>

static int failures;

/* A backend for ARCH_FAILING whose initialization fails, registered before the built-in ones (which then refuse a
 * second backend for that architecture). */
enum { ARCH_FAILING = ANVIL_ARCH_PPC32 };

static anvil_error_t failing_init(anvil_backend_t *be, anvil_ctx_t *ctx)
{
    (void)be;
    (void)ctx;
    return ANVIL_ERR_CODEGEN;
}

static anvil_error_t no_codegen(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len)
{
    (void)be;
    (void)mod;
    (void)output;
    (void)len;
    return ANVIL_ERR_CODEGEN;
}

static void check(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "[FAIL] %s\n", message);
        failures++;
    }
}

static void test_create_for_target(void)
{
    const anvil_arch_t unknown[] = { ANVIL_ARCH_NONE, ANVIL_ARCH_COUNT, (anvil_arch_t)(ANVIL_ARCH_COUNT + 7) };
    for (size_t i = 0; i < sizeof unknown / sizeof unknown[0]; i++) {
        anvil_error_t error = ANVIL_OK;
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(unknown[i], &error);
        check(ctx == NULL && error == ANVIL_ERR_INVALID_ARG, "an unknown architecture gives no context and ANVIL_ERR_INVALID_ARG");
        anvil_ctx_destroy(ctx);
        check(anvil_ctx_create_for_target(unknown[i], NULL) == NULL, "an unknown architecture without an error argument");
    }
    anvil_error_t failed = ANVIL_OK;
    check(anvil_ctx_create_for_target((anvil_arch_t)ARCH_FAILING, &failed) == NULL && failed == ANVIL_ERR_CODEGEN,
          "a backend's failed initialization reaches the caller");
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++) {
        if (arch == ARCH_FAILING)
            continue;
        anvil_error_t error = ANVIL_ERR_IO;
        anvil_ctx_t *ctx = anvil_ctx_create_for_target((anvil_arch_t)arch, &error);
        check(ctx != NULL && error == ANVIL_OK, "every architecture gives a context and ANVIL_OK");
        anvil_ctx_destroy(ctx);
        ctx = anvil_ctx_create_for_target((anvil_arch_t)arch, NULL);
        check(ctx != NULL, "a context without an error argument");
        anvil_ctx_destroy(ctx);
    }
}

static void test_set_target_message(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    check(ctx != NULL, "a neutral context");
    if (!ctx)
        return;
    check(anvil_ctx_set_target(ctx, ANVIL_ARCH_COUNT) == ANVIL_ERR_INVALID_ARG, "set_target refuses an unknown architecture");
    check(anvil_ctx_get_last_error(ctx) == ANVIL_ERR_INVALID_ARG && strstr(anvil_ctx_get_error(ctx), "Unknown architecture") != NULL,
          "the context records the unknown architecture");
    check(anvil_ctx_set_target(ctx, ANVIL_ARCH_X86_64) == ANVIL_OK, "the neutral context still takes a target");
    anvil_ctx_destroy(ctx);
}

static void test_error_strings(void)
{
    const anvil_error_t codes[] = { ANVIL_OK,         ANVIL_ERR_NOMEM,      ANVIL_ERR_INVALID_ARG, ANVIL_ERR_INVALID_TYPE, ANVIL_ERR_INVALID_OP,
                                    ANVIL_ERR_NO_TARGET, ANVIL_ERR_NO_BACKEND, ANVIL_ERR_CODEGEN,     ANVIL_ERR_IO };
    const size_t count = sizeof codes / sizeof codes[0];
    const char *unknown = anvil_error_string((anvil_error_t)(ANVIL_ERR_IO + 1));
    check(unknown != NULL && strcmp(unknown, "unknown error") == 0, "a value outside anvil_error_t");
    for (size_t i = 0; i < count; i++) {
        const char *text = anvil_error_string(codes[i]);
        check(text != NULL && text[0] != '\0' && strcmp(text, unknown) != 0, "every code has its own description");
        for (size_t j = 0; j < i; j++)
            check(text && strcmp(text, anvil_error_string(codes[j])) != 0, "no two codes share a description");
    }
}

/* A registered backend chooses how decimal operations lower (here as calls). */
static anvil_decimal_lowering_t decimal_calls(anvil_backend_t *be, const anvil_decimal_request_t *request)
{
    (void)be;
    (void)request;
    return ANVIL_DECIMAL_LOWER_CALL;
}

int main(void)
{
    anvil_backend_ops_t failing = { 0 };
    failing.name = "failing";
    failing.arch = (anvil_arch_t)ARCH_FAILING;
    failing.init = failing_init;
    failing.codegen_module = no_codegen;
    failing.decimal_lowering = decimal_calls;
    check(anvil_register_backend(&failing) == ANVIL_OK, "a backend registered before the built-in ones");
    test_create_for_target();
    test_set_target_message();
    test_error_strings();
    if (failures)
        return 1;
    printf("context error regression tests passed\n");
    return 0;
}
