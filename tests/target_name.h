/* The target names of the runtime drivers' command lines. */
#ifndef ANVIL_TESTS_TARGET_NAME_H
#define ANVIL_TESTS_TARGET_NAME_H

#include <anvil/anvil.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* Whether `argument` names the target `name`, alone or followed by '-' and
 * a CPU model's name (*cpu: that name, or NULL when none follows). */
static inline bool target_name_matches(const char *argument, const char *name, const char **cpu)
{
    size_t length = strlen(name);
    if (strncmp(argument, name, length) != 0 || (argument[length] && argument[length] != '-'))
        return false;
    *cpu = argument[length] ? argument + length + 1 : NULL;
    return true;
}

/* The targets the runtime drivers build for (tests/host_arch.sh names the
 * host's among them). */
typedef struct
{
    const char *name;
    anvil_arch_t arch;
    anvil_abi_t abi;
} runtime_target_t;

static const runtime_target_t runtime_targets[] = {
    {"x86_64", ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT}, {"win64", ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64},
    {"i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT},      {"aarch64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT},
    {"ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT},   {"ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT},
    {"ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT}, {"s390x", ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV},
    {"m68k", ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT},
};

/* The runtime target `argument` names (a name, or one followed by '-' and a
 * CPU model's name: m68k-5206, *cpu as target_name_matches sets it), NULL
 * when it names none. */
static inline const runtime_target_t *runtime_target_find(const char *argument, const char **cpu)
{
    const runtime_target_t *found = NULL;
    for (size_t i = 0; i < sizeof(runtime_targets) / sizeof(runtime_targets[0]); i++)
    {
        const char *named;
        if (target_name_matches(argument, runtime_targets[i].name, &named))
        {
            found = &runtime_targets[i];
            *cpu = named;
        }
    }
    return found;
}

/* A context for `target`: its ABI where it is not the architecture's
 * default, and the CPU model `cpu` names (NULL: the default); NULL when
 * the target, the ABI or the model cannot be selected. */
static inline anvil_ctx_t *runtime_target_context(const runtime_target_t *target, const char *cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    anvil_cpu_model_t model;
    if (ctx && ((target->abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, target->abi) != ANVIL_OK) ||
                (cpu && (!anvil_cpu_model_lookup(target->arch, cpu, &model) || anvil_ctx_set_cpu(ctx, model) != ANVIL_OK))))
    {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    return ctx;
}

#endif
