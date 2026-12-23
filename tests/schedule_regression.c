/* Instruction scheduling (anvil_mir_schedule): every named CPU model has
 * a scheduling model and the architecture levels none; the context turns
 * it on for in-order models from -O2, for every model with
 * ANVIL_SCHEDULE_ALWAYS and never with ANVIL_SCHEDULE_OFF; a load's
 * independent neighbour issues in its shadow and the model's cycles fall;
 * a store keeps a later load behind it unless both locations are told
 * apart, and a volatile access stays behind whatever the locations; no
 * instruction changing the flags enters the span of a compare's readers;
 * glued instructions stay together, a glued run longer than a region
 * whole; nothing crosses an instruction with clobbers; a lowered load
 * stays behind a store through a pointer it may share; pressure rises past the source
 * order's peak only into registers the function need not save; the order
 * is deterministic; a failed allocation leaves the function as it was;
 * modules compile on every target with scheduling forced on and off, an
 * in-order ARM64 core reordering a load; and every in-order model, through
 * its backend, takes a new order after allocation. */
#include "anvil/anvil_arm64_mir.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_ppc_mir.h"
#include "anvil/anvil_x86_64_mir.h"
#include "anvil/anvil_x86_mir.h"
#include "anvil/anvil_opt.h"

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

static bool generic_level(const char *name)
{
    return strcmp(name, "generic") == 0 || strncmp(name, "x86-64", 6) == 0 || strncmp(name, "armv", 4) == 0;
}

static void models(void)
{
    size_t named = 0;
    for (int cpu = 0; cpu < ANVIL_CPU_COUNT; cpu++) {
        const char *name = anvil_cpu_model_name((anvil_cpu_model_t)cpu);
        if (!name || strcmp(name, "unknown") == 0)
            continue;
        const anvil_sched_model_t *model = anvil_cpu_sched_model((anvil_cpu_model_t)cpu);
        char message[128];
        snprintf(message, sizeof(message), "scheduling model of %s", name);
        if (generic_level(name)) {
            CHECK(model == NULL, message);
            continue;
        }
        named++;
        CHECK(model != NULL, message);
        if (!model)
            continue;
        bool sane = model->name && model->issue_width >= 1;
        for (int unit = 0; unit < ANVIL_SCHED_UNIT_COUNT; unit++)
            sane = sane && model->units[unit] >= 1;
        for (int c = 0; c < ANVIL_SCHED_CLASS_COUNT; c++)
            sane = sane && model->timing[c].latency >= 1 && model->timing[c].occupancy >= 1 && model->timing[c].occupancy <= model->timing[c].latency;
        snprintf(message, sizeof(message), "scheduling model of %s is complete", name);
        CHECK(sane, message);
    }
    CHECK(named > 100, "every named CPU model counted");
    CHECK(anvil_sched_class_unit(ANVIL_SCHED_LOAD) == ANVIL_SCHED_UNIT_MEMORY && anvil_sched_class_unit(ANVIL_SCHED_FP_DIV) == ANVIL_SCHED_UNIT_FP_VECTOR &&
              anvil_sched_class_unit(ANVIL_SCHED_MUL) == ANVIL_SCHED_UNIT_INTEGER && anvil_sched_class_unit(ANVIL_SCHED_BRANCH) == ANVIL_SCHED_UNIT_BRANCH,
          "classes run on their units");
}

static const anvil_sched_model_t *context_model(anvil_arch_t arch, anvil_cpu_model_t cpu, int level, anvil_schedule_mode_t mode)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx)
        return NULL;
    anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, (anvil_opt_level_t)level);
    anvil_ctx_set_scheduling(ctx, mode);
    const anvil_sched_model_t *model = anvil_ctx_schedule_model(ctx);
    anvil_ctx_destroy(ctx);
    return model;
}

static void gating(void)
{
    const anvil_sched_model_t *a53 = anvil_cpu_sched_model(ANVIL_CPU_ARM64_CORTEX_A53);
    const anvil_sched_model_t *a76 = anvil_cpu_sched_model(ANVIL_CPU_ARM64_CORTEX_A76);
    CHECK(a53 && a53->in_order && a76 && !a76->in_order, "A53 issues in order, A76 out of order");
    CHECK(context_model(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A53, ANVIL_OPT_STANDARD, ANVIL_SCHEDULE_DEFAULT) == a53, "in-order model at -O2");
    CHECK(context_model(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A53, ANVIL_OPT_BASIC, ANVIL_SCHEDULE_DEFAULT) == NULL, "nothing at -O1");
    CHECK(context_model(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A76, ANVIL_OPT_AGGRESSIVE, ANVIL_SCHEDULE_DEFAULT) == NULL, "out of order: off by default");
    CHECK(context_model(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A76, ANVIL_OPT_NONE, ANVIL_SCHEDULE_ALWAYS) == a76, "always: every model");
    CHECK(context_model(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A53, ANVIL_OPT_AGGRESSIVE, ANVIL_SCHEDULE_OFF) == NULL, "off: never");
    CHECK(context_model(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_GENERIC, ANVIL_OPT_AGGRESSIVE, ANVIL_SCHEDULE_ALWAYS) == NULL, "generic: no model");
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    CHECK(ctx && anvil_ctx_set_scheduling(ctx, (anvil_schedule_mode_t)7) == ANVIL_ERR_INVALID_ARG && anvil_ctx_get_scheduling(ctx) == ANVIL_SCHEDULE_DEFAULT,
          "an unknown mode is refused");
    anvil_ctx_destroy(ctx);
}

typedef enum {
    SHAPE_SHADOW,    /* a = *p; b = a + p; c = *q; d = c + q; e = b + d */
    SHAPE_STORE,     /* a = *p; b = a + a; *q = b; c = *r; d = c + c; e = b + d */
    SHAPE_FLAGS,     /* a = *p; c = x < y; s = c ? x : y; u = c ? y : x; k = a + a; m = *q; n = m + s */
} shape_t;

typedef struct {
    anvil_mir_func_t *func;
    anvil_mir_vreg_t p, q, r;
    anvil_mir_vreg_t a, c;  /* the first two loads' results */
    size_t num_instrs;
} built_t;

static int location_p, location_q, location_r;

/* The arguments, copied out by the first ARGUMENTS instructions. */
enum { ARGUMENTS = 5 };

static bool test_disjoint(const void *location, size_t bytes, const void *other, size_t other_bytes)
{
    (void)bytes;
    (void)other_bytes;
    return location != other;
}

static anvil_mir_vreg_t gpr(anvil_mir_func_t *func)
{
    return anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
}

static bool add2(anvil_mir_func_t *func, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t left, anvil_mir_vreg_t right)
{
    anvil_mir_vreg_t uses[2] = {left, right};
    return anvil_mir_add_instr(func, op, def, uses, 2);
}

/* The shape in one block ending in a return; NULL on a failure. */
static built_t build(shape_t shape, bool locations, bool volatile_load)
{
    built_t out = {0};
    anvil_mir_func_t *func = anvil_mir_func_create("sched");
    if (!func)
        return out;
    /* The arguments arrive in fixed registers, copied out first (the
     * copies read fixed registers: barriers). */
    anvil_mir_vreg_t p = gpr(func), q = gpr(func), r = gpr(func), x = gpr(func), y = gpr(func);
    anvil_mir_vreg_t copies[ARGUMENTS] = {p, q, r, x, y};
    bool ok = true;
    for (int k = 0; k < ARGUMENTS && ok; k++) {
        anvil_mir_vreg_t argument = gpr(func);
        ok = anvil_mir_set_live_in(func, argument, true) && anvil_mir_set_fixed_reg(func, argument, k) &&
             anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, copies[k], &argument, 1);
    }
    anvil_mir_vreg_t a = gpr(func), b = gpr(func), c = gpr(func), d = gpr(func), e = gpr(func);
    size_t load_r = SIZE_MAX, store_q = SIZE_MAX;
    switch (shape) {
    case SHAPE_SHADOW:
        ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, a, &p, 1) && add2(func, ANVIL_MIR_OP_ADD, b, a, p) &&
             anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, c, &q, 1) && add2(func, ANVIL_MIR_OP_ADD, d, c, q) && add2(func, ANVIL_MIR_OP_ADD, e, b, d);
        break;
    case SHAPE_STORE:
        ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, a, &p, 1) && add2(func, ANVIL_MIR_OP_ADD, b, a, a);
        store_q = anvil_mir_num_instrs(func);
        ok = ok && add2(func, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, b, q);
        load_r = anvil_mir_num_instrs(func);
        ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, c, &r, 1) && add2(func, ANVIL_MIR_OP_ADD, d, c, c) && add2(func, ANVIL_MIR_OP_ADD, e, b, d);
        break;
    case SHAPE_FLAGS: {
        anvil_mir_vreg_t flag = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 8), s = gpr(func), u = gpr(func), k = gpr(func);
        anvil_mir_vreg_t first[3] = {flag, x, y}, second[3] = {flag, y, x};
        ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, a, &p, 1) && add2(func, ANVIL_MIR_OP_CMP_LT, flag, x, y) &&
             anvil_mir_add_instr(func, ANVIL_MIR_OP_SELECT, s, first, 3) && anvil_mir_add_instr(func, ANVIL_MIR_OP_SELECT, u, second, 3) &&
             add2(func, ANVIL_MIR_OP_ADD, k, a, a) && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, c, &q, 1) && add2(func, ANVIL_MIR_OP_ADD, d, c, s) &&
             add2(func, ANVIL_MIR_OP_ADD, b, k, u) && add2(func, ANVIL_MIR_OP_ADD, e, b, d);
        break;
    }
    }
    ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &e, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    if (ok && locations) {
        anvil_mir_func_set_memory_disjoint(func, test_disjoint);
        ok = anvil_mir_set_instr_memory_location(func, ARGUMENTS, &location_p, 8) && anvil_mir_set_instr_memory_location(func, store_q, &location_q, 8) &&
             anvil_mir_set_instr_memory_location(func, load_r, &location_r, 8);
    }
    if (ok && volatile_load) {
        anvil_memory_access_t access = {.alignment = 8, .is_volatile = true};
        ok = anvil_mir_annotate_memory(func, load_r, &access);
    }
    if (!ok) {
        anvil_mir_func_destroy(func);
        return out;
    }
    anvil_mir_func_set_sched_model(func, anvil_cpu_sched_model(ANVIL_CPU_ARM64_CORTEX_A53));
    out.func = func;
    out.p = p;
    out.q = q;
    out.r = r;
    out.a = a;
    out.c = c;
    out.num_instrs = anvil_mir_num_instrs(func);
    return out;
}

/* The index of the load through `address`. */
static size_t load_through(const anvil_mir_func_t *func, anvil_mir_vreg_t address)
{
    anvil_mir_instr_info_t info;
    for (size_t index = 0; index < anvil_mir_num_instrs(func); index++) {
        if (anvil_mir_get_instr_info(func, index, &info) && info.op == ANVIL_MIR_OP_LOAD && anvil_mir_get_instr_use(func, index, 0) == address)
            return index;
    }
    return SIZE_MAX;
}

static size_t find_op(const anvil_mir_func_t *func, anvil_mir_opcode_t op)
{
    anvil_mir_instr_info_t info;
    for (size_t index = 0; index < anvil_mir_num_instrs(func); index++) {
        if (anvil_mir_get_instr_info(func, index, &info) && info.op == op)
            return index;
    }
    return SIZE_MAX;
}

static bool verified(const anvil_mir_func_t *func)
{
    char error[256] = {0};
    bool ok = anvil_mir_verify(func, error, sizeof(error));
    if (!ok)
        fprintf(stderr, "MIR: %s\n", error);
    return ok;
}

static anvil_mir_schedule_target_t roomy(void)
{
    anvil_mir_schedule_target_t target = {.registers = {[ANVIL_MIR_REG_GPR] = 16}};
    return target;
}

static void shadow(void)
{
    built_t built = build(SHAPE_SHADOW, false, false);
    CHECK(built.func != NULL, "shadow function");
    if (!built.func)
        return;
    size_t before = anvil_mir_block_cycles(built.func, 0);
    anvil_mir_schedule_target_t target = roomy();
    CHECK(anvil_mir_schedule(built.func, &target) && verified(built.func), "shadow scheduled");
    size_t after = anvil_mir_block_cycles(built.func, 0);
    CHECK(load_through(built.func, built.q) == ARGUMENTS + 1, "the second load issues in the first one's shadow");
    CHECK(after < before && before > 0, "the model's cycles fall");
    anvil_mir_func_destroy(built.func);

    /* Glued: the first load stays right before its reader. */
    built = build(SHAPE_SHADOW, false, false);
    if (built.func) {
        bool glued[ARGUMENTS + 8] = {[ARGUMENTS] = true};
        target.glued = glued;
        target.num_instrs = built.num_instrs;
        CHECK(anvil_mir_schedule(built.func, &target) && verified(built.func) && load_through(built.func, built.q) == ARGUMENTS + 2, "glued instructions stay together");
        anvil_mir_func_destroy(built.func);
    }

    /* No register the function may write unsaved: the pressure stays at
     * the source order's peak, so the load does not rise. */
    built = build(SHAPE_SHADOW, false, false);
    if (built.func) {
        anvil_mir_schedule_target_t tight = {.registers = {[ANVIL_MIR_REG_GPR] = 0}};
        CHECK(anvil_mir_schedule(built.func, &tight) && load_through(built.func, built.q) == ARGUMENTS + 2, "no hoisting past the class's registers");
        anvil_mir_func_destroy(built.func);
    }

    /* Without a model, nothing moves. */
    built = build(SHAPE_SHADOW, false, false);
    if (built.func) {
        anvil_mir_func_set_sched_model(built.func, NULL);
        CHECK(anvil_mir_schedule(built.func, &target) && load_through(built.func, built.q) == ARGUMENTS + 2 && anvil_mir_block_cycles(built.func, 0) == 0,
              "no model: source order");
        anvil_mir_func_destroy(built.func);
    }
}

/* A clobbering instruction is a barrier: nothing crosses it. */
static void barriers(void)
{
    built_t built = build(SHAPE_SHADOW, false, false);
    if (!built.func)
        return;
    anvil_mir_schedule_target_t target = roomy();
    CHECK(anvil_mir_set_instr_clobbers(built.func, ARGUMENTS + 1, ANVIL_MIR_REG_GPR, 1) && anvil_mir_schedule(built.func, &target) && verified(built.func) &&
              load_through(built.func, built.q) == ARGUMENTS + 2,
          "no load crosses an instruction with clobbers");
    anvil_mir_func_destroy(built.func);
}

/* The stack pointer's save and restore are barriers: a load through a
 * dynamic allocation's address (a variable-length array) stays before the
 * restore that releases the block, though the multiplies after it could
 * hide its latency (no ABI ANVIL serves keeps a red zone below the stack
 * pointer for a signal handler to leave alone). */
static void stack_extent(void)
{
    static const anvil_cpu_model_t cpus[] = {ANVIL_CPU_ARM64_CORTEX_A53, ANVIL_CPU_ZARCH_Z10, ANVIL_CPU_M68K_68060, ANVIL_CPU_PPC_G4};
    for (size_t c = 0; c < sizeof(cpus) / sizeof(cpus[0]); c++) {
        /* block = alloca(n); v = block[k * k * k * k]; restore; return v + n * n. */
        anvil_mir_func_t *func = anvil_mir_func_create("extent");
        if (!func)
            return;
        anvil_mir_vreg_t argument = gpr(func), second = gpr(func), n = gpr(func), k = gpr(func), saved = gpr(func), block = gpr(func);
        anvil_mir_vreg_t k2 = gpr(func), k3 = gpr(func), index = gpr(func), address = gpr(func), value = gpr(func), m = gpr(func), sum = gpr(func);
        bool ok = anvil_mir_set_live_in(func, argument, true) && anvil_mir_set_fixed_reg(func, argument, 0) && anvil_mir_set_live_in(func, second, true) &&
                  anvil_mir_set_fixed_reg(func, second, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, n, &argument, 1) &&
                  anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, k, &second, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_STACK_SAVE, saved, NULL, 0) &&
                  anvil_mir_add_instr_imm_uses(func, ANVIL_MIR_OP_DYN_ALLOCA, block, &n, 1, 4) && add2(func, ANVIL_MIR_OP_MUL, k2, k, k) &&
                  add2(func, ANVIL_MIR_OP_MUL, k3, k2, k) && add2(func, ANVIL_MIR_OP_MUL, index, k3, k) &&
                  add2(func, ANVIL_MIR_OP_ADD, address, block, index) && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, value, &address, 1) &&
                  anvil_mir_add_instr(func, ANVIL_MIR_OP_STACK_RESTORE, ANVIL_MIR_NO_VREG, &saved, 1) && add2(func, ANVIL_MIR_OP_MUL, m, n, n) &&
                  add2(func, ANVIL_MIR_OP_ADD, sum, m, value) && anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &sum, 1) &&
                  anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        anvil_mir_func_set_sched_model(func, anvil_cpu_sched_model(cpus[c]));
        anvil_mir_schedule_target_t target = roomy();
        bool scheduled = ok && anvil_mir_schedule(func, &target) && verified(func);
        size_t load = load_through(func, address), restore = find_op(func, ANVIL_MIR_OP_STACK_RESTORE), save = find_op(func, ANVIL_MIR_OP_STACK_SAVE);
        CHECK(scheduled && save != SIZE_MAX && load != SIZE_MAX && restore != SIZE_MAX && save < load && load < restore,
              "a load from a dynamic allocation stays between the stack's save and its restore");
        anvil_mir_func_destroy(func);
    }
}

/* A call's stack arguments stay where lowering put them (SystemZ's
 * parameter list needs nothing else among them): the first two stay
 * together though a multiply could run between them. */
static void stack_arguments(void)
{
    /* a = *p; b = a * a; stack argument 0 = q, 1 = b; c = q * q;
     * stack argument 2 = c; call. */
    anvil_mir_func_t *func = anvil_mir_func_create("stack");
    if (!func)
        return;
    anvil_mir_vreg_t p = gpr(func), q = gpr(func), a = gpr(func), b = gpr(func), c = gpr(func), argument = gpr(func), other = gpr(func);
    bool ok = anvil_mir_set_live_in(func, argument, true) && anvil_mir_set_fixed_reg(func, argument, 0) && anvil_mir_set_live_in(func, other, true) &&
              anvil_mir_set_fixed_reg(func, other, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, p, &argument, 1) &&
              anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, q, &other, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, a, &p, 1) &&
              add2(func, ANVIL_MIR_OP_MUL, b, a, a) && anvil_mir_add_instr_imm_uses(func, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &q, 1, 0) &&
              anvil_mir_add_instr_imm_uses(func, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &b, 1, 1) && add2(func, ANVIL_MIR_OP_MUL, c, q, q) &&
              anvil_mir_add_instr_imm_uses(func, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &c, 1, 2) &&
              anvil_mir_add_call(func, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_MVS, false, 0) &&
              anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_func_set_sched_model(func, anvil_cpu_sched_model(ANVIL_CPU_ARM64_CORTEX_A53));
    anvil_mir_schedule_target_t target = roomy();
    ok = ok && anvil_mir_schedule(func, &target) && verified(func);
    size_t first = ok ? find_op(func, ANVIL_MIR_OP_CALL_STACK_ARG) : SIZE_MAX;
    anvil_mir_instr_info_t info;
    bool kept = first != SIZE_MAX && anvil_mir_get_instr_info(func, first + 1, &info) && info.op == ANVIL_MIR_OP_CALL_STACK_ARG;
    CHECK(kept, "a call's stack arguments stay where lowering put them");
    anvil_mir_func_destroy(func);
}

/* A glued run longer than a region keeps its order whole. */
static void long_glue(void)
{
    enum { PAIRS = 150 };
    anvil_mir_func_t *func = anvil_mir_func_create("glued");
    if (!func)
        return;
    anvil_mir_vreg_t address = gpr(func), argument = gpr(func), sum = gpr(func);
    bool ok = anvil_mir_set_live_in(func, argument, true) && anvil_mir_set_fixed_reg(func, argument, 0) &&
              anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, address, &argument, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, sum, &address, 1);
    for (int k = 0; k < PAIRS && ok; k++) {
        anvil_mir_vreg_t loaded = gpr(func), total = gpr(func);
        ok = anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, loaded, &address, 1) && add2(func, ANVIL_MIR_OP_ADD, total, sum, loaded);
        sum = total;
    }
    ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &sum, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    size_t count = anvil_mir_num_instrs(func);
    bool *glued = calloc(count, sizeof(*glued));
    anvil_mir_vreg_t *defs = calloc(count, sizeof(*defs));
    anvil_mir_instr_info_t info;
    for (size_t index = 0; ok && glued && defs && index < count; index++) {
        glued[index] = index > 0 && index + 2 < count;
        ok = anvil_mir_get_instr_info(func, index, &info);
        defs[index] = info.def;
    }
    anvil_mir_func_set_sched_model(func, anvil_cpu_sched_model(ANVIL_CPU_ARM64_CORTEX_A53));
    anvil_mir_schedule_target_t target = roomy();
    target.glued = glued;
    target.num_instrs = count;
    ok = ok && glued && defs && anvil_mir_schedule(func, &target) && verified(func);
    for (size_t index = 0; ok && index < count; index++)
        ok = anvil_mir_get_instr_info(func, index, &info) && info.def == defs[index];
    CHECK(ok, "a glued run past the region limit keeps its order");
    free(glued);
    free(defs);
    anvil_mir_func_destroy(func);
}

static void memory(void)
{
    anvil_mir_schedule_target_t target = roomy();
    built_t built = build(SHAPE_STORE, false, false);
    if (built.func) {
        CHECK(anvil_mir_schedule(built.func, &target) && verified(built.func), "store scheduled");
        CHECK(load_through(built.func, built.r) > find_op(built.func, ANVIL_MIR_OP_STORE), "a load stays behind a store it may read");
        anvil_mir_func_destroy(built.func);
    }
    built = build(SHAPE_STORE, true, false);
    if (built.func) {
        CHECK(anvil_mir_schedule(built.func, &target) && verified(built.func), "disjoint store scheduled");
        CHECK(load_through(built.func, built.r) < find_op(built.func, ANVIL_MIR_OP_STORE), "a load passes a store to another location");
        anvil_mir_func_destroy(built.func);
    }
    built = build(SHAPE_STORE, true, true);
    if (built.func) {
        CHECK(anvil_mir_schedule(built.func, &target) && verified(built.func), "volatile load scheduled");
        CHECK(load_through(built.func, built.r) > find_op(built.func, ANVIL_MIR_OP_STORE), "a volatile load stays behind a store");
        anvil_mir_func_destroy(built.func);
    }
    built = build(SHAPE_STORE, false, false);
    if (built.func) {
        CHECK(!anvil_mir_set_instr_memory_location(built.func, ARGUMENTS + 1, &location_p, 8), "only accesses take a location");
        CHECK(!anvil_mir_set_instr_memory_location(built.func, ARGUMENTS, &location_p, 0), "a location has a size");
        anvil_mir_func_destroy(built.func);
    }
}

static void flags(void)
{
    anvil_mir_schedule_target_t target = roomy();
    built_t built = build(SHAPE_FLAGS, false, false);
    if (!built.func)
        return;
    CHECK(anvil_mir_schedule(built.func, &target) && verified(built.func), "flags scheduled");
    size_t compare = find_op(built.func, ANVIL_MIR_OP_CMP_LT);
    anvil_mir_instr_info_t info;
    bool clean = compare != SIZE_MAX;
    for (size_t at = compare + 1; clean && at < anvil_mir_num_instrs(built.func); at++) {
        if (!anvil_mir_get_instr_info(built.func, at, &info) || info.op == ANVIL_MIR_OP_KEEPALIVE)
            break;
        bool reader = info.op == ANVIL_MIR_OP_SELECT;
        if (!reader) {
            /* Past the last select: the span is over. */
            bool later = false;
            for (size_t next = at + 1; next < anvil_mir_num_instrs(built.func); next++)
                later = later || (anvil_mir_get_instr_info(built.func, next, &info) && info.op == ANVIL_MIR_OP_SELECT);
            clean = !later;
            break;
        }
    }
    CHECK(clean, "nothing changing the flags enters a compare's span");
    CHECK(load_through(built.func, built.q) < compare || load_through(built.func, built.q) > compare + 2, "the load moves around the span");
    anvil_mir_func_destroy(built.func);
}

static void determinism(void)
{
    anvil_mir_schedule_target_t target = roomy();
    built_t first = build(SHAPE_FLAGS, false, false), second = build(SHAPE_FLAGS, false, false);
    bool same = first.func && second.func && anvil_mir_schedule(first.func, &target) && anvil_mir_schedule(second.func, &target) &&
                anvil_mir_num_instrs(first.func) == anvil_mir_num_instrs(second.func);
    anvil_mir_instr_info_t a, b;
    for (size_t index = 0; same && index < anvil_mir_num_instrs(first.func); index++)
        same = anvil_mir_get_instr_info(first.func, index, &a) && anvil_mir_get_instr_info(second.func, index, &b) && a.op == b.op && a.def == b.def;
    CHECK(same, "one order for one input");
    anvil_mir_func_destroy(first.func);
    anvil_mir_func_destroy(second.func);
}

/* sum(i) a[i] * 3 + b[i] over n, after two independent loads and adds,
 * then a call of ten arguments, loaded and scaled or constants: code for
 * `arch` (`cpu`, GENERIC: the default) in `mode`, the context's
 * allocations failing after `successes` from code generation on (SIZE_MAX:
 * none fails); NULL when code generation fails. */
static char *compile_failing(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_schedule_mode_t mode, size_t successes)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx)
        return NULL;
    if (cpu != ANVIL_CPU_GENERIC)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_ctx_set_scheduling(ctx, mode);
    anvil_type_t *i32 = anvil_type_i32(ctx), *ptr = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[3] = {ptr, ptr, i32};
    anvil_module_t *module = anvil_module_create(ctx, "sched");
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *n = anvil_func_get_param(func, 2);
    anvil_block_t *entry = func->entry, *loop = anvil_block_create(func, "loop"), *done = anvil_block_create(func, "done");
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *first = anvil_build_load(ctx, i32, a, "first");
    anvil_value_t *scaled = anvil_build_add(ctx, first, n, "scaled");
    anvil_value_t *other = anvil_build_load(ctx, i32, b, "other");
    anvil_value_t *start = anvil_build_add(ctx, scaled, anvil_build_add(ctx, other, n, "shifted"), "start");
    anvil_build_br(ctx, loop);
    anvil_set_insert_point(ctx, loop);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *sum = anvil_build_phi(ctx, i32, "sum");
    anvil_value_t *x = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, a, &i, 1, "pa"), "x");
    anvil_value_t *term = anvil_build_add(ctx, anvil_build_mul(ctx, x, anvil_const_i32(ctx, 3), "x3"), sum, "term");
    anvil_value_t *y = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, b, &i, 1, "pb"), "y");
    anvil_value_t *next_sum = anvil_build_add(ctx, term, y, "next_sum");
    anvil_value_t *next_i = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next_i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, next_i, n, "more"), loop, done);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(i, next_i, loop);
    anvil_phi_add_incoming(sum, start, entry);
    anvil_phi_add_incoming(sum, next_sum, loop);
    anvil_set_insert_point(ctx, done);
    /* Ten arguments, some on the stack, loaded and scaled or constants. */
    enum { CALL_ARGUMENTS = 10 };
    anvil_type_t *callee_params[CALL_ARGUMENTS];
    anvil_value_t *call_args[CALL_ARGUMENTS], *result = NULL;
    for (int k = 0; k < CALL_ARGUMENTS; k++) {
        anvil_value_t *index = anvil_const_i32(ctx, k);
        anvil_value_t *loaded = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, b, &index, 1, "pk"), "k");
        callee_params[k] = i32;
        call_args[k] = k % 3 == 2 ? anvil_const_i32(ctx, 1000 * k) : anvil_build_mul(ctx, loaded, anvil_const_i32(ctx, k + 2), "scaled_k");
    }
    anvil_func_t *callee = anvil_func_declare(module, "g", anvil_type_func(ctx, i32, callee_params, CALL_ARGUMENTS, false));
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), call_args, CALL_ARGUMENTS, "called", &result);
    anvil_build_ret(ctx, result ? anvil_build_add(ctx, result, next_sum, "total") : next_sum);
    char *assembly = NULL;
    size_t length = 0;
    if (successes != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, successes);
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_test_disable_alloc_fail(ctx);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

static char *compile(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_schedule_mode_t mode)
{
    return compile_failing(arch, cpu, mode, SIZE_MAX);
}

static anvil_mir_func_t *lower_for(anvil_arch_t arch, anvil_func_t *func)
{
    switch (arch) {
    case ANVIL_ARCH_X86_64:
        return anvil_x86_64_lower_func_to_mir(func);
    case ANVIL_ARCH_X86:
        return anvil_x86_lower_func_to_mir(func);
    case ANVIL_ARCH_ARM64:
        return anvil_arm64_lower_func_to_mir(func);
    case ANVIL_ARCH_PPC32:
        return anvil_ppc_lower_func_to_mir(func, ANVIL_PPC_VARIANT_PPC32);
    case ANVIL_ARCH_PPC64:
        return anvil_ppc_lower_func_to_mir(func, ANVIL_PPC_VARIANT_PPC64);
    case ANVIL_ARCH_PPC64LE:
        return anvil_ppc_lower_func_to_mir(func, ANVIL_PPC_VARIANT_PPC64LE);
    case ANVIL_ARCH_S370:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_S370);
    case ANVIL_ARCH_ZARCH:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_ZARCH);
    default:
        return NULL;
    }
}

/* A function lowered from IR shares its context's countdown: with the
 * context failing every allocation, a MachineIR pass allocating through
 * anvil_mir_calloc fails (the compare sinking), and succeeds once the
 * countdown is off; on every target family. */
static void shared_countdown(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32,
                                          ANVIL_ARCH_PPC64,  ANVIL_ARCH_PPC64LE, ANVIL_ARCH_S370, ANVIL_ARCH_ZARCH};
    for (size_t k = 0; k < sizeof(arches) / sizeof(arches[0]); k++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[k], NULL);
        bool ok = ctx != NULL;
        anvil_mir_func_t *mir = NULL;
        if (ctx) {
            anvil_type_t *i32 = anvil_type_i32(ctx);
            anvil_type_t *params[2] = {i32, i32};
            anvil_module_t *module = anvil_module_create(ctx, "shared");
            anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *less = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "less");
            anvil_build_ret(ctx, anvil_build_select(ctx, less, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "picked"));
            mir = lower_for(arches[k], func);
            anvil_test_fail_alloc_after(ctx, 0);
            ok = mir && !anvil_mir_sink_compares(mir);
            anvil_test_disable_alloc_fail(ctx);
            ok = ok && anvil_mir_sink_compares(mir);
            anvil_mir_func_destroy(mir);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
        char message[96];
        snprintf(message, sizeof(message), "a lowered function fails on its context's countdown (arch %d)", (int)arches[k]);
        CHECK(ok, message);
    }
}

/* Forty loads, more than any target's registers, and quotients,
 * remainders, products and conversions through doubles of them, summed,
 * compiled for `cpu` by default scheduling with the MachineIR dump in
 * `dump`: whether code generation succeeded. */
static bool compile_divisions(anvil_arch_t arch, anvil_cpu_model_t cpu, char **assembly, char **dump)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    *assembly = NULL;
    *dump = NULL;
    if (!ctx)
        return false;
    anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    size_t dump_size = 0;
    FILE *out = open_memstream(dump, &dump_size);
    if (!out) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_ctx_set_mir_dump(ctx, out);
    anvil_type_t *i32 = anvil_type_i32(ctx), *ptr = anvil_type_ptr(ctx, i32), *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[2] = {ptr, i32};
    anvil_module_t *module = anvil_module_create(ctx, "divisions");
    anvil_func_t *func = anvil_func_create(module, "mix", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *p = anvil_func_get_param(func, 0), *divisor = anvil_func_get_param(func, 1);
    anvil_set_insert_point(ctx, func->entry);
    enum { VALUES = 40 };
    anvil_value_t *values[VALUES], *sum = anvil_const_i32(ctx, 0);
    for (int k = 0; k < VALUES; k++) {
        anvil_value_t *index = anvil_const_i32(ctx, k);
        values[k] = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, p, &index, 1, "pk"), "v");
    }
    for (int k = 0; k < VALUES; k++) {
        anvil_value_t *next = values[(k + 1) % VALUES];
        anvil_value_t *half = anvil_build_fmul(ctx, anvil_build_sitofp(ctx, values[k], f64, "d"), anvil_const_f64(ctx, 0.5), "h");
        anvil_value_t *term = k % 4 == 0   ? anvil_build_sdiv(ctx, values[k], divisor, "q")
                              : k % 4 == 1 ? anvil_build_smod(ctx, values[k], anvil_build_or(ctx, next, anvil_const_i32(ctx, 1), "odd"), "r")
                              : k % 4 == 2 ? anvil_build_mul(ctx, values[k], next, "m")
                                           : anvil_build_fptosi(ctx, half, i32, "c");
        sum = anvil_build_add(ctx, anvil_build_xor(ctx, sum, term, "x"), values[(k + 5) % VALUES], "s");
    }
    anvil_build_ret(ctx, sum);
    size_t length = 0;
    bool generated = anvil_module_codegen(module, assembly, &length) == ANVIL_OK;
    fclose(out);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return generated;
}

/* Whether `dump` marks every function scheduled after allocation and
 * moves spill code. */
static bool rescheduled_spills(const char *dump)
{
    return dump && strstr(dump, "; scheduled after allocation\n") && strstr(dump, "SPILL_");
}

/* Every in-order model, by default scheduling through its backend (x86's
 * division registers, SystemZ's even-odd pairs, PowerPC's conversion
 * temporaries, the spill code), takes a new order after allocation,
 * verified again, and gives one output for one input. */
static void allocated_targets(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86,   ANVIL_ARCH_X86_64, ANVIL_ARCH_S370,  ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390,
                                          ANVIL_ARCH_ZARCH, ANVIL_ARCH_PPC32,  ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE, ANVIL_ARCH_ARM64};
    size_t tested = 0;
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        for (int index = 0; index < ANVIL_CPU_COUNT; index++) {
            anvil_cpu_model_t cpu = (anvil_cpu_model_t)index, found;
            const anvil_sched_model_t *model = anvil_cpu_sched_model(cpu);
            const char *name = anvil_cpu_model_name(cpu);
            if (!model || !model->in_order || !name || !anvil_cpu_model_lookup(arches[a], name, &found) || found != cpu)
                continue;
            tested++;
            char *assembly = NULL, *dump = NULL, *again = NULL, *again_dump = NULL;
            bool ok = compile_divisions(arches[a], cpu, &assembly, &dump) && compile_divisions(arches[a], cpu, &again, &again_dump);
            char message[112];
            snprintf(message, sizeof(message), "a new order after allocation, spill code included (%s, arch %d)", name, (int)arches[a]);
            CHECK(ok && rescheduled_spills(dump) && rescheduled_spills(again_dump) && strcmp(assembly, again) == 0, message);
            free(assembly);
            free(dump);
            free(again);
            free(again_dump);
        }
    }
    CHECK(tested > 0, "in-order models compiled through their backends");
}

/* The context's allocation countdown reaches the MachineIR passes (the
 * scheduler, its driver's glue, the flag-reader gathering): code
 * generation for an in-order default, failed at each allocation in turn,
 * reports the failure or gives the code it gives without one. */
static void context_failure(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
    } cases[] = {
        {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A53}, {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3}, {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900},
    };
    enum { MAX_SUCCESSES = 20000 };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        char *reference = compile(cases[k].arch, cases[k].cpu, ANVIL_SCHEDULE_DEFAULT);
        bool ok = reference != NULL, finished = false;
        size_t failed = 0;
        for (size_t successes = 0; ok && !finished && successes < MAX_SUCCESSES; successes++) {
            char *assembly = compile_failing(cases[k].arch, cases[k].cpu, ANVIL_SCHEDULE_DEFAULT, successes);
            finished = assembly != NULL;
            ok = !assembly || strcmp(assembly, reference) == 0;
            failed += !assembly;
            free(assembly);
        }
        char message[112];
        snprintf(message, sizeof(message), "code generation failed at each allocation reports it or gives the same code (%s)", anvil_cpu_model_name(cases[k].cpu));
        CHECK(ok && finished && failed > 0, message);
        free(reference);
    }
}

/* *p = v * 3; x = *q; return x + v, on an in-order ARM64 core: the
 * pointers may be one, so the load stays behind the store. */
static void lowered_memory(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    if (!ctx)
        return;
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_ARM64_CORTEX_A53);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *i32 = anvil_type_i32(ctx), *ptr = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[3] = {ptr, ptr, i32};
    anvil_module_t *module = anvil_module_create(ctx, "alias");
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *p = anvil_func_get_param(func, 0), *q = anvil_func_get_param(func, 1), *v = anvil_func_get_param(func, 2);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_store(ctx, anvil_build_mul(ctx, v, anvil_const_i32(ctx, 3), "v3"), p);
    anvil_value_t *x = anvil_build_load(ctx, i32, q, "x");
    anvil_build_ret(ctx, anvil_build_add(ctx, x, v, "sum"));
    char *assembly = NULL;
    size_t length = 0;
    bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    const char *store = ok ? strstr(assembly, "\tstr ") : NULL, *load = ok ? strstr(assembly, "\tldr") : NULL;
    CHECK(store && load && store < load, "a load stays behind a store through a pointer it may share");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* f(a0, a1, d0 to d5, a2 to a5): (double)(a0 * a1) + d0 + ... + a5, the
 * later arguments on the stack or in a parameter list. */
static char *compile_arguments(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_schedule_mode_t mode)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx)
        return NULL;
    anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_ctx_set_scheduling(ctx, mode);
    enum { INTEGERS = 6, DOUBLES = 6 };
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx), *params[INTEGERS + DOUBLES];
    for (int k = 0; k < INTEGERS + DOUBLES; k++)
        params[k] = k >= 2 && k < 2 + DOUBLES ? f64 : i32;
    anvil_module_t *module = anvil_module_create(ctx, "arguments");
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, f64, params, INTEGERS + DOUBLES, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *product = anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "m");
    anvil_value_t *sum = anvil_build_sitofp(ctx, product, f64, "md");
    for (int k = 2; k < INTEGERS + DOUBLES; k++) {
        anvil_value_t *param = anvil_func_get_param(func, (size_t)k);
        sum = anvil_build_fadd(ctx, sum, k < 2 + DOUBLES ? param : anvil_build_sitofp(ctx, param, f64, "ad"), "s");
    }
    anvil_build_ret(ctx, sum);
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* SystemZ reads incoming arguments through R1, the parameter list's
 * address on entry, which the printer's multiply then takes: every
 * argument load stays before the first instruction writing R1, scheduled
 * or not. */
static bool arguments_read_first(const char *assembly)
{
    const char *last_read = NULL, *first_write = NULL;
    for (const char *line = assembly; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        char text[160] = {0};
        memcpy(text, line, length < sizeof(text) - 1 ? length : sizeof(text) - 1);
        char op[16] = {0}, operands[128] = {0};
        if (text[0] == ' ' && sscanf(text, "%15s %127s", op, operands) == 2) {
            if (strstr(operands, "(,R1)"))
                last_read = line;
            else if (!first_write && (strncmp(operands, "R1,", 3) == 0 || strncmp(operands, "R0,", 3) == 0))
                first_write = line;
        }
        line = end ? end + 1 : NULL;
    }
    return last_read && (!first_write || last_read < first_write);
}

static void incoming_arguments(void)
{
    static const anvil_cpu_model_t cpus[] = {ANVIL_CPU_ZARCH_Z13, ANVIL_CPU_ZARCH_Z196, ANVIL_CPU_ZARCH_Z10};
    for (size_t k = 0; k < sizeof(cpus) / sizeof(cpus[0]); k++) {
        char *on = compile_arguments(ANVIL_ARCH_ZARCH, cpus[k], ANVIL_SCHEDULE_ALWAYS);
        char *off = compile_arguments(ANVIL_ARCH_ZARCH, cpus[k], ANVIL_SCHEDULE_OFF);
        char message[120];
        snprintf(message, sizeof(message), "incoming arguments read before R1 is overwritten, scheduled and not (%s)", anvil_cpu_model_name(cpus[k]));
        CHECK(on && off && arguments_read_first(on) && arguments_read_first(off), message);
        free(on);
        free(off);
    }
}

static void targets(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
    } cases[] = {
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM},        {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486},           {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE},
        {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A53}, {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A76}, {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_440FP},        {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER6},     {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9},
        {ANVIL_ARCH_S370, ANVIL_CPU_S370_BASE},         {ANVIL_ARCH_S370_XA, ANVIL_CPU_S370_XA},        {ANVIL_ARCH_S390, ANVIL_CPU_S390_G5},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10},        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196},
    };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        char *on = compile(cases[k].arch, cases[k].cpu, ANVIL_SCHEDULE_ALWAYS);
        char *off = compile(cases[k].arch, cases[k].cpu, ANVIL_SCHEDULE_OFF);
        char message[96];
        snprintf(message, sizeof(message), "code with and without scheduling (%s)", anvil_cpu_model_name(cases[k].cpu));
        CHECK(on && off, message);
        if (on && off && cases[k].cpu == ANVIL_CPU_ARM64_CORTEX_A53)
            CHECK(strcmp(on, off) != 0, "an in-order ARM64 core reorders a load");
        free(on);
        free(off);
    }
}

/* Allocation over registers 0 to `pool` - 1, reloads in 30 and 31; the
 * scheduler's target declares both. */
enum { RELOAD_FIRST = 30, RELOAD_COUNT = 2 };

static bool allocate(anvil_mir_func_t *func, int pool)
{
    int pool_regs[16], scratch_regs[RELOAD_COUNT] = {RELOAD_FIRST, RELOAD_FIRST + 1};
    for (int r = 0; r < pool && r < 16; r++)
        pool_regs[r] = r;
    anvil_regalloc_class_config_t configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = pool, .phys_regs = pool_regs}};
    anvil_regalloc_class_config_t scratch[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = RELOAD_COUNT, .phys_regs = scratch_regs, .printer_declares_writes = true}};
    return anvil_regalloc_allocate(func, configs, 1, scratch, 1);
}

static anvil_mir_schedule_target_t declared(int pool)
{
    anvil_mir_schedule_target_t target = {.num_instrs = 0};
    target.declared[ANVIL_MIR_REG_GPR] = ((UINT64_C(1) << pool) - 1) | (((UINT64_C(1) << RELOAD_COUNT) - 1) << RELOAD_FIRST);
    return target;
}

/* The shadow shape allocated with the loads' results in registers `a_reg`
 * and `c_reg` (-1: the allocator's choice) and the second load's printer
 * scratch in `scratch_reg` (-1: none): whether that load rose past the
 * first one's reader once scheduled after allocation (and the pass said
 * so). */
static bool allocated_rises(int a_reg, int c_reg, int scratch_reg, anvil_cpu_model_t cpu, bool *ok)
{
    built_t built = build(SHAPE_SHADOW, false, false);
    *ok = built.func != NULL;
    if (!built.func)
        return false;
    *ok = (a_reg < 0 || anvil_mir_set_fixed_reg(built.func, built.a, a_reg)) && (c_reg < 0 || anvil_mir_set_fixed_reg(built.func, built.c, c_reg)) &&
          (scratch_reg < 0 || anvil_mir_set_instr_scratch(built.func, load_through(built.func, built.q), ANVIL_MIR_REG_GPR, UINT64_C(1) << scratch_reg)) &&
          allocate(built.func, 16);
    size_t first = load_through(built.func, built.p), second = load_through(built.func, built.q);
    anvil_mir_func_set_sched_model(built.func, anvil_cpu_sched_model(cpu));
    anvil_mir_schedule_target_t target = declared(16);
    bool changed = true;
    *ok = *ok && first != SIZE_MAX && second == first + 2 && anvil_mir_schedule_allocated(built.func, &target, &changed) && verified(built.func);
    bool rose = load_through(built.func, built.q) == load_through(built.func, built.p) + 1;
    *ok = *ok && changed == rose;
    anvil_mir_func_destroy(built.func);
    return rose;
}

/* After allocation the registers order the instructions: the second load
 * rises into the first one's shadow in a register of its own, not into
 * the register the first load's reader still reads, nor over it with
 * printer scratch in that register, nor from a register the printer may
 * write undeclared, nor for an out-of-order model. */
static void allocated(void)
{
    bool ok;
    bool rose = allocated_rises(6, 7, -1, ANVIL_CPU_ARM64_CORTEX_A53, &ok);
    CHECK(ok && rose, "after allocation a load in a register of its own rises into the shadow");
    rose = allocated_rises(6, 6, -1, ANVIL_CPU_ARM64_CORTEX_A53, &ok);
    CHECK(ok && !rose, "a load stays behind the reader of the register it overwrites");
    rose = allocated_rises(6, 7, 6, ANVIL_CPU_ARM64_CORTEX_A53, &ok);
    CHECK(ok && !rose, "a load stays behind the reader of the register its printer scratch overwrites");
    rose = allocated_rises(6, 20, -1, ANVIL_CPU_ARM64_CORTEX_A53, &ok);
    CHECK(ok && !rose, "a value in an undeclared register keeps its instruction in place");
    rose = allocated_rises(6, 7, -1, ANVIL_CPU_ARM64_CORTEX_A72, &ok);
    CHECK(ok && !rose, "no scheduling after allocation for an out-of-order model");
}

/* Spill code moves with its dependences: eight values live across three
 * registers spill and reload; the scheduled function verifies (every read
 * finds its value in its register), keeps its instructions and gives one
 * order for one input. */
static void allocated_spills(void)
{
    enum { VALUES = 8 };
    anvil_mir_func_t *funcs[2] = {NULL, NULL};
    bool ok = true;
    for (int copy = 0; copy < 2; copy++) {
        anvil_mir_func_t *func = anvil_mir_func_create("spills");
        funcs[copy] = func;
        if (!func) {
            ok = false;
            break;
        }
        anvil_mir_vreg_t argument = gpr(func), base = gpr(func), values[VALUES], sum = gpr(func);
        ok = ok && anvil_mir_set_live_in(func, argument, true) && anvil_mir_set_fixed_reg(func, argument, 0) &&
             anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, base, &argument, 1);
        for (int v = 0; v < VALUES && ok; v++) {
            values[v] = gpr(func);
            ok = anvil_mir_add_instr_imm_uses(func, ANVIL_MIR_OP_LOAD, values[v], &base, 1, 8 * v);
        }
        ok = ok && add2(func, ANVIL_MIR_OP_MUL, sum, values[0], values[1]);
        for (int v = 2; v < VALUES && ok; v++) {
            anvil_mir_vreg_t product = gpr(func), next = gpr(func);
            ok = add2(func, ANVIL_MIR_OP_MUL, product, values[v], values[v - 1]) && add2(func, ANVIL_MIR_OP_ADD, next, sum, product);
            sum = next;
        }
        ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &sum, 1) &&
             anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && allocate(func, 3);
        size_t spills = 0;
        anvil_mir_instr_info_t info;
        for (size_t index = 0; ok && index < anvil_mir_num_instrs(func); index++)
            spills += anvil_mir_get_instr_info(func, index, &info) && (info.op == ANVIL_MIR_OP_SPILL_LOAD || info.op == ANVIL_MIR_OP_SPILL_STORE);
        size_t count = anvil_mir_num_instrs(func);
        anvil_mir_func_set_sched_model(func, anvil_cpu_sched_model(ANVIL_CPU_ARM64_CORTEX_A53));
        anvil_mir_schedule_target_t target = declared(3);
        ok = ok && spills > 0 && anvil_mir_schedule_allocated(func, &target, NULL) && verified(func) && anvil_mir_num_instrs(func) == count;
    }
    bool same = ok;
    anvil_mir_instr_info_t a, b;
    for (size_t index = 0; same && index < anvil_mir_num_instrs(funcs[0]); index++)
        same = anvil_mir_get_instr_info(funcs[0], index, &a) && anvil_mir_get_instr_info(funcs[1], index, &b) && a.op == b.op && a.def == b.def;
    CHECK(ok && same, "spill code scheduled after allocation verifies, deterministically");
    anvil_mir_func_destroy(funcs[0]);
    anvil_mir_func_destroy(funcs[1]);
}

/* Each allocation of the scheduler failing in turn (anvil_mir_calloc,
 * anvil_mir_realloc), before allocation or after it: false, with every
 * instruction where it was and the function verifying; once all succeed,
 * the load rises. */
static void allocation_failure(bool allocated)
{
    bool failed = false, moved = false;
    for (size_t successes = 0; successes < 64 && !moved; successes++) {
        built_t built = build(SHAPE_SHADOW, false, false);
        if (!built.func || (allocated && !(anvil_mir_set_fixed_reg(built.func, built.a, 6) && anvil_mir_set_fixed_reg(built.func, built.c, 7) &&
                                           allocate(built.func, 16)))) {
            CHECK(false, "allocation failure function");
            anvil_mir_func_destroy(built.func);
            return;
        }
        enum { SHOWN = ARGUMENTS + 8 };
        size_t count = anvil_mir_num_instrs(built.func), first = load_through(built.func, built.p);
        anvil_mir_opcode_t before[SHOWN];
        for (size_t index = 0; index < count && index < SHOWN; index++) {
            anvil_mir_instr_info_t info;
            before[index] = anvil_mir_get_instr_info(built.func, index, &info) ? info.op : ANVIL_MIR_OP_INVALID;
        }
        anvil_mir_schedule_target_t target = allocated ? declared(16) : roomy();
        anvil_mir_test_fail_alloc_after(built.func, successes);
        bool scheduled = allocated ? anvil_mir_schedule_allocated(built.func, &target, NULL) : anvil_mir_schedule(built.func, &target);
        anvil_mir_test_disable_alloc_fail(built.func);
        if (!scheduled) {
            bool same = anvil_mir_num_instrs(built.func) == count && load_through(built.func, built.q) == first + 2;
            for (size_t index = 0; index < count && index < SHOWN && same; index++) {
                anvil_mir_instr_info_t info;
                same = anvil_mir_get_instr_info(built.func, index, &info) && info.op == before[index];
            }
            char message[120];
            snprintf(message, sizeof(message), "scheduling %s allocation failing after %zu allocations leaves the function as it was",
                     allocated ? "after" : "before", successes);
            CHECK(same && verified(built.func), message);
            failed = true;
        } else {
            moved = load_through(built.func, built.q) == first + 1 && verified(built.func);
        }
        anvil_mir_func_destroy(built.func);
    }
    CHECK(failed && moved, allocated ? "the scheduler after allocation fails on each allocation, then raises the load"
                                     : "the scheduler fails on each allocation, then raises the load");
}

/* A loop test copied into the latch (anvil_mir_duplicate_branch_targets)
 * keeps no location on its load: the copy reads the next iteration's
 * address, which the location (one run of the IR block) does not name.
 * entry: p = argument; br test.  test: x = *p; c = x != 0; br c body, done.
 * body: *p = 0; p = p + 4; br test.  done: ret. */
static void rotated_locations(void)
{
    anvil_mir_func_t *func = anvil_mir_func_create("rotated");
    if (!func)
        return;
    anvil_mir_block_t entry = anvil_mir_current_block(func), test = anvil_mir_add_block(func, "test");
    anvil_mir_block_t body = anvil_mir_add_block(func, "body"), done = anvil_mir_add_block(func, "done");
    anvil_mir_vreg_t argument = gpr(func), p = gpr(func), x = gpr(func), zero = gpr(func), four = gpr(func), next = gpr(func);
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t compared[2] = {x, zero}, stored[2] = {zero, p};
    bool ok = anvil_mir_set_current_block(func, entry) && anvil_mir_set_live_in(func, argument, true) && anvil_mir_set_fixed_reg(func, argument, 0) &&
              anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, p, &argument, 1) && anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, zero, 0) &&
              anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, four, 4) && anvil_mir_add_branch(func, test) && anvil_mir_set_current_block(func, test);
    size_t load = anvil_mir_num_instrs(func);
    ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, x, &p, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_CMP_NE, c, compared, 2) &&
         anvil_mir_add_cond_branch(func, c, body, done) && anvil_mir_set_current_block(func, body) &&
         anvil_mir_add_instr(func, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2) && add2(func, ANVIL_MIR_OP_ADD, next, p, four) &&
         anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, p, &next, 1) && anvil_mir_add_branch(func, test) && anvil_mir_set_current_block(func, done) &&
         anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_instr_memory_location(func, load, &location_p, 4) &&
         anvil_mir_duplicate_branch_targets(func, 4) && verified(func);
    size_t loads = 0, located = 0;
    for (size_t index = 0; ok && index < anvil_mir_num_instrs(func); index++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(func, index, &info) || info.op != ANVIL_MIR_OP_LOAD)
            continue;
        size_t bytes = 0;
        loads++;
        located += anvil_mir_get_instr_memory_location(func, index, &bytes) == &location_p && bytes == 4;
    }
    CHECK(ok && loads == 2 && located == 1, "a load a loop rotation copies loses its location, the original keeps it");
    anvil_mir_func_destroy(func);
}

/* A redefinition stays after every reader of a view of the value it
 * overwrites (an extension may share its register):
 * x = argument; z = zext x; r = z + z; x = *q; s = x + x; e = r + s.
 * The load would issue sooner above r's add. */
static void views(void)
{
    anvil_mir_func_t *func = anvil_mir_func_create("views");
    if (!func)
        return;
    anvil_mir_vreg_t argument = gpr(func), address = gpr(func), q = gpr(func), x = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t z = gpr(func), r = gpr(func), s = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 32), wide = gpr(func), e = gpr(func);
    bool ok = anvil_mir_set_live_in(func, argument, true) && anvil_mir_set_fixed_reg(func, argument, 0) && anvil_mir_set_live_in(func, address, true) &&
              anvil_mir_set_fixed_reg(func, address, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_TRUNC, x, &argument, 1) &&
              anvil_mir_add_instr(func, ANVIL_MIR_OP_COPY, q, &address, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_ZEXT, z, &x, 1) &&
              add2(func, ANVIL_MIR_OP_ADD, r, z, z);
    size_t reader = anvil_mir_num_instrs(func) - 1;
    ok = ok && anvil_mir_add_instr(func, ANVIL_MIR_OP_LOAD, x, &q, 1) && add2(func, ANVIL_MIR_OP_ADD, s, x, x) &&
         anvil_mir_add_instr(func, ANVIL_MIR_OP_ZEXT, wide, &s, 1) && add2(func, ANVIL_MIR_OP_ADD, e, r, wide) &&
         anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &e, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_func_set_sched_model(func, anvil_cpu_sched_model(ANVIL_CPU_ARM64_CORTEX_A53));
    anvil_mir_schedule_target_t target = roomy();
    ok = ok && verified(func) && anvil_mir_schedule(func, &target) && verified(func);
    CHECK(ok && load_through(func, q) > reader, "a redefinition stays after the readers of a view of the value it overwrites");
    anvil_mir_func_destroy(func);
}

int main(void)
{
    models();
    gating();
    shadow();
    barriers();
    stack_extent();
    stack_arguments();
    long_glue();
    memory();
    views();
    rotated_locations();
    lowered_memory();
    flags();
    determinism();
    allocated();
    allocated_spills();
    allocation_failure(false);
    allocation_failure(true);
    incoming_arguments();
    targets();
    context_failure();
    shared_countdown();
    allocated_targets();
    if (failures) {
        fprintf(stderr, "schedule_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("schedule_regression: all checks passed\n");
    return 0;
}
