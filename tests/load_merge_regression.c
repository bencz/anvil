/* Load elimination at joins (R44): values the predecessors leave merge in
 * PHIs, a load added on the one predecessor without the value (partial
 * redundancy elimination) where it runs only where the load did, and the
 * forwarding of an integer store's part to a narrower load, in load
 * elimination and store-load propagation, each merge only where it runs
 * fewer instructions than the load.  Each shape on every target, printed,
 * and under allocation failures. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(bool condition, const char *message, anvil_arch_t arch)
{
    if (!condition) {
        fprintf(stderr, "FAIL (arch %d): %s\n", (int)arch, message);
        failures++;
    }
}

typedef enum {
    SHAPE_DIAMOND,       /* a = *p; if (c) *p = 5; return *p: a PHI */
    SHAPE_PRE_CALL,      /* if (c) clobber(); else *p = 7; return *p: a load after the call */
    SHAPE_CRITICAL,      /* if (!c) *p = 7; return *p: the path without it branches elsewhere too */
    SHAPE_TRAP_BEFORE,   /* SHAPE_PRE_CALL with n / d before the load: kept */
    SHAPE_TRAP_LOCAL,    /* the same on a stack object, which cannot fault: merged */
    SHAPE_LOOP_STORE,    /* *p = 0; while (*p < 10) *p = *p + 1: the loop's value is LICM's, kept */
    SHAPE_LOOP_PRE,      /* the same without the store before the loop: kept */
    SHAPE_LOOP_CLOBBER,  /* a = *p; while (*p < 10) clobber(): the header keeps its load */
    SHAPE_LOOP_ACROSS,   /* *p = 0; while (c) {} return *p: the stored value crosses the loop */
    SHAPE_ADDRESS_LATE,  /* the address computed in the join: kept */
    SHAPE_TWO_LOADS,     /* two loads in the join: one merge */
    SHAPE_NARROW_CONST,  /* *(int64 *)w = K; return ((int32 *)w)[1] */
    SHAPE_NARROW_VALUE,  /* *(int64 *)w = v; c ? ... : ...; return ((int32 *)w)[1] */
    SHAPE_NARROW_ADJACENT, /* the store right before the narrow load (store-load propagation) */
    SHAPE_NARROW_MERGE,  /* if (c) *w = v; else its top half = n + 2; return that half: a PHI of the parts */
    SHAPE_SIGN_MERGE,    /* the same read whole as uint64: a PHI of the values reinterpreted */
    SHAPE_WIDE_LOAD,     /* x = *w; if (c) *w = v; return the bottom half of *w: parts of a load and a store */
    SHAPE_DEEP,          /* stores in a nested diamond, a block, a store on the other side: PHIs at both joins */
    SHAPE_SWITCH_DUP,    /* *w = K; switch (n) { 0, 1: join; 2: left; default: *w = v }: one incoming per block */
    SHAPE_VOLATILE,      /* *w = K; if (c) a volatile store elsewhere; else *w = v: the volatile path loads */
    SHAPE_FILL_MERGE,    /* if (c) memset(w, 0xab, 8); else *w = K; return *w: a PHI of the filled bytes */
    SHAPE_FILL_VOLATILE, /* the same with a volatile fill: never forwarded */
    SHAPE_FILL_VARIABLE, /* the same filling n bytes: never forwarded */
    SHAPE_FILL_PARTIAL,  /* the same filling 4 of the 8 bytes: never forwarded */
    SHAPE_FILL_FLOAT,    /* the same read as an f64: never forwarded */
    SHAPE_IRREDUCIBLE,   /* *w = v on both ways into a cycle with two entries, read after it: v, no PHI */
    SHAPE_DIVIDE_CONST,  /* SHAPE_PRE_CALL with n / 4 before the load, which cannot trap: merged */
    SHAPE_EXIT_BEFORE,   /* SHAPE_PRE_CALL with a call that may not return before the load: kept */
    SHAPE_INDEXED,       /* a = p[i]; if (c) { p[i] = 5; p[i + 1] = 9; } return p[i], each through its own GEP */
    SHAPE_LATER_BLOCK,   /* SHAPE_DIAMOND, then a block below the join loads *p again: the join's PHI */
    SHAPE_CONSTANTS,     /* if (c) *p = 5; else *p = 7; return *p: a constant on each edge costs what the load did, kept */
    SHAPE_SWAP,          /* a = p[0]; b = p[1]; if (a > b) { p[0] = b; p[1] = a; } return p[0] - p[1]: p[0] merges with one
                            copy, p[1], whose values the first PHI takes, is loaded again */
    SHAPE_SWAP_CRITICAL, /* the same, the test's block going straight to the join: the copy splits that edge, both kept */
    SHAPE_CRITICAL_COPY, /* a = *p; if (c || n >= 0) *p = n + 5; x = *p; then a block below reads x + a: `a` is read past the
                            join, its copy splits an edge, kept */
    SHAPE_TWO_ABOVE,     /* t = n + 1; u = n * 2; if (c) *p = t; else *p = u; return *p: live together, one copy, merged */
    SHAPE_THREE_WAY,     /* a = *p; three ways in, two store fresh values, one leaves a, read past the join: one copy, merged */
    SHAPE_DISJOINT,      /* a = *p; if (c) *p = n + 5; return *p, the test's block going straight to the join: a and n + 5
                            are never live together, no copy, merged */
    SHAPE_PRE_CONST,     /* if (c) clobber(); else *p = 7; return *p: the added load and the constant cost what the load did */
    SHAPE_COUNT
} shape_t;

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    anvil_func_t *func;
    anvil_block_t *entry, *left, *right, *join, *body, *exit;
    anvil_value_t *load;  /* the load expected to go (or stay) */
    anvil_value_t *other; /* SHAPE_TWO_LOADS: the second load */
} built_t;

static const int64_t NARROW_CONSTANT = 0x1122334455667788;

/* n + k of `type` (i32 or i64), computed where it is stored and read
 * nowhere else: the PHI that merges it takes its register, no copy. */
static anvil_value_t *fresh(anvil_ctx_t *ctx, anvil_value_t *n, int32_t k, anvil_type_t *type)
{
    if (anvil_type_bit_width(type) == 32)
        return anvil_build_add(ctx, n, anvil_const_i32(ctx, k), "fresh");
    return anvil_build_add(ctx, anvil_build_sext(ctx, n, type, "wide"), anvil_const_i64(ctx, k), "fresh");
}

/* A call of an unknown function, which may write any memory. */
static void call_clobber(anvil_ctx_t *ctx, anvil_func_t *callee)
{
    anvil_value_t *unused = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "", &unused);
}

static void build(anvil_arch_t arch, shape_t shape, built_t *out)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "load_merge");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    bool narrow = shape >= SHAPE_NARROW_CONST && shape <= SHAPE_IRREDUCIBLE;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, narrow ? i64 : i32), anvil_type_i1(ctx), i32, i64 };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_func_t *clobber = anvil_func_declare(module, "clobber", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    *out = (built_t){ .ctx = ctx, .module = module, .func = func, .entry = anvil_func_get_entry(func) };
    out->left = anvil_block_create(func, "left");
    out->right = anvil_block_create(func, "right");
    out->join = anvil_block_create(func, "join");
    anvil_value_t *p = anvil_func_get_param(func, 0), *c = anvil_func_get_param(func, 1), *n = anvil_func_get_param(func, 2);
    anvil_set_insert_point(ctx, out->entry);
    if (shape == SHAPE_TRAP_LOCAL)
        p = anvil_build_alloca(ctx, i32, "local");

    switch (shape) {
    case SHAPE_DIAMOND:
    case SHAPE_PRE_CALL:
    case SHAPE_TRAP_BEFORE:
    case SHAPE_TRAP_LOCAL:
    case SHAPE_ADDRESS_LATE:
    case SHAPE_TWO_LOADS:
    case SHAPE_DIVIDE_CONST:
    case SHAPE_EXIT_BEFORE:
    case SHAPE_PRE_CONST: {
        anvil_value_t *first = shape == SHAPE_DIAMOND ? anvil_build_load(ctx, i32, p, "first") : NULL;
        anvil_value_t *one[] = { anvil_const_i32(ctx, 1) };
        anvil_build_br_cond(ctx, c, out->left, out->right);
        anvil_set_insert_point(ctx, out->left);
        if (shape == SHAPE_ADDRESS_LATE)
            anvil_build_store(ctx, anvil_const_i32(ctx, 5), anvil_build_gep(ctx, i32, p, one, 1, "left_at"));
        else if (shape == SHAPE_DIAMOND)
            anvil_build_store(ctx, fresh(ctx, n, 5, i32), p);
        else
            call_clobber(ctx, clobber);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->right);
        if (shape == SHAPE_ADDRESS_LATE)
            anvil_build_store(ctx, anvil_const_i32(ctx, 7), anvil_build_gep(ctx, i32, p, one, 1, "right_at"));
        else if (shape == SHAPE_PRE_CONST)
            anvil_build_store(ctx, anvil_const_i32(ctx, 7), p);
        else if (shape != SHAPE_DIAMOND)
            anvil_build_store(ctx, fresh(ctx, n, 7, i32), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        anvil_value_t *quotient = NULL;
        if (shape == SHAPE_TRAP_BEFORE || shape == SHAPE_TRAP_LOCAL)
            quotient = anvil_build_sdiv(ctx, anvil_const_i32(ctx, 100), n, "quotient");
        else if (shape == SHAPE_DIVIDE_CONST)
            quotient = anvil_build_sdiv(ctx, n, anvil_const_i32(ctx, 4), "quarter");
        if (shape == SHAPE_EXIT_BEFORE) {
            anvil_func_t *stop = anvil_func_declare(module, "stop", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
            anvil_func_set_effects(stop, ANVIL_EFFECT_MAY_NOT_RETURN);
            call_clobber(ctx, stop);
        }
        anvil_value_t *address = shape == SHAPE_ADDRESS_LATE ? anvil_build_gep(ctx, i32, p, one, 1, "late") : p;
        out->load = anvil_build_load(ctx, i32, address, "merged");
        anvil_value_t *result = out->load;
        if (shape == SHAPE_TWO_LOADS) {
            out->other = anvil_build_load(ctx, i32, p, "again");
            result = anvil_build_add(ctx, result, out->other, "both");
        }
        if (first)
            result = anvil_build_add(ctx, result, first, "sum");
        if (quotient)
            result = anvil_build_add(ctx, result, quotient, "with_quotient");
        anvil_build_ret(ctx, result);
        break;
    }
    case SHAPE_CRITICAL:
        anvil_build_br_cond(ctx, c, out->left, out->right);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 0), "negative"), out->join, out->right);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_store(ctx, anvil_const_i32(ctx, 7), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i32, p, "merged");
        anvil_build_ret(ctx, out->load);
        break;
    case SHAPE_LOOP_STORE:
    case SHAPE_LOOP_PRE:
    case SHAPE_LOOP_CLOBBER:
    case SHAPE_LOOP_ACROSS: {
        /* entry -> left (header) -> right (body) -> left; left -> join (exit) */
        anvil_value_t *first = NULL;
        if (shape == SHAPE_LOOP_ACROSS) {
            anvil_build_store(ctx, anvil_const_i32(ctx, 0), p);
            anvil_build_br(ctx, out->left);
            anvil_set_insert_point(ctx, out->left);
            anvil_build_br_cond(ctx, c, out->right, out->join);
            anvil_set_insert_point(ctx, out->right);
            anvil_build_br(ctx, out->left);
            anvil_set_insert_point(ctx, out->join);
            out->load = anvil_build_load(ctx, i32, p, "after");
            anvil_build_ret(ctx, out->load);
            break;
        }
        if (shape == SHAPE_LOOP_STORE)
            anvil_build_store(ctx, anvil_const_i32(ctx, 0), p);
        if (shape == SHAPE_LOOP_CLOBBER)
            first = anvil_build_load(ctx, i32, p, "first");
        anvil_build_br(ctx, out->left);
        anvil_set_insert_point(ctx, out->left);
        out->load = anvil_build_load(ctx, i32, p, "header");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, out->load, anvil_const_i32(ctx, 10), "more"), out->right, out->join);
        anvil_set_insert_point(ctx, out->right);
        if (shape == SHAPE_LOOP_CLOBBER)
            call_clobber(ctx, clobber);
        else
            anvil_build_store(ctx, anvil_build_add(ctx, out->load, anvil_const_i32(ctx, 1), "next"), p);
        anvil_build_br(ctx, out->left);
        anvil_set_insert_point(ctx, out->join);
        anvil_build_ret(ctx, first ? anvil_build_add(ctx, out->load, first, "sum") : out->load);
        break;
    }
    case SHAPE_NARROW_CONST:
    case SHAPE_NARROW_VALUE:
    case SHAPE_NARROW_ADJACENT: {
        anvil_value_t *stored = shape == SHAPE_NARROW_CONST ? anvil_const_i64(ctx, NARROW_CONSTANT) : anvil_func_get_param(func, 3);
        anvil_value_t *one[] = { anvil_const_i32(ctx, 1) };
        anvil_value_t *halves = shape == SHAPE_NARROW_ADJACENT ? anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, i32), "halves") : NULL;
        anvil_value_t *high = halves ? anvil_build_gep(ctx, i32, halves, one, 1, "second") : NULL;
        anvil_build_store(ctx, stored, p);
        if (halves)
            out->load = anvil_build_load(ctx, i32, high, "part");
        anvil_build_br_cond(ctx, c, out->left, out->right);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        if (!halves) {
            halves = anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, i32), "halves");
            high = anvil_build_gep(ctx, i32, halves, one, 1, "second");
            out->load = anvil_build_load(ctx, i32, high, "part");
        }
        anvil_build_ret(ctx, out->load);
        break;
    }
    case SHAPE_NARROW_MERGE:
    case SHAPE_SIGN_MERGE:
    case SHAPE_WIDE_LOAD:
    case SHAPE_DEEP:
    case SHAPE_SWITCH_DUP:
    case SHAPE_VOLATILE:
    case SHAPE_FILL_MERGE:
    case SHAPE_FILL_VOLATILE:
    case SHAPE_FILL_VARIABLE:
    case SHAPE_FILL_PARTIAL:
    case SHAPE_FILL_FLOAT: {
        anvil_value_t *v = anvil_func_get_param(func, 3), *constant = anvil_const_i64(ctx, NARROW_CONSTANT);
        anvil_type_t *u64 = anvil_type_u64(ctx), *type = i64;
        anvil_value_t *address = p;
        bool big = anvil_ctx_get_arch_info(ctx)->endian == ANVIL_ENDIAN_BIG;
        if (shape == SHAPE_NARROW_MERGE || shape == SHAPE_WIDE_LOAD) {
            /* NARROW_MERGE reads the top half of the wide value, shifted down, WIDE_LOAD the bottom half. */
            anvil_value_t *one[] = { anvil_const_i32(ctx, (shape == SHAPE_NARROW_MERGE) != big ? 1 : 0) };
            type = i32;
            address = anvil_build_gep(ctx, i32, anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, i32), "halves"), one, 1, "half");
        } else if (shape == SHAPE_SIGN_MERGE) {
            type = u64;
            address = anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, u64), "unsigned");
        } else if (shape == SHAPE_FILL_FLOAT) {
            type = anvil_type_f64(ctx);
            address = anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, type), "real");
        }
        anvil_value_t *other = shape == SHAPE_VOLATILE ? anvil_build_alloca(ctx, i64, "other") : NULL;
        if (shape == SHAPE_WIDE_LOAD)
            anvil_build_load(ctx, i64, p, "wide");
        if (shape == SHAPE_SWITCH_DUP)
            anvil_build_store(ctx, fresh(ctx, n, 1, i64), p);
        if (shape == SHAPE_VOLATILE)
            anvil_build_store(ctx, constant, p);
        if (shape == SHAPE_SWITCH_DUP) {
            anvil_instr_t *dispatch = anvil_build_switch(ctx, n, out->right);
            anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 0), out->join);
            anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 1), out->join);
            anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 2), out->left);
        } else {
            anvil_build_br_cond(ctx, c, out->left, out->right);
        }
        anvil_set_insert_point(ctx, out->left);
        if (shape == SHAPE_DEEP) {
            anvil_block_t *first = anvil_block_create(func, "first"), *second = anvil_block_create(func, "second");
            out->body = anvil_block_create(func, "middle");
            anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 0), "negative"), first, second);
            anvil_set_insert_point(ctx, first);
            anvil_build_store(ctx, v, p);
            anvil_build_br(ctx, out->body);
            anvil_set_insert_point(ctx, second);
            anvil_build_store(ctx, fresh(ctx, n, 3, i64), p);
            anvil_build_br(ctx, out->body);
            anvil_set_insert_point(ctx, out->body);
        } else if (shape == SHAPE_VOLATILE) {
            anvil_memory_access_t access = { .is_volatile = true };
            anvil_build_store_ex(ctx, constant, other, &access);
        } else if (shape >= SHAPE_FILL_MERGE && shape <= SHAPE_FILL_FLOAT) {
            anvil_mem_op_attrs_t attrs = { .is_volatile = shape == SHAPE_FILL_VOLATILE };
            anvil_value_t *size = shape == SHAPE_FILL_VARIABLE ? n : anvil_const_i64(ctx, shape == SHAPE_FILL_PARTIAL ? 4 : 8);
            anvil_build_mem_fill(ctx, p, anvil_const_u8(ctx, 0xab), size, &attrs);
        } else if (shape != SHAPE_SWITCH_DUP) {
            anvil_build_store(ctx, v, p);
        }
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->right);
        if (shape == SHAPE_SWITCH_DUP)
            anvil_build_store(ctx, fresh(ctx, n, 2, i64), p);
        else if (shape == SHAPE_VOLATILE)
            anvil_build_store(ctx, v, p);
        else if (shape == SHAPE_NARROW_MERGE)
            anvil_build_store(ctx, fresh(ctx, n, 2, i32), address);
        else if (shape == SHAPE_SIGN_MERGE)
            anvil_build_store(ctx, constant, p);
        else if (shape != SHAPE_WIDE_LOAD)
            anvil_build_store(ctx, fresh(ctx, n, 2, i64), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, type, address, "merged");
        anvil_value_t *result = out->load;
        if (type == u64)
            result = anvil_build_bitcast(ctx, anvil_build_trunc(ctx, result, anvil_type_u32(ctx), "low"), i32, "signed");
        else if (type == i64)
            result = anvil_build_trunc(ctx, result, i32, "low");
        else if (shape == SHAPE_FILL_FLOAT)
            result = anvil_build_fptosi(ctx, result, i32, "whole");
        anvil_build_ret(ctx, result);
        break;
    }
    case SHAPE_INDEXED:
    case SHAPE_LATER_BLOCK: {
        anvil_value_t *index = anvil_build_sext(ctx, n, i64, "index");
        anvil_value_t *address = shape == SHAPE_INDEXED ? anvil_build_gep(ctx, i32, p, &index, 1, "at") : p;
        anvil_value_t *first = anvil_build_load(ctx, i32, address, "first");
        anvil_build_br_cond(ctx, c, out->left, out->right);
        anvil_set_insert_point(ctx, out->left);
        if (shape == SHAPE_INDEXED) {
            anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i64(ctx, 1), "next");
            anvil_set_no_wrap(next, true);
            anvil_build_store(ctx, fresh(ctx, n, 5, i32), anvil_build_gep(ctx, i32, p, &index, 1, "left_at"));
            anvil_build_store(ctx, anvil_const_i32(ctx, 9), anvil_build_gep(ctx, i32, p, &next, 1, "next_at"));
        } else {
            anvil_build_store(ctx, fresh(ctx, n, 5, i32), p);
        }
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i32, address, "merged");
        anvil_value_t *sum = anvil_build_add(ctx, out->load, first, "sum");
        if (shape == SHAPE_INDEXED) {
            anvil_build_ret(ctx, sum);
            break;
        }
        out->body = anvil_block_create(func, "below");
        anvil_build_br(ctx, out->body);
        anvil_set_insert_point(ctx, out->body);
        out->other = anvil_build_load(ctx, i32, p, "again");
        anvil_build_ret(ctx, anvil_build_add(ctx, sum, out->other, "total"));
        break;
    }
    case SHAPE_CONSTANTS:
        anvil_build_br_cond(ctx, c, out->left, out->right);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_store(ctx, anvil_const_i32(ctx, 5), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_store(ctx, anvil_const_i32(ctx, 7), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i32, p, "merged");
        anvil_build_ret(ctx, out->load);
        break;
    case SHAPE_SWAP:
    case SHAPE_SWAP_CRITICAL: {
        anvil_value_t *one[] = { anvil_const_i32(ctx, 1) };
        anvil_value_t *second = anvil_build_gep(ctx, i32, p, one, 1, "second");
        if (shape == SHAPE_SWAP_CRITICAL) {
            anvil_build_br(ctx, out->right);
            anvil_set_insert_point(ctx, out->right);
        }
        anvil_value_t *a = anvil_build_load(ctx, i32, p, "a"), *b = anvil_build_load(ctx, i32, second, "b");
        anvil_value_t *greater = anvil_build_cmp_gt(ctx, a, b, "greater");
        anvil_build_br_cond(ctx, greater, out->left, shape == SHAPE_SWAP ? out->right : out->join);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_store(ctx, b, p);
        anvil_build_store(ctx, a, second);
        anvil_build_br(ctx, out->join);
        if (shape == SHAPE_SWAP) {
            anvil_set_insert_point(ctx, out->right);
            anvil_build_br(ctx, out->join);
        }
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i32, p, "low");
        out->other = anvil_build_load(ctx, i32, second, "high");
        anvil_build_ret(ctx, anvil_build_sub(ctx, out->load, out->other, "difference"));
        break;
    }
    case SHAPE_CRITICAL_COPY: {
        anvil_value_t *first = anvil_build_load(ctx, i32, p, "first");
        anvil_build_br_cond(ctx, c, out->left, out->right);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 0), "negative"), out->join, out->left);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_store(ctx, fresh(ctx, n, 5, i32), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i32, p, "merged");
        out->body = anvil_block_create(func, "below");
        anvil_build_br(ctx, out->body);
        anvil_set_insert_point(ctx, out->body);
        anvil_build_ret(ctx, anvil_build_add(ctx, out->load, first, "sum"));
        break;
    }
    case SHAPE_TWO_ABOVE: {
        anvil_value_t *t = fresh(ctx, n, 1, i32), *u = anvil_build_mul(ctx, n, anvil_const_i32(ctx, 2), "twice");
        anvil_build_br_cond(ctx, c, out->left, out->right);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_store(ctx, t, p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_store(ctx, u, p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i32, p, "merged");
        anvil_build_ret(ctx, out->load);
        break;
    }
    case SHAPE_DISJOINT: {
        anvil_build_load(ctx, i32, p, "first");
        anvil_build_br(ctx, out->right);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_br_cond(ctx, c, out->left, out->join);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_store(ctx, fresh(ctx, n, 5, i32), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i32, p, "merged");
        anvil_build_ret(ctx, out->load);
        break;
    }
    case SHAPE_THREE_WAY: {
        anvil_block_t *middle = anvil_block_create(func, "middle"), *third = anvil_block_create(func, "third");
        anvil_value_t *first = anvil_build_load(ctx, i32, p, "first");
        anvil_build_br_cond(ctx, c, out->left, middle);
        anvil_set_insert_point(ctx, middle);
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 0), "negative"), out->right, third);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_store(ctx, fresh(ctx, n, 5, i32), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_store(ctx, fresh(ctx, n, 7, i32), p);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, third);
        anvil_build_br(ctx, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i32, p, "merged");
        anvil_build_ret(ctx, anvil_build_add(ctx, out->load, first, "sum"));
        break;
    }
    case SHAPE_IRREDUCIBLE: {
        /* entry -> first | second; first -> left; second -> right;
         * left -> right | join; right -> left | join. */
        anvil_value_t *v = anvil_func_get_param(func, 3);
        anvil_block_t *first = anvil_block_create(func, "first"), *second = anvil_block_create(func, "second");
        anvil_build_br_cond(ctx, c, first, second);
        anvil_set_insert_point(ctx, first);
        anvil_build_store(ctx, v, p);
        anvil_build_br(ctx, out->left);
        anvil_set_insert_point(ctx, second);
        anvil_build_store(ctx, v, p);
        anvil_build_br(ctx, out->right);
        anvil_set_insert_point(ctx, out->left);
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 0), "negative"), out->right, out->join);
        anvil_set_insert_point(ctx, out->right);
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, n, anvil_const_i32(ctx, 9), "large"), out->left, out->join);
        anvil_set_insert_point(ctx, out->join);
        out->load = anvil_build_load(ctx, i64, p, "merged");
        anvil_build_ret(ctx, anvil_build_trunc(ctx, out->load, i32, "low"));
        break;
    }
    default:
        break;
    }
}

static size_t count_op(const anvil_block_t *block, anvil_op_t op)
{
    size_t count = 0;
    for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
        count += instr->op == op;
    return count;
}

static bool linked(const anvil_value_t *value)
{
    return value->data.instr->parent != NULL;
}

static const anvil_value_t *returned(const built_t *built)
{
    const anvil_block_t *block = built->join;
    return block->last && block->last->op == ANVIL_OP_RET ? block->last->operands[0] : NULL;
}

static void expect(anvil_arch_t arch, shape_t shape, const built_t *built)
{
    bool big = anvil_ctx_get_arch_info(built->ctx)->endian == ANVIL_ENDIAN_BIG;
    switch (shape) {
    case SHAPE_DIAMOND:
        check(!linked(built->load) && count_op(built->join, ANVIL_OP_PHI) == 1, "the diamond merges the stored and the loaded value", arch);
        break;
    case SHAPE_PRE_CALL:
    case SHAPE_TRAP_LOCAL:
    case SHAPE_DIVIDE_CONST:
        check(!linked(built->load) && count_op(built->left, ANVIL_OP_LOAD) == 1 && built->left->last->prev->op == ANVIL_OP_LOAD,
              "the path through the call loads at its end", arch);
        check(count_op(built->join, ANVIL_OP_PHI) == 1, "the join merges the added load and the store", arch);
        break;
    case SHAPE_CRITICAL:
    case SHAPE_TRAP_BEFORE:
    case SHAPE_EXIT_BEFORE:
    case SHAPE_ADDRESS_LATE:
    case SHAPE_LOOP_CLOBBER:
    case SHAPE_LOOP_STORE:
    case SHAPE_LOOP_PRE: {
        /* A loop's header load is in `left`; LOOP_CLOBBER loads once before it. */
        size_t loads = shape == SHAPE_LOOP_CLOBBER ? 2u : shape == SHAPE_LOOP_STORE || shape == SHAPE_LOOP_PRE ? 1u : 0u;
        check(linked(built->load), "the load stays", arch);
        check(count_op(built->entry, ANVIL_OP_LOAD) + count_op(built->left, ANVIL_OP_LOAD) + count_op(built->right, ANVIL_OP_LOAD) == loads,
              "no load is added", arch);
        check(count_op(built->left, ANVIL_OP_PHI) == 0, "no value is carried around the loop", arch);
        break;
    }
    case SHAPE_LOOP_ACROSS: {
        const anvil_value_t *value = returned(built);
        check(!linked(built->load) && value && value->kind == ANVIL_VAL_CONST_INT && value->data.i == 0 && count_op(built->left, ANVIL_OP_PHI) == 0,
              "the stored value crosses the loop", arch);
        break;
    }
    case SHAPE_TWO_LOADS:
        check(!linked(built->load) && !linked(built->other) && count_op(built->join, ANVIL_OP_PHI) == 1, "two loads take one merge", arch);
        break;
    case SHAPE_NARROW_CONST: {
        const anvil_value_t *value = returned(built);
        int64_t want = big ? 0x55667788 : 0x11223344;
        check(!linked(built->load) && value && value->kind == ANVIL_VAL_CONST_INT && value->data.i == want, "the constant's half", arch);
        break;
    }
    case SHAPE_NARROW_VALUE:
    case SHAPE_NARROW_ADJACENT: {
        const anvil_value_t *value = returned(built);
        const anvil_instr_t *cast = value && value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
        bool truncated = cast && cast->op == ANVIL_OP_TRUNC;
        const anvil_value_t *source = truncated ? cast->operands[0] : NULL;
        bool shifted = source && source->kind == ANVIL_VAL_INSTR && source->data.instr->op == ANVIL_OP_SHR &&
                       source->data.instr->operands[1]->data.i == 32 && source->data.instr->operands[0] == anvil_func_get_param(built->func, 3);
        bool direct = source == anvil_func_get_param(built->func, 3);
        check(!linked(built->load) && truncated && (big ? direct : shifted), "the value's high half by the byte order", arch);
        break;
    }
    case SHAPE_NARROW_MERGE:
    case SHAPE_WIDE_LOAD: {
        /* The top half of `v` stored in `left`, shifted down and truncated;
         * the bottom half of the load before the branch, truncated. */
        bool shifted = shape == SHAPE_NARROW_MERGE;
        const anvil_block_t *source = shape == SHAPE_NARROW_MERGE ? built->left : built->entry;
        check(!linked(built->load) && count_op(built->join, ANVIL_OP_PHI) == 1, "the parts merge", arch);
        check(count_op(built->left, ANVIL_OP_TRUNC) == 1 && count_op(source, ANVIL_OP_SHR) == (shifted ? 1u : 0u),
              "each part is cut after its access", arch);
        break;
    }
    case SHAPE_SIGN_MERGE:
        check(!linked(built->load) && count_op(built->join, ANVIL_OP_PHI) == 1 && count_op(built->left, ANVIL_OP_BITCAST) == 1,
              "the values merge reinterpreted", arch);
        break;
    case SHAPE_DEEP:
        check(!linked(built->load) && count_op(built->body, ANVIL_OP_PHI) == 1 && count_op(built->join, ANVIL_OP_PHI) == 1,
              "the inner join merges and the outer one merges that", arch);
        break;
    case SHAPE_SWITCH_DUP: {
        const anvil_instr_t *phi = built->join->first;
        check(!linked(built->load) && phi && phi->op == ANVIL_OP_PHI && phi->num_operands == 3, "one incoming per predecessor", arch);
        break;
    }
    case SHAPE_VOLATILE: {
        size_t plain = 0;
        for (const anvil_instr_t *instr = built->left->first; instr; instr = instr->next)
            plain += instr->op == ANVIL_OP_LOAD && !instr->memory_access.is_volatile;
        check(!linked(built->load) && plain == 1 && count_op(built->join, ANVIL_OP_PHI) == 1, "the path through the volatile store loads", arch);
        break;
    }
    case SHAPE_INDEXED:
        check(!linked(built->load) && count_op(built->join, ANVIL_OP_PHI) == 1, "base and index values at one offset merge", arch);
        break;
    case SHAPE_LATER_BLOCK:
        check(!linked(built->load) && !linked(built->other) && count_op(built->join, ANVIL_OP_PHI) == 1 && count_op(built->body, ANVIL_OP_PHI) == 0,
              "the block below reads the join's PHI", arch);
        break;
    case SHAPE_SWAP:
        check(!linked(built->load) && linked(built->other) && count_op(built->join, ANVIL_OP_PHI) == 1,
              "the first value merges, the second, crossing it, is loaded again", arch);
        break;
    case SHAPE_TWO_ABOVE:
    case SHAPE_THREE_WAY:
    case SHAPE_DISJOINT:
        check(!linked(built->load) && count_op(built->join, ANVIL_OP_PHI) == 1, "a merge paying one copy is made", arch);
        break;
    case SHAPE_CONSTANTS:
    case SHAPE_SWAP_CRITICAL:
    case SHAPE_CRITICAL_COPY:
    case SHAPE_PRE_CONST:
        check(linked(built->load) && (!built->other || linked(built->other)) && count_op(built->join, ANVIL_OP_PHI) == 0,
              "a merge that runs no fewer instructions than the loads is not made", arch);
        break;
    case SHAPE_FILL_MERGE: {
        const anvil_instr_t *phi = built->join->first;
        bool filled = false;
        for (size_t operand = 0; phi && phi->op == ANVIL_OP_PHI && operand < phi->num_operands; operand++)
            filled |= phi->operands[operand]->kind == ANVIL_VAL_CONST_INT && phi->operands[operand]->data.u == 0xababababababababull;
        check(!linked(built->load) && filled, "the fill's bytes merge", arch);
        break;
    }
    case SHAPE_FILL_VOLATILE:
    case SHAPE_FILL_VARIABLE:
    case SHAPE_FILL_PARTIAL:
    case SHAPE_FILL_FLOAT: {
        bool filled = false;
        for (const anvil_block_t *block = built->func->blocks; block; block = block->next)
            for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
                for (size_t operand = 0; instr->op == ANVIL_OP_PHI && operand < instr->num_operands; operand++) {
                    const anvil_value_t *incoming = instr->operands[operand];
                    filled |= incoming->kind == ANVIL_VAL_CONST_FLOAT ||
                              (incoming->kind == ANVIL_VAL_CONST_INT && (incoming->data.u & 0xffffu) == 0xababu);
                }
        check(!filled && count_op(built->left, ANVIL_OP_MEM_FILL) == 1, "a fill the rule does not cover gives no value", arch);
        break;
    }
    case SHAPE_IRREDUCIBLE: {
        size_t phis = 0;
        for (const anvil_block_t *block = built->func->blocks; block; block = block->next)
            phis += count_op(block, ANVIL_OP_PHI);
        const anvil_value_t *value = returned(built);
        const anvil_instr_t *cut = value && value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
        check(!linked(built->load) && phis == 0 && cut && cut->operands[0] == anvil_func_get_param(built->func, 3),
              "the PHIs of the cycle are all the one stored value", arch);
        break;
    }
    default:
        break;
    }
}

static anvil_pass_result_t run(shape_t shape, anvil_func_t *func)
{
    return shape == SHAPE_NARROW_ADJACENT ? anvil_pass_store_load_prop(func) : anvil_pass_load_elim(func);
}

static void test_shape(anvil_arch_t arch, shape_t shape)
{
    built_t built;
    build(arch, shape, &built);
    char error[256] = { 0 };
    check(anvil_func_verify(built.func, error, sizeof(error)), "the input is valid", arch);
    anvil_pass_result_t status = run(shape, built.func);
    bool kept = shape == SHAPE_CRITICAL || shape == SHAPE_TRAP_BEFORE || shape == SHAPE_EXIT_BEFORE || shape == SHAPE_ADDRESS_LATE || shape == SHAPE_LOOP_CLOBBER ||
                shape == SHAPE_LOOP_STORE || shape == SHAPE_LOOP_PRE || shape == SHAPE_FILL_FLOAT || shape == SHAPE_CONSTANTS ||
                shape == SHAPE_SWAP_CRITICAL || shape == SHAPE_CRITICAL_COPY || shape == SHAPE_PRE_CONST;
    check(status == (kept ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_CHANGED), "the pass reports its change", arch);
    bool valid = anvil_func_verify(built.func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "shape %d: %s\n", (int)shape, error);
    check(valid, "the result is valid", arch);
    expect(arch, shape, &built);
    check(run(shape, built.func) == ANVIL_PASS_RUN_UNCHANGED, "a second run changes nothing", arch);

    char *output = NULL;
    size_t length = 0;
    check(anvil_module_codegen(built.module, &output, &length) == ANVIL_OK && output && length, "the result prints", arch);
    free(output);
    anvil_module_destroy(built.module);
    anvil_ctx_destroy(built.ctx);
}

/* Every allocation the pass makes may fail: it then reports an error and
 * leaves valid IR; past them it completes as without failures. */
static void test_allocation_failures(anvil_arch_t arch, shape_t shape)
{
    for (size_t allowance = 0;; allowance++) {
        built_t built;
        build(arch, shape, &built);
        anvil_test_fail_alloc_after(built.ctx, allowance);
        anvil_pass_result_t status = run(shape, built.func);
        anvil_test_disable_alloc_fail(built.ctx);
        anvil_ctx_clear_error(built.ctx);
        char error[256] = { 0 };
        check(anvil_func_verify(built.func, error, sizeof(error)), "valid IR after an allocation failure", arch);
        bool done = status != ANVIL_PASS_RUN_ERROR;
        if (done)
            expect(arch, shape, &built);
        anvil_module_destroy(built.module);
        anvil_ctx_destroy(built.ctx);
        if (done || allowance > 64) {
            check(done, "the pass completes once allocations succeed", arch);
            break;
        }
    }
}

int main(void)
{
    static const anvil_arch_t archs[] = {
        ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
        ANVIL_ARCH_PPC64LE, ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH,
    };
    for (size_t index = 0; index < sizeof(archs) / sizeof(archs[0]); index++) {
        for (int shape = 0; shape < SHAPE_COUNT; shape++)
            test_shape(archs[index], (shape_t)shape);
        test_allocation_failures(archs[index], SHAPE_PRE_CALL);
        test_allocation_failures(archs[index], SHAPE_NARROW_VALUE);
        test_allocation_failures(archs[index], SHAPE_NARROW_ADJACENT);
        test_allocation_failures(archs[index], SHAPE_NARROW_MERGE);
        test_allocation_failures(archs[index], SHAPE_DEEP);
        test_allocation_failures(archs[index], SHAPE_SWITCH_DUP);
        test_allocation_failures(archs[index], SHAPE_IRREDUCIBLE);
        test_allocation_failures(archs[index], SHAPE_WIDE_LOAD);
        test_allocation_failures(archs[index], SHAPE_FILL_MERGE);
        test_allocation_failures(archs[index], SHAPE_FILL_VARIABLE);
        test_allocation_failures(archs[index], SHAPE_PRE_CONST);
    }
    if (failures) {
        fprintf(stderr, "load merge regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("load merge regression tests passed\n");
    return 0;
}
