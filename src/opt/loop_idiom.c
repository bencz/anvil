/*
 * Loop idiom recognition.
 *
 * A counted loop (anvil_opt_counted_loop) whose body only stores, each
 * pass, one element of a stream advancing by the element's size, the same
 * bytes every time (a fill) or an element it loads from another such
 * stream (a copy), does what block memory operations do in one step:
 *
 *     for (i = 0; i < n; i++) a[i] = 0;       mem_fill a, 0, (n > 0 ? n : 0) * 4
 *     while (n--) *d++ = *s++;                mem_copy d, s, n
 *
 * The operations go where the preheader ends, each at the lowest address
 * its stream reaches, for the trip count times the element's size; the
 * induction variables enter the header with their final values, which
 * leaves the loop at once, so the body goes.
 *
 * A stream is a pointer induction variable (at a constant offset), or a
 * GEP of an invariant base whose one variable index is an integer
 * induction variable, extended or not; the extension must see the index's
 * values in order (a no-wrap step of the extension's signedness, or the
 * loop test of that signedness bounding the index), so its addresses
 * follow each other.  Different stores and their sources must lie in
 * different objects (anvil_memory_alias).  A copy whose source is the
 * destination's object at a known distance copies forward from above (or
 * backward from below) the destination: each element is read before the
 * store that could reach it, which is a move; the other way round it
 * repeats a pattern and stays a loop.  Volatile accesses stay, and so do
 * the loops of a function that disables the idioms
 * (anvil_func_set_loop_idioms).
 */
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "loop_utils.h"
#include "opt_utils.h"

enum {
    IDIOM_STORE_LIMIT = 4,
    /* In-loop instructions computing one address from its induction variable. */
    IDIOM_ADDRESS_DEPTH = 6,
    /* Per store: the size, the operation, and per address the last pass
     * (a compare, its extension and a subtraction), the variable there and
     * the address's instructions. */
    IDIOM_MADE_PER_STORE = 2 + 2 * (3 + ANVIL_OPT_LOOP_MADE_LIMIT + IDIOM_ADDRESS_DEPTH),
    /* The trip count and its pointer-wide copy, the stores, the variables' final values. */
    IDIOM_MADE_LIMIT = ANVIL_OPT_LOOP_MADE_LIMIT + 1 + IDIOM_STORE_LIMIT * IDIOM_MADE_PER_STORE + ANVIL_OPT_LOOP_IV_LIMIT * ANVIL_OPT_LOOP_MADE_LIMIT,
};

/* Where an access is at every pass: `offset` bytes from `root`, plus
 * `index` (NULL for a pointer stream) times its scale.  Two streams of one
 * root and one index are apart by their offsets. */
typedef struct {
    anvil_value_t *address;     /* in the loop */
    anvil_value_t *origin;      /* in its object at every pass: the pointer's start, or the GEP's base */
    size_t iv;
    int64_t stride;             /* bytes per pass */
    const anvil_value_t *root, *index;
    int64_t offset;
} idiom_stream_t;

typedef struct {
    anvil_instr_t *store, *load;    /* load: a copy's, NULL for a fill */
    idiom_stream_t to, from;
    anvil_value_t *byte;            /* a fill's variable byte, NULL for `constant` */
    uint8_t constant;
    anvil_op_t op;
} idiom_t;

typedef struct {
    anvil_ctx_t *ctx;
    const anvil_opt_cfg_t *cfg;
    const anvil_loop_analysis_t *loops;
    const anvil_def_use_t *uses;
    size_t loop;
    anvil_opt_counted_loop_t counted;
    idiom_t idioms[IDIOM_STORE_LIMIT];
    size_t count;
} idiom_plan_t;

static bool inside(const idiom_plan_t *plan, const anvil_value_t *value)
{
    return anvil_opt_in_loop(plan->cfg, plan->loops, plan->loop, value);
}

/* Whether the GEP's index `variable` (an integer induction variable, its
 * value extended by `extension` or, narrower than a pointer, by the GEP)
 * takes consecutive values: no extension, or no pass crossing the point
 * where the extension's signedness wraps. */
static bool consecutive(const idiom_plan_t *plan, size_t iv, anvil_op_t extension)
{
    const anvil_opt_loop_iv_t *variable = &plan->counted.ivs[iv];
    anvil_type_t *type = variable->phi->result->type;
    if (extension == ANVIL_OP_NOP && type->size >= plan->ctx->data_layout.pointer.size)
        return true;
    bool is_signed = extension == ANVIL_OP_NOP ? type->is_signed : extension == ANVIL_OP_SEXT;
    if (variable->step->no_wrap && type->is_signed == is_signed)
        return true;
    /* The test bounds the variable on the side it steps toward. */
    anvil_op_t stay = plan->counted.stay;
    bool up = variable->amount == 1;
    if (plan->counted.tested != iv || (!up && variable->amount != -1))
        return false;
    if (is_signed)
        return up ? stay == ANVIL_OP_CMP_LT || stay == ANVIL_OP_CMP_LE : stay == ANVIL_OP_CMP_GT || stay == ANVIL_OP_CMP_GE;
    return up ? stay == ANVIL_OP_CMP_ULT || stay == ANVIL_OP_CMP_ULE : stay == ANVIL_OP_CMP_UGT || stay == ANVIL_OP_CMP_UGE;
}

/* Whether `value` is computed from induction variable `phi` (and
 * invariants) by at most `*budget` pure instructions in the loop. */
static bool computed_from(const idiom_plan_t *plan, const anvil_value_t *value, const anvil_value_t *phi, size_t *budget)
{
    if (value == phi || !inside(plan, value))
        return true;
    const anvil_instr_t *instr = value->data.instr;
    if (!*budget || instr->op == ANVIL_OP_PHI || !anvil_opt_pure(instr))
        return false;
    --*budget;
    for (size_t index = 0; index < instr->num_operands; index++)
        if (!computed_from(plan, instr->operands[index], phi, budget))
            return false;
    return true;
}

static bool stream_of(const idiom_plan_t *plan, anvil_value_t *address, idiom_stream_t *stream)
{
    *stream = (idiom_stream_t){ .address = address };
    const anvil_opt_counted_loop_t *counted = &plan->counted;
    const anvil_value_t *root;
    int64_t offset;
    if (anvil_memory_offset(address, &root, &offset)) {
        for (size_t iv = 0; iv < counted->iv_count; iv++) {
            const anvil_opt_loop_iv_t *pointer = &counted->ivs[iv];
            int64_t start_offset;
            size_t budget = IDIOM_ADDRESS_DEPTH;
            if (!pointer->element || root != pointer->phi->result)
                continue;
            if (!computed_from(plan, address, root, &budget))
                return false;
            if (!anvil_memory_offset(pointer->start, &stream->root, &start_offset) || !anvil_gep_accumulate_offset(&start_offset, offset))
                return false;
            stream->iv = iv;
            stream->origin = pointer->start;
            stream->stride = pointer->bytes;
            stream->offset = start_offset;
            return true;
        }
    }

    anvil_instr_t *gep = address->kind == ANVIL_VAL_INSTR ? address->data.instr : NULL;
    int64_t gep_offset = 0;
    size_t scale;
    if (!gep || !inside(plan, address) || !anvil_memory_variable_index(gep, &gep_offset, &stream->index, &scale) || inside(plan, gep->operands[0]))
        return false;
    const anvil_value_t *variable = stream->index;
    anvil_op_t extension = ANVIL_OP_NOP;
    if (inside(plan, variable) && (variable->data.instr->op == ANVIL_OP_SEXT || variable->data.instr->op == ANVIL_OP_ZEXT)) {
        if (variable->type->size < plan->ctx->data_layout.pointer.size)
            return false;
        extension = variable->data.instr->op;
        variable = variable->data.instr->operands[0];
    }
    for (size_t iv = 0; iv < counted->iv_count; iv++) {
        const anvil_opt_loop_iv_t *integer = &counted->ivs[iv];
        int64_t amount = integer->amount < 0 ? -integer->amount : integer->amount;
        size_t budget = IDIOM_ADDRESS_DEPTH;
        if (integer->element || integer->phi->result != variable)
            continue;
        if (!computed_from(plan, address, variable, &budget) || !consecutive(plan, iv, extension) || scale > (size_t)(INT64_MAX / amount) ||
            !anvil_memory_offset(gep->operands[0], &stream->root, &stream->offset) || !anvil_gep_accumulate_offset(&stream->offset, gep_offset))
            return false;
        stream->iv = iv;
        stream->origin = gep->operands[0];
        stream->stride = integer->amount * (int64_t)scale;
        return true;
    }
    return false;
}

/* The byte each of the stored value's bytes holds: an invariant 8-bit
 * integer (*byte), or a constant integer, null pointer or +0.0 whose
 * bytes all hold *constant. */
static bool fill_byte(const idiom_plan_t *plan, anvil_value_t *value, anvil_value_t **byte, uint8_t *constant)
{
    anvil_type_t *type = value->type;
    if (inside(plan, value))
        return false;
    if (type->kind == ANVIL_TYPE_I8 || type->kind == ANVIL_TYPE_U8) {
        *byte = value;
        return true;
    }
    uint64_t bits;
    if (value->kind == ANVIL_VAL_CONST_NULL && type->kind == ANVIL_TYPE_PTR)
        bits = 0;
    else if (value->kind == ANVIL_VAL_CONST_FLOAT && (type->kind == ANVIL_TYPE_F32 || type->kind == ANVIL_TYPE_F64)) {
        /* +0.0 has no bit set in IEEE 754 and in hexadecimal floating point; the constant's image is in the target's
         * format (an HFP short value below binary32's range is not binary32's zero). */
        if (anvil_fp_format_bits(anvil_ctx_constant_fp_format(value->owner_ctx), value->data.f, type->size) != 0)
            return false;
        bits = 0;
    } else if (value->kind == ANVIL_VAL_CONST_INT && anvil_type_is_integer(type) && type->kind != ANVIL_TYPE_I1 && type->size <= sizeof(uint64_t))
        bits = anvil_const_int_bits(value);
    else
        return false;
    *constant = (uint8_t)bits;
    return anvil_opt_replicated_byte(*constant, (unsigned)type->size) == bits;
}

/* Whether `type` is stored whole, every bit of its size: integers but
 * i1, pointers, f32 and f64. */
static bool whole_element(anvil_type_t *type)
{
    if (type->kind == ANVIL_TYPE_PTR || type->kind == ANVIL_TYPE_F32 || type->kind == ANVIL_TYPE_F64)
        return true;
    return anvil_type_is_integer(type) && type->kind != ANVIL_TYPE_I1 && anvil_type_bit_width(type) == 8 * type->size;
}

/* Whether the streams access different objects: an access through an
 * address derived from a pointer reaches the pointer's object (its
 * provenance, doc/IR.md), and with unknown sizes the answer is NO only for
 * different objects. */
static bool apart(const idiom_stream_t *a, const idiom_stream_t *b)
{
    return anvil_memory_alias(a->origin, ANVIL_MEMORY_SIZE_UNKNOWN, b->origin, ANVIL_MEMORY_SIZE_UNKNOWN) == ANVIL_ALIAS_NO;
}

/* A copy's operation: COPY for different objects (or a read-only source),
 * MOVE where the source leads the destination by a known distance or is
 * the destination (each element onto itself: C's memcpy takes no
 * overlapping bytes at all), NOP for a pattern or an unknown one. */
static anvil_op_t copy_operation(const idiom_t *idiom)
{
    const idiom_stream_t *to = &idiom->to, *from = &idiom->from;
    if (apart(to, from) || anvil_memory_read_only(from->origin))
        return ANVIL_OP_MEM_COPY;
    if (to->root != from->root || to->index != from->index)
        return ANVIL_OP_NOP;
    if (to->offset == from->offset)
        return ANVIL_OP_MEM_MOVE;
    return (to->offset < from->offset) == (to->stride > 0) ? ANVIL_OP_MEM_MOVE : ANVIL_OP_NOP;
}

static bool independent(const idiom_t *a, const idiom_t *b)
{
    if (!apart(&a->to, &b->to))
        return false;
    if (a->load && !apart(&a->from, &b->to) && !anvil_memory_read_only(a->from.origin))
        return false;
    return !b->load || apart(&b->from, &a->to) || anvil_memory_read_only(b->from.origin);
}

static bool recognize(idiom_plan_t *plan)
{
    anvil_opt_counted_loop_t *counted = &plan->counted;
    if (!anvil_opt_counted_loop(plan->cfg, plan->loops, plan->loop, counted) || counted->iv_count != counted->phi_count)
        return false;
    plan->count = 0;
    for (anvil_instr_t *instr = counted->body->first; instr != counted->body->last; instr = instr->next) {
        if (instr->op == ANVIL_OP_LOAD) {
            /* A copy's source, checked with its store. */
            if (instr->memory_access.is_volatile || anvil_def_use_count(plan->uses, instr->result) != 1)
                return false;
            continue;
        }
        if (instr->op != ANVIL_OP_STORE) {
            if (!anvil_opt_pure(instr))
                return false;
            continue;
        }
        anvil_value_t *value = instr->operands[0];
        if (plan->count == IDIOM_STORE_LIMIT || instr->memory_access.is_volatile || !whole_element(value->type))
            return false;
        idiom_t *idiom = &plan->idioms[plan->count++];
        *idiom = (idiom_t){ .store = instr, .op = ANVIL_OP_MEM_FILL };
        if (!stream_of(plan, instr->operands[1], &idiom->to) || (uint64_t)(idiom->to.stride < 0 ? -idiom->to.stride : idiom->to.stride) != value->type->size)
            return false;
        anvil_instr_t *load = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
        if (load && load->op == ANVIL_OP_LOAD && load->parent == counted->body) {
            idiom->load = load;
            if (!stream_of(plan, load->operands[0], &idiom->from) || idiom->from.stride != idiom->to.stride ||
                (idiom->op = copy_operation(idiom)) == ANVIL_OP_NOP)
                return false;
        } else if (!fill_byte(plan, value, &idiom->byte, &idiom->constant)) {
            return false;
        }
    }
    /* Every load is the source of a copy. */
    size_t loads = 0;
    for (anvil_instr_t *instr = counted->body->first; instr != counted->body->last; instr = instr->next)
        loads += instr->op == ANVIL_OP_LOAD;
    for (size_t index = 0; index < plan->count; index++)
        loads -= plan->idioms[index].load != NULL;
    if (!plan->count || loads)
        return false;
    for (size_t first = 0; first < plan->count; first++)
        for (size_t second = first + 1; second < plan->count; second++)
            if (!independent(&plan->idioms[first], &plan->idioms[second]))
                return false;
    return true;
}

typedef struct {
    const idiom_plan_t *plan;
    const anvil_value_t *phi;
    anvil_value_t *at;
    anvil_instr_t **made;
    size_t *count;
} evaluation_t;

static anvil_value_t *evaluate(evaluation_t *evaluation, anvil_value_t *value);

static anvil_value_t *evaluate_operand(void *state, anvil_value_t *value)
{
    return evaluate(state, value);
}

/* `value`, computed in the loop from induction variable `phi`
 * (computed_from), with `at` in place of the variable: copies of the
 * instructions on the way appended to `made`. */
static anvil_value_t *evaluate(evaluation_t *evaluation, anvil_value_t *value)
{
    if (value == evaluation->phi)
        return evaluation->at;
    if (!inside(evaluation->plan, value))
        return value;
    anvil_instr_t *copy = anvil_opt_clone_instr(evaluation->plan->ctx, value->data.instr, evaluate_operand, NULL, evaluation);
    if (!copy)
        return NULL;
    /* The last pass's address is computed for a loop that never runs as well, where a step the loop does not
     * wrap may. */
    copy->no_wrap = false;
    evaluation->made[(*evaluation->count)++] = copy;
    return copy->result;
}

/* The lowest address `stream` reaches: at the first pass going up, at the
 * last (`trips` - 1) going down.  A loop that never runs gives the first
 * pass's (trips - (trips != 0)): the operation then copies or fills nothing,
 * but C's routines take only addresses of the objects even for no bytes. */
static anvil_value_t *lowest_address(const idiom_plan_t *plan, const idiom_stream_t *stream, anvil_value_t *trips, anvil_instr_t **made, size_t *count)
{
    const anvil_opt_loop_iv_t *iv = &plan->counted.ivs[stream->iv];
    anvil_value_t *at = iv->start;
    if (stream->stride < 0) {
        anvil_ctx_t *ctx = plan->ctx;
        anvil_instr_t *runs = anvil_opt_make_binary(ctx, ANVIL_OP_CMP_NE, anvil_type_i1(ctx), trips, anvil_opt_make_const_int(ctx, trips->type, 0), "idiom.runs");
        anvil_instr_t *step = runs ? anvil_opt_make_instr(ctx, ANVIL_OP_ZEXT, trips->type, runs->result, NULL, "idiom.step") : NULL;
        anvil_instr_t *last = step ? anvil_opt_make_binary(ctx, ANVIL_OP_SUB, trips->type, trips, step->result, "idiom") : NULL;
        if (!last)
            return NULL;
        made[(*count)++] = runs;
        made[(*count)++] = step;
        made[(*count)++] = last;
        if (!(at = anvil_opt_iv_after(plan->ctx, iv, last->result, made, count)))
            return NULL;
    }
    /* A global takes no bitcast: its address does. */
    if (at->kind == ANVIL_VAL_GLOBAL && !(at = anvil_const_ptr_cast(anvil_const_symbol_addr(at), iv->phi->result->type)))
        return NULL;
    evaluation_t evaluation = { .plan = plan, .phi = iv->phi->result, .at = at, .made = made, .count = count };
    return evaluate(&evaluation, stream->address);
}

static size_t access_alignment(const anvil_instr_t *access, const anvil_type_t *type)
{
    return access->memory_access.alignment ? access->memory_access.alignment : type->align;
}

/* The operations where the preheader ends, then the loop's variables
 * enter with their final values and the header leaves at once.  Every
 * instruction is made before the function changes. */
static bool rewrite(idiom_plan_t *plan, anvil_func_t *func)
{
    anvil_ctx_t *ctx = plan->ctx;
    anvil_opt_counted_loop_t *counted = &plan->counted;
    anvil_instr_t *made[IDIOM_MADE_LIMIT];
    anvil_value_t *finals[ANVIL_OPT_LOOP_IV_LIMIT];
    size_t count = 0;
    anvil_type_t *size_type = anvil_address_integer(ctx, false);
    anvil_value_t *trips = anvil_opt_counted_trips(ctx, counted, made, &count);
    anvil_value_t *passes = trips ? anvil_opt_unsigned_as(ctx, trips, size_type, made, &count) : NULL;
    if (!passes)
        return false;
    for (size_t index = 0; index < plan->count; index++) {
        idiom_t *idiom = &plan->idioms[index];
        anvil_type_t *element = idiom->store->operands[0]->type;
        anvil_value_t *size = passes;
        if (element->size != 1) {
            anvil_instr_t *bytes = anvil_opt_make_binary(ctx, ANVIL_OP_MUL, size_type, passes, anvil_opt_make_const_int(ctx, size_type, (int64_t)element->size),
                                                         "idiom.size");
            if (!bytes)
                return false;
            made[count++] = bytes;
            size = bytes->result;
        }
        anvil_value_t *to = lowest_address(plan, &idiom->to, trips, made, &count);
        anvil_value_t *from = idiom->load ? lowest_address(plan, &idiom->from, trips, made, &count)
                                          : idiom->byte ? idiom->byte : anvil_const_u8(ctx, idiom->constant);
        anvil_instr_t *operation = to && from ? anvil_instr_create(ctx, idiom->op, ctx->type_void, NULL) : NULL;
        if (!operation || !anvil_instr_add_operand(operation, to) || !anvil_instr_add_operand(operation, from) || !anvil_instr_add_operand(operation, size))
            return false;
        operation->memory_access.alignment = access_alignment(idiom->store, element);
        operation->source_alignment = idiom->load ? access_alignment(idiom->load, element) : 0;
        operation->loc = idiom->store->loc;
        made[count++] = operation;
    }
    for (size_t index = 0; index < counted->iv_count; index++)
        if (!(finals[index] = anvil_opt_iv_after(ctx, &counted->ivs[index], trips, made, &count)))
            return false;

    anvil_instr_t *exit_branch = counted->preheader->last;
    for (size_t index = 0; index < count; index++)
        anvil_opt_insert_before(exit_branch, made[index]);
    for (size_t index = 0; index < counted->iv_count; index++) {
        anvil_instr_t *phi = counted->ivs[index].phi;
        anvil_opt_phi_remove_incoming(phi, counted->body);
        phi->operands[0] = finals[index];
    }
    anvil_opt_make_jump(counted->header->last, counted->exit);
    anvil_func_unlink_block(func, counted->body);
    anvil_func_invalidate_cfg(func);
    return true;
}

anvil_pass_result_t anvil_pass_loop_idiom(anvil_func_t *func)
{
    if (!func || !func->parent)
        return ANVIL_PASS_RUN_ERROR;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (func->is_declaration || !func->blocks || !func->loop_idioms)
        return ANVIL_PASS_RUN_UNCHANGED;

    anvil_pass_result_t result = ANVIL_PASS_RUN_UNCHANGED;
    for (;;) {
        anvil_opt_cfg_t cfg;
        anvil_loop_analysis_t loops;
        anvil_def_use_t uses;
        if (!anvil_opt_cfg_build(func, &cfg))
            return ANVIL_PASS_RUN_ERROR;
        if (!anvil_loop_analysis_build(&cfg, &loops)) {
            anvil_opt_cfg_destroy(&cfg);
            return ANVIL_PASS_RUN_ERROR;
        }
        if (!anvil_def_use_build(func, &uses)) {
            anvil_loop_analysis_destroy(&loops);
            anvil_opt_cfg_destroy(&cfg);
            return ANVIL_PASS_RUN_ERROR;
        }
        bool rewritten = false, failed = false;
        for (size_t loop = 0; loop < loops.count && !rewritten && !failed; loop++) {
            idiom_plan_t plan = { .ctx = ctx, .cfg = &cfg, .loops = &loops, .uses = &uses, .loop = loop };
            if (!recognize(&plan))
                continue;
            failed = !rewrite(&plan, func);
            rewritten = !failed;
        }
        anvil_def_use_destroy(&uses);
        anvil_loop_analysis_destroy(&loops);
        anvil_opt_cfg_destroy(&cfg);
        if (failed)
            return ANVIL_PASS_RUN_ERROR;
        if (!rewritten)
            return result;
        result = ANVIL_PASS_RUN_CHANGED;
    }
}
