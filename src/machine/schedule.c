/*
 * ANVIL - Instruction scheduling of MachineIR, before register allocation
 * and after it.
 *
 * Each block's instructions between barriers form regions; a region's
 * dependence graph (values or, once allocated, physical registers and
 * spill slots; memory; condition flags) feeds a list
 * scheduler that simulates the CPU model's in-order issue: the source
 * order's next instruction unless another one issues sooner, the critical
 * path deciding between those.  Instructions glued together (a fold of the
 * printer) move as one node.
 */

#include "machine_internal.h"
#include "anvil/anvil_internal.h"

#include <stdlib.h>
#include <string.h>

/* Regions longer than this are scheduled in pieces of this size. */
enum { SCHED_REGION_LIMIT = 256 };
/* Units of one kind the simulation tracks (models name at most this). */
enum { SCHED_MAX_UNITS = 8 };

anvil_sched_class_t anvil_mir_sched_class(const anvil_mir_func_t *func, size_t index)
{
    if (!func || index >= func->num_instrs)
        return ANVIL_SCHED_ALU;
    const anvil_mir_instr_t *instr = &func->instrs[index];
    bool fp = instr->def != ANVIL_MIR_NO_VREG && instr->def < func->num_vregs && func->vregs[instr->def].reg_class != ANVIL_MIR_REG_GPR;
    switch (instr->op) {
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
    case ANVIL_MIR_OP_SPILL_LOAD:
    case ANVIL_MIR_OP_ATOMIC:
    case ANVIL_MIR_OP_DECIMAL:
        return ANVIL_SCHED_LOAD;
    case ANVIL_MIR_OP_STORE:
    case ANVIL_MIR_OP_CALL_STACK_ARG:
    case ANVIL_MIR_OP_SPILL_STORE:
        return ANVIL_SCHED_STORE;
    case ANVIL_MIR_OP_BR:
    case ANVIL_MIR_OP_BR_COND:
    case ANVIL_MIR_OP_RET:
    case ANVIL_MIR_OP_CALL:
        return ANVIL_SCHED_BRANCH;
    case ANVIL_MIR_OP_MOV:
        /* A constant the target calls expensive is loaded or built in
         * several steps (anvil_mir_func_set_recompute_costs). */
        if (instr->has_imm && !instr->symbol && instr->def < func->num_vregs && func->expensive_constant &&
            func->expensive_constant(func->expensive_user, func->vregs[instr->def].reg_class, func->vregs[instr->def].size_bits, instr->imm))
            return ANVIL_SCHED_LOAD;
        return fp ? ANVIL_SCHED_FP_ADD : ANVIL_SCHED_ALU;
    case ANVIL_MIR_OP_MUL:
        return fp ? ANVIL_SCHED_FP_MUL : ANVIL_SCHED_MUL;
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
        return fp ? ANVIL_SCHED_FP_DIV : ANVIL_SCHED_DIV;
    case ANVIL_MIR_OP_FDIV:
        return ANVIL_SCHED_FP_DIV;
    case ANVIL_MIR_OP_FCMP:
    case ANVIL_MIR_OP_FABS:
    case ANVIL_MIR_OP_SITOFP:
    case ANVIL_MIR_OP_UITOFP:
    case ANVIL_MIR_OP_FPTOSI:
    case ANVIL_MIR_OP_FPTOUI:
    case ANVIL_MIR_OP_FPEXT:
    case ANVIL_MIR_OP_FPTRUNC:
        return ANVIL_SCHED_FP_ADD;
    case ANVIL_MIR_OP_SCALAR:
        switch (instr->ir_op) {
        case ANVIL_OP_FMA:
            return ANVIL_SCHED_FP_MUL;
        case ANVIL_OP_FSQRT:
            return ANVIL_SCHED_FP_DIV;
        case ANVIL_OP_UMULH:
        case ANVIL_OP_SMULH:
            return ANVIL_SCHED_MUL;
        default:
            return fp ? ANVIL_SCHED_FP_ADD : ANVIL_SCHED_ALU;
        }
    case ANVIL_MIR_OP_VECTOR:
        /* Lane multiplies, integer ones too, take the vector multiplier. */
        switch (instr->ir_op) {
        case ANVIL_OP_FMUL:
        case ANVIL_OP_MUL:
        case ANVIL_OP_FMA:
            return ANVIL_SCHED_FP_MUL;
        case ANVIL_OP_FDIV:
        case ANVIL_OP_FSQRT:
            return ANVIL_SCHED_FP_DIV;
        default:
            return anvil_op_has(instr->ir_op, ANVIL_OPF_FP_ENV) ? ANVIL_SCHED_FP_ADD : ANVIL_SCHED_VECTOR;
        }
    case ANVIL_MIR_OP_COPY:
        return ANVIL_SCHED_ALU;
    default:
        return fp ? ANVIL_SCHED_FP_ADD : ANVIL_SCHED_ALU;
    }
}

static bool sched_writes_memory(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_STORE || op == ANVIL_MIR_OP_CALL_STACK_ARG || op == ANVIL_MIR_OP_SPILL_STORE;
}

static bool sched_reads_memory(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_LOAD || op == ANVIL_MIR_OP_INCOMING_STACK_ARG || op == ANVIL_MIR_OP_SPILL_LOAD;
}

static bool sched_spill(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_SPILL_LOAD || op == ANVIL_MIR_OP_SPILL_STORE;
}

static bool sched_fixed_vreg(const anvil_mir_func_t *func, anvil_mir_vreg_t vreg)
{
    return vreg < func->num_vregs && func->vregs[vreg].has_fixed_reg;
}

/* After allocation, whether a value holds no register the printer writes
 * only where an instruction declares it: spilled, unassigned or outside
 * the target's declared registers (registerless values hold none). */
static bool sched_undeclared(const anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target, anvil_mir_vreg_t vreg)
{
    if (vreg >= func->num_vregs || func->vregs[vreg].registerless)
        return false;
    size_t key = anvil_mir_assigned_register(func, vreg);
    if (key == SIZE_MAX)
        return true;
    return !((target->declared[anvil_mir_register_key_class(key)] >> anvil_mir_register_key_reg(key)) & 1);
}

static bool sched_pinned(const anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target, bool allocated, anvil_mir_vreg_t vreg)
{
    return allocated ? sched_undeclared(func, target, vreg) : sched_fixed_vreg(func, vreg);
}

/* An instruction nothing moves across: control flow, calls and their ABI
 * pseudos, incoming stack arguments (read through whatever addresses the
 * incoming area, which may hold it only on entry), atomics, stack and
 * cursor changes, decimal sequences, anything that clobbers registers or
 * forms a value in a register of its own.
 * Before allocation also copies (where they stand decides which values
 * the allocator can join), spill code, scratch registers and whatever
 * reads or writes a fixed register (moving it would stretch that
 * register's life across instructions whose temporaries the printer
 * chooses later); after it, whatever reads or writes a value in an
 * undeclared register. */
static bool sched_barrier(const anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target, bool allocated, const anvil_mir_instr_t *instr)
{
    bool moves = allocated && (instr->op == ANVIL_MIR_OP_COPY || sched_spill(instr->op));
    switch (moves ? ANVIL_MIR_OP_INVALID : instr->op) {
    case ANVIL_MIR_OP_CALL:
    case ANVIL_MIR_OP_CALL_RESULT:
    case ANVIL_MIR_OP_CALL_STACK_ARG:
    case ANVIL_MIR_OP_RET:
    case ANVIL_MIR_OP_RET_VALUE_PART:
    case ANVIL_MIR_OP_BR:
    case ANVIL_MIR_OP_BR_COND:
    case ANVIL_MIR_OP_VA_START:
    case ANVIL_MIR_OP_ATOMIC:
    case ANVIL_MIR_OP_DYN_ALLOCA:
    case ANVIL_MIR_OP_STACK_SAVE:
    case ANVIL_MIR_OP_STACK_RESTORE:
    case ANVIL_MIR_OP_KEEPALIVE:
    case ANVIL_MIR_OP_DECIMAL:
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
    case ANVIL_MIR_OP_SPILL_LOAD:
    case ANVIL_MIR_OP_SPILL_STORE:
    case ANVIL_MIR_OP_COPY:
        return true;
    default:
        break;
    }
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++) {
        if (instr->clobbers[reg_class] || (!allocated && instr->scratch[reg_class]))
            return true;
    }
    if (instr->has_result_reg || instr->has_operand_reg || (instr->def != ANVIL_MIR_NO_VREG && sched_pinned(func, target, allocated, instr->def)))
        return true;
    for (size_t use = 0; use < instr->num_uses; use++) {
        if (sched_pinned(func, target, allocated, instr->uses[use]))
            return true;
    }
    return false;
}

/* Spill slots are the allocator's own: no other access reaches one, and
 * two slots never overlap. */
static bool sched_disjoint(const anvil_mir_func_t *func, const anvil_mir_instr_t *a, const anvil_mir_instr_t *b)
{
    if (sched_spill(a->op) || sched_spill(b->op))
        return !sched_spill(a->op) || !sched_spill(b->op) || a->spill_slot != b->spill_slot;
    return func->memory_disjoint && a->memory_location && b->memory_location && !a->memory_access.is_volatile && !b->memory_access.is_volatile &&
           func->memory_disjoint(a->memory_location, a->memory_bytes, b->memory_location, b->memory_bytes);
}

static bool sched_bit(const uint64_t *bits, anvil_mir_vreg_t vreg)
{
    return (bits[vreg / 64] >> (vreg % 64)) & 1;
}

static void sched_set_bit(uint64_t *bits, anvil_mir_vreg_t vreg, bool on)
{
    if (on)
        bits[vreg / 64] |= UINT64_C(1) << (vreg % 64);
    else
        bits[vreg / 64] &= ~(UINT64_C(1) << (vreg % 64));
}

typedef struct {
    size_t from, to;  /* offsets in the region */
    unsigned latency;
} sched_edge_t;

/* One region's graph and the scratch the scheduler keeps per function. */
typedef struct {
    anvil_mir_func_t *func;
    const anvil_sched_model_t *model;
    const anvil_mir_schedule_target_t *target;
    /* After allocation: the resources are register keys
     * (anvil_mir_register_key) and then values (sched_value), and pressure
     * does not count. */
    bool allocated;
    /* per resource: a vreg, or once allocated a register key or a value */
    size_t *last_def;      /* region offset + 1, 0: none */
    size_t *reader_head;   /* reader list entry + 1 */
    size_t *viewed;        /* the value a vreg defined in the region views + 1 (sched_operand_readers) */
    size_t *view_root;     /* per vreg: the value every definition views + 1; 0 or SIZE_MAX: none */
    uint32_t *remaining;   /* uses by instructions not yet placed */
    bool *live;
    size_t *touched;
    size_t num_touched;
    bool *touched_mark;
    size_t words;
    uint64_t *live_after;  /* past the region's end */
    uint64_t *live_before;
    /* per region instruction (SCHED_REGION_LIMIT) */
    size_t *reader_node, *reader_next;
    size_t num_readers;
    sched_edge_t *edges;
    size_t num_edges, cap_edges;
    size_t *pred_offsets, *preds;   /* CSR by target, edge indexes */
    size_t *succ_offsets, *succs;   /* CSR by source */
    anvil_sched_class_t *classes;
    size_t *node_of;
    size_t *node_first;   /* per node: first member offset; members are consecutive */
    size_t *node_count;
    size_t num_nodes;
    size_t *node_waiting; /* unplaced predecessor edges from other nodes */
    unsigned *height;
    size_t *issue;
    size_t *order;        /* the new order, region offsets */
    size_t *memory;       /* the region's memory accesses */
    size_t *flag_readers;
    bool *done;           /* per node, while listing */
    int limit[ANVIL_MIR_REG_CLASS_COUNT];  /* the peak pressure allowed */
    size_t cap_csr;
    size_t max_uses;      /* the most operands an instruction of the function has */
    size_t *reads, *writes;  /* one instruction's resources (sched_resources) */
} sched_ctx_t;

typedef struct {
    size_t cycle;
    unsigned used;
    size_t unit_free[ANVIL_SCHED_UNIT_COUNT][SCHED_MAX_UNITS];
} sched_sim_t;

static unsigned sched_units(const anvil_sched_model_t *model, anvil_sched_unit_t unit)
{
    unsigned count = model->units[unit];
    return count == 0 ? 1 : count > SCHED_MAX_UNITS ? SCHED_MAX_UNITS : count;
}

static unsigned sched_latency(const sched_ctx_t *ctx, size_t offset)
{
    return ctx->model->timing[ctx->classes[offset]].latency;
}

static bool sched_add_edge(sched_ctx_t *ctx, size_t from, size_t to, unsigned latency)
{
    if (from == to)
        return true;
    if (ctx->num_edges == ctx->cap_edges) {
        size_t cap = ctx->cap_edges ? ctx->cap_edges * 2 : SCHED_REGION_LIMIT;
        sched_edge_t *grown = anvil_mir_realloc(ctx->func, ctx->edges, cap * sizeof(*grown));
        if (!grown)
            return false;
        ctx->edges = grown;
        ctx->cap_edges = cap;
    }
    ctx->edges[ctx->num_edges++] = (sched_edge_t){from, to, latency};
    return true;
}

static void sched_touch(sched_ctx_t *ctx, size_t resource)
{
    if (!ctx->touched_mark[resource]) {
        ctx->touched_mark[resource] = true;
        ctx->touched[ctx->num_touched++] = resource;
    }
}

static void sched_untouch(sched_ctx_t *ctx)
{
    for (size_t t = 0; t < ctx->num_touched; t++) {
        size_t resource = ctx->touched[t];
        ctx->touched_mark[resource] = false;
        ctx->last_def[resource] = 0;
        ctx->reader_head[resource] = 0;
        if (!ctx->allocated) {
            ctx->viewed[resource] = 0;
            ctx->remaining[resource] = 0;
            ctx->live[resource] = false;
        }
    }
    ctx->num_touched = 0;
}

/* Adds register `key` and the register sharing its storage to `list`. */
static void sched_add_storage(const anvil_mir_func_t *func, size_t key, size_t *list, size_t *count)
{
    list[(*count)++] = key;
    size_t alias = anvil_mir_register_alias(func, key);
    if (alias != SIZE_MAX)
        list[(*count)++] = alias;
}

/* After allocation, the resource of value `vreg`, past the register keys. */
static size_t sched_value(anvil_mir_vreg_t vreg)
{
    return ANVIL_MIR_REGISTER_KEYS + (size_t)vreg;
}

/* What instruction `instr` reads and writes (ctx->reads, ctx->writes):
 * its operands and its result before allocation; after it their
 * registers, with every register the instruction destroys (clobbers and
 * printer scratch) written too, and the values themselves (one in no
 * register, an immediate, is still defined before it is read). */
static void sched_resources(sched_ctx_t *ctx, const anvil_mir_instr_t *instr, size_t *num_reads, size_t *num_writes)
{
    const anvil_mir_func_t *func = ctx->func;
    *num_reads = *num_writes = 0;
    bool defines = instr->def != ANVIL_MIR_NO_VREG && instr->def < func->num_vregs;
    if (!ctx->allocated) {
        for (size_t u = 0; u < instr->num_uses; u++) {
            if (instr->uses[u] < func->num_vregs)
                ctx->reads[(*num_reads)++] = instr->uses[u];
        }
        if (defines)
            ctx->writes[(*num_writes)++] = instr->def;
        return;
    }
    for (size_t u = 0; u < instr->num_uses; u++) {
        if (instr->uses[u] >= func->num_vregs)
            continue;
        ctx->reads[(*num_reads)++] = sched_value(instr->uses[u]);
        size_t key = anvil_mir_assigned_register(func, instr->uses[u]);
        if (key != SIZE_MAX)
            sched_add_storage(func, key, ctx->reads, num_reads);
    }
    if (defines)
        ctx->writes[(*num_writes)++] = sched_value(instr->def);
    size_t key = defines ? anvil_mir_assigned_register(func, instr->def) : SIZE_MAX;
    if (key != SIZE_MAX)
        sched_add_storage(func, key, ctx->writes, num_writes);
    uint64_t destroyed[ANVIL_MIR_REG_CLASS_COUNT];
    anvil_mir_instr_destroys(func, instr, destroyed);
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++) {
        for (int reg = 0; reg < ANVIL_MIR_CLASS_REGISTERS; reg++) {
            if ((destroyed[reg_class] >> reg) & 1)
                ctx->writes[(*num_writes)++] = anvil_mir_register_key((anvil_mir_reg_class_t)reg_class, reg);
        }
    }
}

/* An instruction passing one value on, whose result the allocator may
 * give the operand's register. */
static bool sched_view(const anvil_mir_instr_t *instr)
{
    switch (instr->op) {
    case ANVIL_MIR_OP_COPY:
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT:
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_BITCAST:
        return instr->num_uses == 1;
    default:
        return false;
    }
}

/* The value `vreg` views: as defined in the region so far, or else as
 * every definition in the function does (a value carried round a loop). */
static size_t sched_root(const sched_ctx_t *ctx, anvil_mir_vreg_t vreg)
{
    if (vreg >= ctx->func->num_vregs)
        return vreg;
    if (ctx->viewed[vreg])
        return ctx->viewed[vreg] - 1;
    size_t root = ctx->view_root[vreg];
    return root && root != SIZE_MAX ? root - 1 : vreg;
}

/* An instruction stays after every earlier reader of its operands, and
 * of the value it overwrites, a reader of a copy or extension of one
 * (which may share its register) included: its result may then take an
 * operand's register where the operand dies, as an update in place and
 * the copies the allocator joins want, and no value outlives a new
 * reader or a view of it its redefinition. */
static bool sched_operand_readers(sched_ctx_t *ctx, size_t begin, size_t n)
{
    const anvil_mir_func_t *func = ctx->func;
    size_t width = ctx->max_uses;
    /* The value each use reaches through views (reader_node holds them,
     * `width` per instruction). */
    for (size_t at = 0; at < n; at++) {
        const anvil_mir_instr_t *instr = &func->instrs[begin + at];
        for (size_t u = 0; u < instr->num_uses; u++)
            ctx->reader_node[at * width + u] = sched_root(ctx, instr->uses[u]);
        if (instr->def != ANVIL_MIR_NO_VREG && instr->def < func->num_vregs)
            ctx->viewed[instr->def] = (sched_view(instr) ? ctx->reader_node[at * width] : instr->def) + 1;
    }
    for (size_t at = 1; at < n; at++) {
        const anvil_mir_instr_t *instr = &func->instrs[begin + at];
        for (size_t earlier = 0; earlier < at; earlier++) {
            const anvil_mir_instr_t *reader = &func->instrs[begin + earlier];
            bool shares = false;
            for (size_t v = 0; v < reader->num_uses && !shares; v++) {
                size_t root = ctx->reader_node[earlier * width + v];
                shares = instr->def == root;
                for (size_t u = 0; u < instr->num_uses && !shares; u++)
                    shares = ctx->reader_node[at * width + u] == root;
            }
            if (shares && !sched_add_edge(ctx, earlier, at, 0))
                return false;
        }
    }
    return true;
}

/* Whether instruction `index` must stay right before the next one. */
static bool sched_glued(const anvil_mir_schedule_target_t *target, size_t index)
{
    return target->glued && index < target->num_instrs && target->glued[index];
}

/* Groups the region's glued instructions into nodes, a constant (which
 * later passes hoist, merge and fold by where it stands) with the
 * instruction after it. */
static void sched_group(sched_ctx_t *ctx, size_t begin, size_t n)
{
    ctx->num_nodes = 0;
    for (size_t at = 0; at < n; at++) {
        size_t previous = begin + at - 1;
        bool joins = at > 0 && (sched_glued(ctx->target, previous) ||
                                anvil_mir_instr_recomputable(ctx->func, previous));
        if (!joins) {
            ctx->node_first[ctx->num_nodes] = at;
            ctx->node_count[ctx->num_nodes] = 0;
            ctx->num_nodes++;
        }
        ctx->node_of[at] = ctx->num_nodes - 1;
        ctx->node_count[ctx->num_nodes - 1]++;
    }
}

/* A flag writer `w` of the region against the compare at `compare` whose
 * flag readers are `readers` (offsets, `count` of them, the last at
 * `last`, SIZE_MAX when it lies past the region): `w` stays on the side of
 * the span it is on, and within it between the readers it is between. */
static bool sched_flag_edges(sched_ctx_t *ctx, size_t compare, const size_t *readers, size_t count, size_t last, size_t w)
{
    if (w < compare)
        return sched_add_edge(ctx, w, compare, 0);
    if (last != SIZE_MAX && w > last)
        return sched_add_edge(ctx, last, w, 0);
    if (!sched_add_edge(ctx, compare, w, 0))
        return false;
    for (size_t r = 0; r < count; r++) {
        if (!(readers[r] < w ? sched_add_edge(ctx, readers[r], w, 0) : sched_add_edge(ctx, w, readers[r], 0)))
            return false;
    }
    return true;
}

static bool sched_keeps_flags(const sched_ctx_t *ctx, size_t index)
{
    anvil_mir_instr_info_t info;
    if (!ctx->target->keeps_flags || !anvil_mir_get_instr_info(ctx->func, index, &info))
        return false;
    return ctx->target->keeps_flags(NULL, ctx->func, index, &info);
}

/* The condition flags between a compare with several flag readers
 * (anvil_mir_flag_readers_last) and the last of them: no instruction that
 * changes them moves into that span. */
static bool sched_flags(sched_ctx_t *ctx, size_t begin, size_t end, size_t block_end, const uint8_t *uses)
{
    const anvil_mir_func_t *func = ctx->func;
    for (size_t c = begin; c < end; c++) {
        const anvil_mir_instr_t *compare = &func->instrs[c];
        if (!anvil_mir_op_is_any_compare(compare->op) || compare->def == ANVIL_MIR_NO_VREG || compare->def >= func->num_vregs || uses[compare->def] < 2)
            continue;
        size_t last = anvil_mir_flag_readers_last(func, c, uses[compare->def]);
        if (last == SIZE_MAX || last >= block_end)
            continue;
        size_t count = 0;
        for (size_t at = c + 1; at <= last && at < end; at++) {
            const anvil_mir_instr_t *reader = &func->instrs[at];
            if (reader->num_uses && reader->uses[0] == compare->def)
                ctx->flag_readers[count++] = at - begin;
        }
        size_t last_offset = last < end ? last - begin : SIZE_MAX;
        for (size_t w = begin; w < end; w++) {
            const anvil_mir_instr_t *writer = &func->instrs[w];
            bool reads = writer->num_uses && writer->uses[0] == compare->def;
            if (w == c || reads || ctx->node_of[w - begin] == ctx->node_of[c - begin] || sched_keeps_flags(ctx, w))
                continue;
            if (!sched_flag_edges(ctx, c - begin, ctx->flag_readers, count, last_offset, w - begin))
                return false;
        }
    }
    return true;
}

/* The dependence edges of the region [begin, end). */
static bool sched_build(sched_ctx_t *ctx, size_t begin, size_t end, size_t block_end, const uint8_t *uses)
{
    const anvil_mir_func_t *func = ctx->func;
    size_t n = end - begin;
    ctx->num_edges = 0;
    ctx->num_readers = 0;
    size_t num_memory = 0;
    sched_group(ctx, begin, n);
    for (size_t at = 0; at < n; at++) {
        const anvil_mir_instr_t *instr = &func->instrs[begin + at];
        ctx->classes[at] = anvil_mir_sched_class(func, begin + at);
        size_t num_reads, num_writes;
        sched_resources(ctx, instr, &num_reads, &num_writes);
        for (size_t r = 0; r < num_reads; r++) {
            size_t resource = ctx->reads[r];
            sched_touch(ctx, resource);
            if (ctx->last_def[resource] && !sched_add_edge(ctx, ctx->last_def[resource] - 1, at, sched_latency(ctx, ctx->last_def[resource] - 1)))
                return false;
            ctx->reader_node[ctx->num_readers] = at;
            ctx->reader_next[ctx->num_readers] = ctx->reader_head[resource];
            ctx->reader_head[resource] = ++ctx->num_readers;
        }
        for (size_t w = 0; w < num_writes; w++) {
            size_t resource = ctx->writes[w];
            sched_touch(ctx, resource);
            for (size_t r = ctx->reader_head[resource]; r; r = ctx->reader_next[r - 1]) {
                if (!sched_add_edge(ctx, ctx->reader_node[r - 1], at, 0))
                    return false;
            }
            if (ctx->last_def[resource] && !sched_add_edge(ctx, ctx->last_def[resource] - 1, at, 0))
                return false;
            ctx->reader_head[resource] = 0;
            ctx->last_def[resource] = at + 1;
        }
        bool writes = sched_writes_memory(instr->op), reads = sched_reads_memory(instr->op);
        if (!writes && !reads)
            continue;
        for (size_t m = 0; m < num_memory; m++) {
            const anvil_mir_instr_t *earlier = &func->instrs[begin + ctx->memory[m]];
            bool earlier_writes = sched_writes_memory(earlier->op);
            bool ordered = earlier->memory_access.is_volatile || instr->memory_access.is_volatile || earlier_writes || writes;
            if (!ordered || sched_disjoint(func, earlier, instr))
                continue;
            unsigned latency = earlier_writes && reads ? ctx->model->timing[ANVIL_SCHED_STORE].latency : 0;
            if (!sched_add_edge(ctx, ctx->memory[m], at, latency))
                return false;
        }
        ctx->memory[num_memory++] = at;
    }
    return sched_flags(ctx, begin, end, block_end, uses);
}

/* Both CSR views of the edges and each instruction's height. */
static bool sched_index(sched_ctx_t *ctx, size_t n)
{
    if (ctx->num_edges > ctx->cap_csr) {
        size_t *preds = anvil_mir_realloc(ctx->func, ctx->preds, ctx->num_edges * sizeof(size_t));
        if (preds)
            ctx->preds = preds;
        size_t *succs = anvil_mir_realloc(ctx->func, ctx->succs, ctx->num_edges * sizeof(size_t));
        if (succs)
            ctx->succs = succs;
        if (!preds || !succs)
            return false;
        ctx->cap_csr = ctx->num_edges;
    }
    memset(ctx->pred_offsets, 0, (n + 1) * sizeof(*ctx->pred_offsets));
    memset(ctx->succ_offsets, 0, (n + 1) * sizeof(*ctx->succ_offsets));
    for (size_t e = 0; e < ctx->num_edges; e++) {
        ctx->pred_offsets[ctx->edges[e].to + 1]++;
        ctx->succ_offsets[ctx->edges[e].from + 1]++;
    }
    for (size_t at = 0; at < n; at++) {
        ctx->pred_offsets[at + 1] += ctx->pred_offsets[at];
        ctx->succ_offsets[at + 1] += ctx->succ_offsets[at];
    }
    size_t *pred_fill = ctx->issue, *succ_fill = ctx->order;
    memset(pred_fill, 0, n * sizeof(*pred_fill));
    memset(succ_fill, 0, n * sizeof(*succ_fill));
    for (size_t e = 0; e < ctx->num_edges; e++) {
        const sched_edge_t *edge = &ctx->edges[e];
        ctx->preds[ctx->pred_offsets[edge->to] + pred_fill[edge->to]++] = e;
        ctx->succs[ctx->succ_offsets[edge->from] + succ_fill[edge->from]++] = e;
    }
    /* Heights: the longest latency path from each instruction to the
     * region's end (edges run forward, so one backward pass). */
    for (size_t at = n; at-- > 0;) {
        unsigned height = sched_latency(ctx, at);
        for (size_t s = ctx->succ_offsets[at]; s < ctx->succ_offsets[at + 1]; s++) {
            const sched_edge_t *edge = &ctx->edges[ctx->succs[s]];
            unsigned through = edge->latency + ctx->height[edge->to];
            if (through > height)
                height = through;
        }
        ctx->height[at] = height;
    }
    return true;
}

static void sched_sim_reset(sched_sim_t *sim)
{
    memset(sim, 0, sizeof(*sim));
}

/* The cycle instruction `at` (region offset) issues at, after what is
 * placed, and the unit instance it takes. */
static size_t sched_sim_when(const sched_ctx_t *ctx, const sched_sim_t *sim, size_t at, unsigned *instance)
{
    size_t t = sim->cycle;
    for (size_t p = ctx->pred_offsets[at]; p < ctx->pred_offsets[at + 1]; p++) {
        const sched_edge_t *edge = &ctx->edges[ctx->preds[p]];
        size_t ready = ctx->issue[edge->from] + edge->latency;
        if (ready > t)
            t = ready;
    }
    anvil_sched_unit_t unit = anvil_sched_class_unit(ctx->classes[at]);
    unsigned units = sched_units(ctx->model, unit), best = 0;
    for (unsigned k = 1; k < units; k++) {
        if (sim->unit_free[unit][k] < sim->unit_free[unit][best])
            best = k;
    }
    if (sim->unit_free[unit][best] > t)
        t = sim->unit_free[unit][best];
    unsigned width = ctx->model->issue_width ? ctx->model->issue_width : 1;
    if (t == sim->cycle && sim->used >= width)
        t++;
    *instance = best;
    return t;
}

static size_t sched_sim_place(const sched_ctx_t *ctx, sched_sim_t *sim, size_t at)
{
    unsigned instance;
    size_t t = sched_sim_when(ctx, sim, at, &instance);
    if (t > sim->cycle) {
        sim->cycle = t;
        sim->used = 0;
    }
    sim->used++;
    anvil_sched_unit_t unit = anvil_sched_class_unit(ctx->classes[at]);
    unsigned occupancy = ctx->model->timing[ctx->classes[at]].occupancy;
    sim->unit_free[unit][instance] = t + (occupancy ? occupancy : 1);
    ctx->issue[at] = t;
    return t + sched_latency(ctx, at);
}

/* The cycles of the region in `order` (offsets): its last result. */
static size_t sched_cycles(const sched_ctx_t *ctx, const size_t *order, size_t n)
{
    sched_sim_t sim;
    sched_sim_reset(&sim);
    size_t done = 0;
    for (size_t i = 0; i < n; i++) {
        size_t finish = sched_sim_place(ctx, &sim, order[i]);
        if (finish > done)
            done = finish;
    }
    return done;
}

/* Steps `bits` backward over instruction `instr`: its result dies above
 * it, its operands are live there. */
static void sched_step_back(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, uint64_t *bits)
{
    if (instr->def != ANVIL_MIR_NO_VREG && instr->def < func->num_vregs)
        sched_set_bit(bits, instr->def, false);
    for (size_t u = 0; u < instr->num_uses; u++) {
        if (instr->uses[u] < func->num_vregs)
            sched_set_bit(bits, instr->uses[u], true);
    }
}

static bool sched_weighed(const sched_ctx_t *ctx, anvil_mir_vreg_t vreg, anvil_mir_reg_class_t *reg_class)
{
    *reg_class = ctx->func->vregs[vreg].reg_class;
    return (size_t)*reg_class < ANVIL_MIR_REG_CLASS_COUNT;
}

/* Register pressure as instructions are placed: values live into the
 * region, each defined value until its last reader in the region is
 * placed (or the region's end, when it is live past it). */
typedef struct {
    int live[ANVIL_MIR_REG_CLASS_COUNT];
    int peak[ANVIL_MIR_REG_CLASS_COUNT];
} sched_pressure_t;

static void sched_pressure_start(sched_ctx_t *ctx, size_t begin, size_t n, sched_pressure_t *pressure)
{
    const anvil_mir_func_t *func = ctx->func;
    memset(pressure, 0, sizeof(*pressure));
    for (size_t at = 0; at < n; at++) {
        const anvil_mir_instr_t *instr = &func->instrs[begin + at];
        for (size_t u = 0; u < instr->num_uses; u++) {
            if (instr->uses[u] < func->num_vregs)
                ctx->remaining[instr->uses[u]]++;
        }
    }
    for (size_t t = 0; t < ctx->num_touched; t++)
        ctx->live[ctx->touched[t]] = sched_bit(ctx->live_before, ctx->touched[t]);
    /* Every value live into the region holds a register, those it does
     * not touch throughout. */
    for (size_t word = 0; word < ctx->words; word++) {
        for (size_t bit = 0; bit < 64 && ctx->live_before[word] >> bit; bit++) {
            anvil_mir_vreg_t vreg = (anvil_mir_vreg_t)(word * 64 + bit);
            anvil_mir_reg_class_t reg_class;
            if ((ctx->live_before[word] >> bit & 1) && vreg < func->num_vregs && sched_weighed(ctx, vreg, &reg_class))
                pressure->live[reg_class]++;
        }
    }
    memcpy(pressure->peak, pressure->live, sizeof(pressure->peak));
}

/* Places instruction `at` in `pressure`, its peak included. */
static void sched_pressure_place(sched_ctx_t *ctx, size_t begin, size_t at, sched_pressure_t *pressure)
{
    const anvil_mir_func_t *func = ctx->func;
    const anvil_mir_instr_t *instr = &func->instrs[begin + at];
    anvil_mir_reg_class_t reg_class;
    anvil_mir_vreg_t def = instr->def;
    bool defines = def != ANVIL_MIR_NO_VREG && def < func->num_vregs;
    if (defines && !ctx->live[def] && sched_weighed(ctx, def, &reg_class)) {
        /* The result takes a register while the operands still hold
         * theirs. */
        if (pressure->live[reg_class] + 1 > pressure->peak[reg_class])
            pressure->peak[reg_class] = pressure->live[reg_class] + 1;
    }
    for (size_t u = 0; u < instr->num_uses; u++) {
        anvil_mir_vreg_t vreg = instr->uses[u];
        if (vreg >= func->num_vregs || ctx->remaining[vreg] == 0)
            continue;
        ctx->remaining[vreg]--;
        if (ctx->remaining[vreg] == 0 && ctx->live[vreg] && !sched_bit(ctx->live_after, vreg)) {
            ctx->live[vreg] = false;
            if (sched_weighed(ctx, vreg, &reg_class))
                pressure->live[reg_class]--;
        }
    }
    if (defines && !ctx->live[def] && (ctx->remaining[def] > 0 || sched_bit(ctx->live_after, def))) {
        ctx->live[def] = true;
        if (sched_weighed(ctx, def, &reg_class))
            pressure->live[reg_class]++;
    }
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
        if (pressure->live[c] > pressure->peak[c])
            pressure->peak[c] = pressure->live[c];
    }
}

/* The peak pressure per class of the region in `order`. */
static void sched_order_pressure(sched_ctx_t *ctx, size_t begin, size_t n, const size_t *order, sched_pressure_t *pressure)
{
    sched_pressure_start(ctx, begin, n, pressure);
    for (size_t i = 0; i < n; i++)
        sched_pressure_place(ctx, begin, order[i], pressure);
    for (size_t t = 0; t < ctx->num_touched; t++) {
        ctx->remaining[ctx->touched[t]] = 0;
        ctx->live[ctx->touched[t]] = false;
    }
}

/* Whether placing node `node` now keeps every weighed class within its
 * limit (ctx->limit). */
static bool sched_pressure_allows(sched_ctx_t *ctx, size_t begin, size_t node, const sched_pressure_t *pressure)
{
    const anvil_mir_func_t *func = ctx->func;
    int added[ANVIL_MIR_REG_CLASS_COUNT] = {0};
    for (size_t k = 0; k < ctx->node_count[node]; k++) {
        const anvil_mir_instr_t *instr = &func->instrs[begin + ctx->node_first[node] + k];
        anvil_mir_reg_class_t reg_class;
        if (instr->def != ANVIL_MIR_NO_VREG && instr->def < func->num_vregs && !ctx->live[instr->def] && sched_weighed(ctx, instr->def, &reg_class))
            added[reg_class]++;
    }
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
        if (added[c] && pressure->live[c] + added[c] > ctx->limit[c])
            return false;
    }
    return true;
}

/* List scheduling of the region's nodes into ctx->order. */
static void sched_list(sched_ctx_t *ctx, size_t begin, size_t n)
{
    size_t m = ctx->num_nodes;
    for (size_t node = 0; node < m; node++)
        ctx->node_waiting[node] = 0;
    for (size_t e = 0; e < ctx->num_edges; e++) {
        size_t from = ctx->node_of[ctx->edges[e].from], to = ctx->node_of[ctx->edges[e].to];
        if (from != to)
            ctx->node_waiting[to]++;
    }
    sched_sim_t sim;
    sched_sim_reset(&sim);
    sched_pressure_t pressure;
    if (!ctx->allocated)
        sched_pressure_start(ctx, begin, n, &pressure);
    size_t placed = 0;
    bool *done = ctx->done;
    memset(done, 0, m * sizeof(*done));
    for (size_t step = 0; step < m; step++) {
        size_t source = SIZE_MAX, best = SIZE_MAX, source_when = 0, best_when = 0;
        for (size_t node = 0; node < m; node++) {
            if (done[node] || ctx->node_waiting[node])
                continue;
            unsigned instance;
            size_t when = sched_sim_when(ctx, &sim, ctx->node_first[node], &instance);
            if (source == SIZE_MAX) {
                source = node;
                source_when = when;
            }
            if (node != source && !ctx->allocated && !sched_pressure_allows(ctx, begin, node, &pressure))
                continue;
            unsigned height = ctx->height[ctx->node_first[node]];
            if (best == SIZE_MAX || when < best_when || (when == best_when && height > ctx->height[ctx->node_first[best]])) {
                best = node;
                best_when = when;
            }
        }
        size_t chosen = best != SIZE_MAX && best_when < source_when ? best : source;
        done[chosen] = true;
        for (size_t k = 0; k < ctx->node_count[chosen]; k++) {
            size_t at = ctx->node_first[chosen] + k;
            sched_sim_place(ctx, &sim, at);
            if (!ctx->allocated)
                sched_pressure_place(ctx, begin, at, &pressure);
            ctx->order[placed++] = at;
            for (size_t s = ctx->succ_offsets[at]; s < ctx->succ_offsets[at + 1]; s++) {
                size_t to = ctx->node_of[ctx->edges[ctx->succs[s]].to];
                if (to != chosen)
                    ctx->node_waiting[to]--;
            }
        }
    }
    for (size_t t = 0; !ctx->allocated && t < ctx->num_touched; t++) {
        ctx->remaining[ctx->touched[t]] = 0;
        ctx->live[ctx->touched[t]] = false;
    }
}

/* Schedules the region [begin, end), the values live past it in
 * live_after and before it in live_before: its new order, when kept, goes
 * to `placed` (the instruction each position takes), committed by the
 * caller. */
static bool sched_region(sched_ctx_t *ctx, size_t begin, size_t end, size_t block_end, const uint8_t *uses, size_t *placed)
{
    size_t n = end - begin;
    if (n < 2)
        return true;
    if (!sched_build(ctx, begin, end, block_end, uses) || (!ctx->allocated && !sched_operand_readers(ctx, begin, n))) {
        sched_untouch(ctx);
        return false;
    }
    if (!sched_index(ctx, n)) {
        sched_untouch(ctx);
        return false;
    }
    if (ctx->num_nodes < 2) {
        sched_untouch(ctx);
        return true;
    }
    size_t *original = ctx->memory, *proposed = ctx->order;
    for (size_t i = 0; i < n; i++)
        original[i] = i;
    /* After allocation the registers are chosen: only the cycles decide. */
    sched_pressure_t old_pressure, new_pressure;
    if (!ctx->allocated) {
        sched_order_pressure(ctx, begin, n, original, &old_pressure);
        /* Where the source order already needs more registers than
         * allocation has, the allocator spills, and another order only
         * moves the spills. */
        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
            if (ctx->target->allocatable[c] > 0 && old_pressure.peak[c] > ctx->target->allocatable[c]) {
                sched_untouch(ctx);
                return true;
            }
        }
        /* A class's peak may rise up to the registers the function writes
         * without saving them, one register short of the whole class (room
         * for a reload), never past the source order's when that is higher. */
        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
            int unsaved = ctx->target->registers[c], allocatable = ctx->target->allocatable[c];
            if (allocatable > 0 && unsaved > allocatable - 1)
                unsaved = allocatable - 1;
            ctx->limit[c] = old_pressure.peak[c] > unsaved ? old_pressure.peak[c] : unsaved;
        }
    }
    sched_list(ctx, begin, n);
    bool moved = false;
    for (size_t i = 0; i < n && !moved; i++)
        moved = proposed[i] != i;
    if (moved) {
        size_t before = sched_cycles(ctx, original, n), after = sched_cycles(ctx, proposed, n);
        bool better = after < before;
        if (better && !ctx->allocated) {
            sched_order_pressure(ctx, begin, n, proposed, &new_pressure);
            for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT && better; c++)
                better = new_pressure.peak[c] <= ctx->limit[c];
        }
        for (size_t i = 0; better && i < n; i++)
            placed[begin + i] = begin + proposed[i];
    }
    sched_untouch(ctx);
    return true;
}

static void sched_ctx_destroy(sched_ctx_t *ctx)
{
    free(ctx->last_def);
    free(ctx->reader_head);
    free(ctx->viewed);
    free(ctx->view_root);
    free(ctx->remaining);
    free(ctx->live);
    free(ctx->touched);
    free(ctx->touched_mark);
    free(ctx->live_after);
    free(ctx->live_before);
    free(ctx->reader_node);
    free(ctx->reader_next);
    free(ctx->edges);
    free(ctx->pred_offsets);
    free(ctx->preds);
    free(ctx->succ_offsets);
    free(ctx->succs);
    free(ctx->classes);
    free(ctx->node_of);
    free(ctx->node_first);
    free(ctx->node_count);
    free(ctx->node_waiting);
    free(ctx->height);
    free(ctx->issue);
    free(ctx->order);
    free(ctx->memory);
    free(ctx->flag_readers);
    free(ctx->done);
    free(ctx->reads);
    free(ctx->writes);
}

static bool sched_ctx_create(sched_ctx_t *ctx, anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target, bool allocated, size_t words)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->func = func;
    ctx->model = func->sched_model;
    ctx->target = target;
    ctx->allocated = allocated;
    ctx->words = words;
    size_t vregs = func->num_vregs ? func->num_vregs : 1, limit = SCHED_REGION_LIMIT;
    if (allocated)
        vregs += ANVIL_MIR_REGISTER_KEYS;
    /* Each region instruction reads at most this many operands into the
     * reader lists, and the edges grow as needed. */
    size_t max_uses = 1;
    for (size_t i = 0; i < func->num_instrs; i++) {
        if (func->instrs[i].num_uses > max_uses)
            max_uses = func->instrs[i].num_uses;
    }
    ctx->max_uses = max_uses;
    /* An operand, then after allocation its register and that
     * register's alias too; a result's three and every register
     * destroyed. */
    size_t reads = allocated ? 3 * max_uses : max_uses;
    ctx->reads = anvil_mir_calloc(func, reads, sizeof(size_t));
    ctx->writes = anvil_mir_calloc(func, 3 + ANVIL_MIR_REGISTER_KEYS, sizeof(size_t));
    ctx->last_def = anvil_mir_calloc(func, vregs, sizeof(size_t));
    ctx->reader_head = anvil_mir_calloc(func, vregs, sizeof(size_t));
    ctx->touched = anvil_mir_calloc(func, vregs, sizeof(size_t));
    ctx->touched_mark = anvil_mir_calloc(func, vregs, sizeof(bool));
    /* Views and pressure matter before allocation only. */
    bool views = !allocated;
    if (views) {
        ctx->viewed = anvil_mir_calloc(func, vregs, sizeof(size_t));
        ctx->view_root = anvil_mir_calloc(func, vregs, sizeof(size_t));
        ctx->remaining = anvil_mir_calloc(func, vregs, sizeof(uint32_t));
        ctx->live = anvil_mir_calloc(func, vregs, sizeof(bool));
        ctx->live_after = anvil_mir_calloc(func, words ? words : 1, sizeof(uint64_t));
        ctx->live_before = anvil_mir_calloc(func, words ? words : 1, sizeof(uint64_t));
        views = ctx->viewed && ctx->view_root && ctx->remaining && ctx->live && ctx->live_after && ctx->live_before;
    }
    for (size_t i = 0; views && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->def == ANVIL_MIR_NO_VREG || instr->def >= func->num_vregs)
            continue;
        size_t root = sched_view(instr) && instr->uses[0] < func->num_vregs ? (size_t)instr->uses[0] + 1 : SIZE_MAX;
        size_t *known = &ctx->view_root[instr->def];
        *known = !*known || *known == root ? root : SIZE_MAX;
    }
    ctx->reader_node = anvil_mir_calloc(func, limit * reads, sizeof(size_t));
    ctx->reader_next = anvil_mir_calloc(func, limit * reads, sizeof(size_t));
    ctx->pred_offsets = anvil_mir_calloc(func, limit + 1, sizeof(size_t));
    ctx->succ_offsets = anvil_mir_calloc(func, limit + 1, sizeof(size_t));
    ctx->classes = anvil_mir_calloc(func, limit, sizeof(anvil_sched_class_t));
    ctx->node_of = anvil_mir_calloc(func, limit, sizeof(size_t));
    ctx->node_first = anvil_mir_calloc(func, limit, sizeof(size_t));
    ctx->node_count = anvil_mir_calloc(func, limit, sizeof(size_t));
    ctx->node_waiting = anvil_mir_calloc(func, limit, sizeof(size_t));
    ctx->height = anvil_mir_calloc(func, limit, sizeof(unsigned));
    ctx->issue = anvil_mir_calloc(func, limit, sizeof(size_t));
    ctx->order = anvil_mir_calloc(func, limit, sizeof(size_t));
    ctx->memory = anvil_mir_calloc(func, limit, sizeof(size_t));
    ctx->flag_readers = anvil_mir_calloc(func, limit, sizeof(size_t));
    ctx->done = anvil_mir_calloc(func, limit, sizeof(bool));
    return ctx->last_def && ctx->reader_head && (allocated || views) && ctx->touched && ctx->touched_mark && ctx->reader_node && ctx->reader_next &&
           ctx->pred_offsets && ctx->succ_offsets && ctx->classes &&
           ctx->node_of && ctx->node_first && ctx->node_count && ctx->node_waiting && ctx->height && ctx->issue && ctx->order && ctx->memory && ctx->flag_readers && ctx->done &&
           ctx->reads && ctx->writes;
}

/* Whether block `block`'s instructions are one run starting at `first`. */
static bool sched_block_contiguous(const anvil_mir_func_t *func, anvil_mir_block_t block, size_t first, size_t end)
{
    return end - first == func->blocks[block].num_instrs;
}

/* Instructions fixed in place: barriers and what is glued to them, both
 * ways. */
static bool *sched_fixed(anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target, bool allocated)
{
    bool *fixed = anvil_mir_calloc(func, func->num_instrs ? func->num_instrs : 1, sizeof(bool));
    if (!fixed)
        return NULL;
    for (size_t i = 0; i < func->num_instrs; i++)
        fixed[i] = sched_barrier(func, target, allocated, &func->instrs[i]);
    if (!target->glued)
        return fixed;
    for (size_t i = 0; i + 1 < func->num_instrs && i + 1 < target->num_instrs; i++) {
        if (target->glued[i] && fixed[i])
            fixed[i + 1] = true;
    }
    for (size_t i = func->num_instrs < target->num_instrs ? func->num_instrs : target->num_instrs; i-- > 1;) {
        if (target->glued[i - 1] && fixed[i])
            fixed[i - 1] = true;
    }
    return fixed;
}

static bool sched_run(anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target, bool allocated, bool *changed)
{
    anvil_mir_liveness_t liveness = {0};
    if (!allocated && !anvil_mir_compute_liveness(func, &liveness))
        return false;
    sched_ctx_t ctx;
    uint8_t *uses = anvil_mir_use_counts(func);
    bool *fixed = sched_fixed(func, target, allocated);
    /* Every region's order is decided first and committed at the end, so
     * a failed allocation leaves the function as it was. */
    size_t *placed = anvil_mir_calloc(func, func->num_instrs, sizeof(*placed));
    anvil_mir_instr_t *rebuilt = anvil_mir_calloc(func, func->num_instrs, sizeof(*rebuilt));
    size_t *bounds = anvil_mir_calloc(func, 2 * func->num_instrs, sizeof(*bounds));
    bool ok = sched_ctx_create(&ctx, func, target, allocated, allocated ? 1 : liveness.words_per_block) && uses && fixed && placed && rebuilt && bounds &&
              (allocated || liveness.live_out);
    for (size_t i = 0; ok && i < func->num_instrs; i++)
        placed[i] = i;
    for (size_t first = 0; ok && first < func->num_instrs;) {
        anvil_mir_block_t block = func->instrs[first].block;
        size_t block_end = first;
        while (block_end < func->num_instrs && func->instrs[block_end].block == block)
            block_end++;
        if (block < func->num_blocks && sched_block_contiguous(func, block, first, block_end)) {
            size_t regions = 0;
            for (size_t begin = first; begin < block_end;) {
                if (fixed[begin]) {
                    begin++;
                    continue;
                }
                size_t end = begin;
                while (end < block_end && !fixed[end] && end - begin < SCHED_REGION_LIMIT)
                    end++;
                /* A piece boundary never splits glued instructions; a glued
                 * run longer than a region stays as it is. */
                size_t limit = end;
                while (end < block_end && end > begin + 1 && !fixed[end] && sched_glued(target, end - 1))
                    end--;
                if (end < block_end && !fixed[end] && sched_glued(target, end - 1)) {
                    end = limit;
                    while (end < block_end && sched_glued(target, end - 1))
                        end++;
                    begin = end;
                    continue;
                }
                bounds[2 * regions] = begin;
                bounds[2 * regions + 1] = end;
                regions++;
                begin = end;
            }
            /* The regions from the last back, the live values walked
             * backward through the block once. */
            bool walks = !allocated;
            size_t walked = block_end;
            if (walks)
                memcpy(ctx.live_after, liveness.live_out + (size_t)block * liveness.words_per_block, ctx.words * sizeof(uint64_t));
            for (size_t r = regions; ok && r-- > 0;) {
                size_t begin = bounds[2 * r], end = bounds[2 * r + 1];
                if (walks) {
                    for (; walked > end; walked--)
                        sched_step_back(func, &func->instrs[walked - 1], ctx.live_after);
                    memcpy(ctx.live_before, ctx.live_after, ctx.words * sizeof(uint64_t));
                    for (size_t at = end; at-- > begin;)
                        sched_step_back(func, &func->instrs[at], ctx.live_before);
                }
                ok = sched_region(&ctx, begin, end, block_end, uses, placed);
                if (walks) {
                    memcpy(ctx.live_after, ctx.live_before, ctx.words * sizeof(uint64_t));
                    walked = begin;
                }
            }
        }
        first = block_end;
    }
    if (ok) {
        for (size_t i = 0; i < func->num_instrs; i++) {
            rebuilt[i] = func->instrs[placed[i]];
            *changed = *changed || placed[i] != i;
        }
        memcpy(func->instrs, rebuilt, func->num_instrs * sizeof(*rebuilt));
    }
    sched_ctx_destroy(&ctx);
    anvil_mir_liveness_destroy(&liveness);
    free(uses);
    free(fixed);
    free(placed);
    free(rebuilt);
    free(bounds);
    return ok;
}

bool anvil_mir_schedule(anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target)
{
    if (!func || !target)
        return false;
    if (!func->sched_model || func->num_instrs < 2 || !func->num_vregs)
        return true;
    bool changed = false;
    return sched_run(func, target, false, &changed);
}

bool anvil_mir_schedule_allocated(anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target, bool *changed)
{
    bool moved = false;
    if (changed)
        *changed = false;
    if (!func || !target)
        return false;
    if (!func->sched_model || !func->sched_model->in_order || !func->assignments || func->num_instrs < 2 || !func->num_vregs)
        return true;
    bool ok = sched_run(func, target, true, &moved);
    if (changed)
        *changed = moved;
    return ok;
}

size_t anvil_mir_block_cycles(anvil_mir_func_t *func, anvil_mir_block_t block)
{
    if (!func || !func->sched_model || block >= func->num_blocks || !func->blocks[block].num_instrs)
        return 0;
    size_t first = func->blocks[block].first_instr, end = first;
    while (end < func->num_instrs && func->instrs[end].block == block)
        end++;
    anvil_mir_schedule_target_t target = {.num_instrs = 0};
    sched_ctx_t ctx;
    size_t cycles = 0;
    uint8_t *uses = anvil_mir_use_counts(func);
    bool ok = sched_ctx_create(&ctx, func, &target, false, 1) && uses;
    for (size_t begin = first; ok && begin < end;) {
        size_t piece = end - begin < SCHED_REGION_LIMIT ? end - begin : SCHED_REGION_LIMIT;
        ok = sched_build(&ctx, begin, begin + piece, end, uses) && sched_index(&ctx, piece);
        sched_untouch(&ctx);
        for (size_t i = 0; ok && i < piece; i++)
            ctx.order[i] = i;
        if (ok)
            cycles += sched_cycles(&ctx, ctx.order, piece);
        begin += piece;
    }
    sched_ctx_destroy(&ctx);
    free(uses);
    return ok ? cycles : 0;
}
