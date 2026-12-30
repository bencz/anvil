/* Tail recursion through an accumulator (ANVIL_PASS_TAIL_RECURSION): a
 * return of x op f(args) for op ADD, MUL, AND, OR or XOR becomes a jump
 * back, the accumulator starting from op's identity (all ones for AND),
 * on every target.  A function mixing two such operations rewrites the
 * returns of the first and keeps the other's call; SUB and a
 * floating-point multiply keep theirs. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_ADD, OP_MUL, OP_AND, OP_OR, OP_XOR, OP_SUB, OP_FMUL };

/* x op f(n - 1) returned directly, f(n - 1) op x, or x op f(n - 1)
 * reaching the return through its PHI. */
enum { FORM_DIRECT, FORM_LEFT, FORM_PHI };

typedef struct {
    const char *name;
    int op;
    anvil_type_kind_t kind;
    int form;
} shape_t;

static const shape_t accumulating[] = {
    {"sum_i32", OP_ADD, ANVIL_TYPE_I32, FORM_DIRECT}, {"fact_i64", OP_MUL, ANVIL_TYPE_I64, FORM_DIRECT},
    {"and_u64", OP_AND, ANVIL_TYPE_U64, FORM_DIRECT}, {"or_u32", OP_OR, ANVIL_TYPE_U32, FORM_DIRECT},
    {"xor_i16", OP_XOR, ANVIL_TYPE_I16, FORM_DIRECT}, {"mul_left", OP_MUL, ANVIL_TYPE_I32, FORM_LEFT},
    {"xor_left", OP_XOR, ANVIL_TYPE_U64, FORM_LEFT},  {"mul_phi", OP_MUL, ANVIL_TYPE_I64, FORM_PHI},
    {"and_phi", OP_AND, ANVIL_TYPE_U32, FORM_PHI},
};

static int failures;

static anvil_type_t *type_of(anvil_ctx_t *ctx, anvil_type_kind_t kind)
{
    switch (kind) {
    case ANVIL_TYPE_I16:
        return anvil_type_i16(ctx);
    case ANVIL_TYPE_I64:
        return anvil_type_i64(ctx);
    case ANVIL_TYPE_U32:
        return anvil_type_u32(ctx);
    case ANVIL_TYPE_U64:
        return anvil_type_u64(ctx);
    case ANVIL_TYPE_F64:
        return anvil_type_f64(ctx);
    default:
        return anvil_type_i32(ctx);
    }
}

static anvil_value_t *constant(anvil_ctx_t *ctx, anvil_type_kind_t kind, int value)
{
    switch (kind) {
    case ANVIL_TYPE_I16:
        return anvil_const_i16(ctx, (int16_t)value);
    case ANVIL_TYPE_I64:
        return anvil_const_i64(ctx, value);
    case ANVIL_TYPE_U32:
        return anvil_const_u32(ctx, (uint32_t)value);
    case ANVIL_TYPE_U64:
        return anvil_const_u64(ctx, (uint64_t)value);
    default:
        return anvil_const_i32(ctx, value);
    }
}

static anvil_value_t *combine(anvil_ctx_t *ctx, int op, anvil_value_t *left, anvil_value_t *right)
{
    switch (op) {
    case OP_ADD:
        return anvil_build_add(ctx, left, right, "c");
    case OP_MUL:
        return anvil_build_mul(ctx, left, right, "c");
    case OP_AND:
        return anvil_build_and(ctx, left, right, "c");
    case OP_OR:
        return anvil_build_or(ctx, left, right, "c");
    case OP_XOR:
        return anvil_build_xor(ctx, left, right, "c");
    case OP_SUB:
        return anvil_build_sub(ctx, left, right, "c");
    default:
        return anvil_build_fmul(ctx, left, right, "c");
    }
}

static anvil_value_t *self_call(anvil_ctx_t *ctx, anvil_func_t *func, anvil_value_t *arg)
{
    anvil_value_t *result = NULL;
    return anvil_build_call_checked(ctx, func->value, &arg, 1, "r", &result) ? result : NULL;
}

/* f(n) = n == 0 ? n + 1 : n op f(n - 1) in the shape's form, over the
 * shape's type (an integer n; a double one converted from it for FMUL). */
static anvil_func_t *build_shape(anvil_module_t *module, const shape_t *shape)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *type = type_of(ctx, shape->kind);
    anvil_type_kind_t count_kind = shape->op == OP_FMUL ? ANVIL_TYPE_I32 : shape->kind;
    anvil_type_t *count = type_of(ctx, count_kind);
    anvil_func_t *func = anvil_func_create(module, shape->name, anvil_type_func(ctx, type, &count, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *base = anvil_block_create(func, "base"), *recurse = anvil_block_create(func, "recurse");
    anvil_block_t *join = shape->form == FORM_PHI ? anvil_block_create(func, "join") : NULL;
    anvil_value_t *n = anvil_func_get_param(func, 0);
    anvil_value_t *zero = constant(ctx, count_kind, 0), *one = constant(ctx, count_kind, 1);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, zero, "done"), base, recurse);
    anvil_set_insert_point(ctx, base);
    anvil_value_t *last = anvil_build_add(ctx, n, one, "last");
    if (shape->op == OP_FMUL)
        last = anvil_build_sitofp(ctx, last, type, "lastf");
    if (join)
        anvil_build_br(ctx, join);
    else
        anvil_build_ret(ctx, last);
    anvil_set_insert_point(ctx, recurse);
    anvil_value_t *x = shape->op == OP_FMUL ? anvil_build_sitofp(ctx, n, type, "nf") : n;
    anvil_value_t *rest = self_call(ctx, func, anvil_build_sub(ctx, n, one, "next"));
    anvil_value_t *value = shape->form == FORM_LEFT ? combine(ctx, shape->op, rest, x) : combine(ctx, shape->op, x, rest);
    if (!join) {
        anvil_build_ret(ctx, value);
        return func;
    }
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *result = anvil_build_phi(ctx, type, "result");
    anvil_phi_add_incoming(result, last, base);
    anvil_phi_add_incoming(result, value, recurse);
    anvil_build_ret(ctx, result);
    return func;
}

/* f(n) = n * f(n - 1) under an entry that loops on itself while n is -5:
 * a branch to the entry would skip the header's PHIs, so the pass leaves
 * the function alone. */
static anvil_func_t *build_entry_loop(anvil_module_t *module)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(module, "entry_loop", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func), *body = anvil_block_create(func, "body");
    anvil_block_t *base = anvil_block_create(func, "base"), *recurse = anvil_block_create(func, "recurse");
    anvil_value_t *n = anvil_func_get_param(func, 0), *one = anvil_const_i32(ctx, 1);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, -5), "again"), entry, body);
    anvil_set_insert_point(ctx, body);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, 0), "done"), base, recurse);
    anvil_set_insert_point(ctx, base);
    anvil_build_ret(ctx, one);
    anvil_set_insert_point(ctx, recurse);
    anvil_build_ret(ctx, anvil_build_mul(ctx, n, self_call(ctx, func, anvil_build_sub(ctx, n, one, "next")), "m"));
    return func;
}

/* f(n) = n * f(n - 1) through a return PHI whose block also stores to a
 * global on every level: n, or (`second_phi`) a PHI of its own taking
 * n + 1 from the base and n - 1 from the recursive block.  A jump back
 * from the recursive block would skip the store (and leave the second PHI
 * naming a block that no longer reaches it), so both keep their call. */
static anvil_func_t *build_busy_join(anvil_module_t *module, const char *name, bool second_phi)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    char global_name[32];
    snprintf(global_name, sizeof(global_name), "%s_seen", name);
    anvil_value_t *seen = anvil_module_add_global(module, global_name, i32, ANVIL_LINK_EXTERNAL);
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *base = anvil_block_create(func, "base"), *recurse = anvil_block_create(func, "recurse");
    anvil_block_t *join = anvil_block_create(func, "join");
    anvil_value_t *n = anvil_func_get_param(func, 0), *one = anvil_const_i32(ctx, 1);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, 0), "done"), base, recurse);
    anvil_set_insert_point(ctx, base);
    anvil_value_t *last = anvil_build_add(ctx, n, one, "last");
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, recurse);
    anvil_value_t *next = anvil_build_sub(ctx, n, one, "next");
    anvil_value_t *product = anvil_build_mul(ctx, n, self_call(ctx, func, next), "m");
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *result = anvil_build_phi(ctx, i32, "result");
    anvil_phi_add_incoming(result, one, base);
    anvil_phi_add_incoming(result, product, recurse);
    anvil_value_t *stored = n;
    if (second_phi) {
        stored = anvil_build_phi(ctx, i32, "stored");
        anvil_phi_add_incoming(stored, last, base);
        anvil_phi_add_incoming(stored, next, recurse);
    }
    anvil_build_store(ctx, stored, seen);
    anvil_build_ret(ctx, result);
    return func;
}

/* f(n) = n == 0 ? 1 : (n & 1 ? n * f(n - 1) : n + f(n - 1)): the multiply's
 * return comes first and names the accumulator; the add keeps its call. */
static anvil_func_t *build_mixed(anvil_module_t *module)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(module, "mixed", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *base = anvil_block_create(func, "base"), *pick = anvil_block_create(func, "pick");
    anvil_block_t *odd = anvil_block_create(func, "odd"), *even = anvil_block_create(func, "even");
    anvil_value_t *n = anvil_func_get_param(func, 0), *one = anvil_const_i32(ctx, 1);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, 0), "done"), base, pick);
    anvil_set_insert_point(ctx, base);
    anvil_build_ret(ctx, one);
    anvil_set_insert_point(ctx, pick);
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, anvil_build_and(ctx, n, one, "low"), anvil_const_i32(ctx, 0), "isodd"), odd, even);
    anvil_set_insert_point(ctx, odd);
    anvil_build_ret(ctx, anvil_build_mul(ctx, n, self_call(ctx, func, anvil_build_sub(ctx, n, one, "a")), "m"));
    anvil_set_insert_point(ctx, even);
    anvil_build_ret(ctx, anvil_build_add(ctx, n, self_call(ctx, func, anvil_build_sub(ctx, n, one, "b")), "s"));
    return func;
}

/* all(n) = n == 0 ? true : (n & 1) != 0 op all(n - 1) over i1 (op AND or
 * OR): AND's accumulator starts from 1, an i1's all ones. */
static anvil_func_t *build_bool(anvil_module_t *module, const char *name, int op)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, anvil_type_i1(ctx), &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *base = anvil_block_create(func, "base"), *recurse = anvil_block_create(func, "recurse");
    anvil_value_t *n = anvil_func_get_param(func, 0), *zero = anvil_const_i32(ctx, 0), *one = anvil_const_i32(ctx, 1);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, zero, "done"), base, recurse);
    anvil_set_insert_point(ctx, base);
    anvil_build_ret(ctx, anvil_const_i1(ctx, true));
    anvil_set_insert_point(ctx, recurse);
    anvil_value_t *odd = anvil_build_cmp_ne(ctx, anvil_build_and(ctx, n, one, "low"), zero, "odd");
    anvil_value_t *rest = self_call(ctx, func, anvil_build_sub(ctx, n, one, "next"));
    anvil_build_ret(ctx, combine(ctx, op, odd, rest));
    return func;
}

static size_t calls_in(const anvil_func_t *func)
{
    size_t calls = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            calls += instr->op == ANVIL_OP_CALL;
    return calls;
}

/* The accumulator's start: the header PHI named tre.acc takes it from the
 * entry. */
static anvil_value_t *accumulator_start(const anvil_func_t *func)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr && instr->op == ANVIL_OP_PHI; instr = instr->next)
            if (instr->result && instr->result->name && strcmp(instr->result->name, "tre.acc") == 0)
                for (size_t item = 0; item < instr->num_phi_incoming; item++)
                    if (instr->phi_blocks[item] == func->entry)
                        return instr->operands[item];
    return NULL;
}

static bool named(const anvil_value_t *value, const char *prefix)
{
    return value && value->name && strncmp(value->name, prefix, strlen(prefix)) == 0;
}

/* Whether the function has a step and every step takes n through the
 * header's PHI for it, not the parameter the PHI replaced. */
static bool steps_read_param_phi(const anvil_func_t *func)
{
    size_t steps = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (!named(instr->result, "tre.step"))
                continue;
            const anvil_value_t *x = instr->num_operands == 2 ? instr->operands[1] : NULL;
            if (!x || x->kind != ANVIL_VAL_INSTR || x->data.instr->op != ANVIL_OP_PHI || !named(x, "tre.param"))
                return false;
            steps++;
        }
    }
    return steps > 0;
}

static bool is_constant(const anvil_value_t *value, int64_t expected, anvil_type_kind_t kind)
{
    if (!value || value->kind != ANVIL_VAL_CONST_INT || !value->type || value->type->kind != kind)
        return false;
    int64_t bits = value->data.i;
    if (kind == ANVIL_TYPE_I1)
        return (bits & 1) == (expected & 1);
    return kind == ANVIL_TYPE_U64 || kind == ANVIL_TYPE_I64 ? bits == expected : (bits & 0xffff) == (expected & 0xffff);
}

static void check(bool ok, const char *what, anvil_arch_t arch)
{
    if (!ok) {
        fprintf(stderr, "[FAIL] arch %d: %s\n", (int)arch, what);
        failures++;
    }
}

/* Identities by operation: ADD, OR, XOR 0; MUL 1; AND all ones. */
static int64_t identity_of(int op)
{
    return op == OP_MUL ? 1 : op == OP_AND ? -1 : 0;
}

/* Assembler XF (S/370) spells '_' as '@'. */
static bool same_name(const char *text, const char *name, size_t length)
{
    for (size_t at = 0; at < length; at++) {
        bool underscore = name[at] == '_' && text[at] == '@';
        if (!underscore && tolower((unsigned char)text[at]) != tolower((unsigned char)name[at]))
            return false;
    }
    return true;
}

static bool symbol_char(char c)
{
    return isalnum((unsigned char)c) || c == '_' || c == '@';
}

/* Whether a line of `assembly` that calls (or loads the address to call)
 * names `name` as a whole symbol, in any printer's spelling. */
static bool calls_itself(const char *assembly, const char *name)
{
    static const char *const call_forms[] = {"\tcall", "\tbl ", "\tbl\t", "\tjsr ", "=V(", "LARL  R15,", "BRASL "};
    size_t length = strlen(name);
    for (const char *line = assembly; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t size = end ? (size_t)(end - line) : strlen(line);
        bool call = false;
        for (size_t form = 0; form < sizeof(call_forms) / sizeof(call_forms[0]); form++) {
            const char *hit = strstr(line, call_forms[form]);
            call = call || (hit && hit < line + size);
        }
        for (size_t at = 0; call && at + length <= size; at++) {
            bool whole = (at == 0 || !symbol_char(line[at - 1])) && (at + length == size || !symbol_char(line[at + length]));
            if (whole && same_name(line + at, name, length))
                return true;
        }
        line = end ? end + 1 : NULL;
    }
    return false;
}

/* The pass on each shape; then, on a module of the same shapes the pass
 * never saw, the O2 pipeline and code generation: no function calls
 * itself (a runtime helper, such as a 64-bit multiply on a 31-bit
 * target, may remain), while the kept shapes still do. */
static void check_target(anvil_arch_t arch)
{
    static const shape_t kept[] = {{"sub_i32", OP_SUB, ANVIL_TYPE_I32, FORM_DIRECT}, {"fmul_f64", OP_FMUL, ANVIL_TYPE_F64, FORM_DIRECT}};
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "accumulate") : NULL;
    if (!module || anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) != ANVIL_OK) {
        check(false, "context", arch);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
        return;
    }
    char message[160];
    for (size_t s = 0; s < sizeof(accumulating) / sizeof(accumulating[0]); s++) {
        anvil_func_t *func = build_shape(module, &accumulating[s]);
        char error[256] = {0};
        bool ok = anvil_pass_tail_recursion(func) == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(func, error, sizeof(error)) && calls_in(func) == 0 &&
                  is_constant(accumulator_start(func), identity_of(accumulating[s].op), accumulating[s].kind) && steps_read_param_phi(func);
        snprintf(message, sizeof(message), "%s becomes a loop from its identity, its step reading n's PHI %s", accumulating[s].name, error);
        check(ok, message, arch);
    }
    for (size_t s = 0; s < sizeof(kept) / sizeof(kept[0]); s++) {
        anvil_func_t *func = build_shape(module, &kept[s]);
        bool ok = anvil_pass_tail_recursion(func) == ANVIL_PASS_RUN_UNCHANGED && calls_in(func) == 1;
        snprintf(message, sizeof(message), "%s keeps its call", kept[s].name);
        check(ok, message, arch);
    }
    for (int op = OP_AND; op <= OP_OR; op++) {
        char name[16];
        snprintf(name, sizeof(name), "bool_%d", op);
        anvil_func_t *func = build_bool(module, name, op);
        char error[256] = {0};
        bool ok = anvil_pass_tail_recursion(func) == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(func, error, sizeof(error)) && calls_in(func) == 0 &&
                  is_constant(accumulator_start(func), identity_of(op), ANVIL_TYPE_I1);
        snprintf(message, sizeof(message), "%s over i1 becomes a loop from its identity %s", name, error);
        check(ok, message, arch);
    }
    for (int second_phi = 0; second_phi < 2; second_phi++) {
        anvil_func_t *busy = build_busy_join(module, second_phi ? "busy_phis" : "busy_store", second_phi);
        char busy_error[256] = {0};
        bool kept = anvil_pass_tail_recursion(busy) == ANVIL_PASS_RUN_UNCHANGED && anvil_func_verify(busy, busy_error, sizeof(busy_error)) &&
                    calls_in(busy) == 1;
        snprintf(message, sizeof(message), "a return block that also stores%s keeps its call %s", second_phi ? " a second PHI" : "", busy_error);
        check(kept, message, arch);
    }
    anvil_func_t *looped = build_entry_loop(module);
    check(anvil_pass_tail_recursion(looped) == ANVIL_PASS_RUN_UNCHANGED && calls_in(looped) == 1, "a function whose entry has a predecessor keeps its call",
          arch);
    anvil_func_t *mixed = build_mixed(module);
    char error[256] = {0};
    check(anvil_pass_tail_recursion(mixed) == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(mixed, error, sizeof(error)) && calls_in(mixed) == 1 &&
              is_constant(accumulator_start(mixed), 1, ANVIL_TYPE_I32),
          "mixed multiplies into an accumulator from 1 and keeps the add's call", arch);
    anvil_module_destroy(module);

    module = anvil_module_create(ctx, "pipeline");
    for (size_t s = 0; module && s < sizeof(accumulating) / sizeof(accumulating[0]); s++)
        build_shape(module, &accumulating[s]);
    for (size_t s = 0; module && s < sizeof(kept) / sizeof(kept[0]); s++)
        build_shape(module, &kept[s]);
    if (module) {
        build_bool(module, "bool_and", OP_AND);
        build_bool(module, "bool_or", OP_OR);
    }
    char *assembly = NULL;
    size_t length = 0;
    bool printed = module && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    check(printed, "pipeline module prints", arch);
    for (size_t s = 0; printed && s < sizeof(accumulating) / sizeof(accumulating[0]); s++) {
        snprintf(message, sizeof(message), "%s does not call itself at O2", accumulating[s].name);
        check(!calls_itself(assembly, accumulating[s].name), message, arch);
    }
    check(!printed || (!calls_itself(assembly, "bool_and") && !calls_itself(assembly, "bool_or")), "i1 functions do not call themselves at O2", arch);
    for (size_t s = 0; printed && s < sizeof(kept) / sizeof(kept[0]); s++) {
        snprintf(message, sizeof(message), "%s still calls itself at O2", kept[s].name);
        check(calls_itself(assembly, kept[s].name), message, arch);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Under every allocation budget the pass either completes or fails with
 * the function as it was (verifiable, its calls in place) and an error in
 * the context. */
static void check_allocation_failures(void)
{
    static const shape_t shapes[] = {{"fact_i64", OP_MUL, ANVIL_TYPE_I64, FORM_DIRECT}, {"and_phi", OP_AND, ANVIL_TYPE_U64, FORM_PHI}};
    for (size_t s = 0; s <= sizeof(shapes) / sizeof(shapes[0]); s++) {
        bool completed = false;
        for (size_t allowance = 0; !completed && allowance < 256; allowance++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
            anvil_module_t *module = anvil_module_create(ctx, "budget");
            anvil_func_t *func = s < sizeof(shapes) / sizeof(shapes[0]) ? build_shape(module, &shapes[s]) : build_mixed(module);
            size_t before = calls_in(func);
            anvil_test_fail_alloc_after(ctx, allowance);
            anvil_pass_result_t status = anvil_pass_tail_recursion(func);
            anvil_test_disable_alloc_fail(ctx);
            const char *reason = anvil_ctx_get_error(ctx);
            bool reported = status != ANVIL_PASS_RUN_ERROR || (reason && *reason);
            anvil_ctx_clear_error(ctx);
            char error[256] = {0};
            bool valid = anvil_func_verify(func, error, sizeof(error));
            completed = status == ANVIL_PASS_RUN_CHANGED;
            bool expected = reported && (completed ? calls_in(func) == before - 1 : status == ANVIL_PASS_RUN_ERROR && calls_in(func) == before);
            if (!valid || !expected) {
                fprintf(stderr, "[FAIL] shape %zu allowance %zu: status %d, %zu calls of %zu, %s\n", s, allowance, (int)status, calls_in(func), before, error);
                anvil_dump_module(stderr, module);
                failures++;
                completed = true;
            }
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
        if (!completed) {
            fprintf(stderr, "[FAIL] shape %zu never completes\n", s);
            failures++;
        }
    }
}

int main(void)
{
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++)
        check_target((anvil_arch_t)arch);
    check_allocation_failures();
    if (failures) {
        fprintf(stderr, "tail_recursion_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("tail_recursion_regression: passed\n");
    return 0;
}
