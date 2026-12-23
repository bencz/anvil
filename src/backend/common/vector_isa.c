#include "vector_isa.h"

static bool lane_kind_matches(anvil_vector_lane_kind_t lanes, bool floating)
{
    return lanes == ANVIL_VECTOR_LANES_ANY || (lanes == ANVIL_VECTOR_LANES_FP) == floating;
}

static bool features_satisfy(const anvil_vector_isa_t *isa, anvil_cpu_features_t features)
{
    return (features & isa->features) == isa->features;
}

static bool width_matches(const anvil_vector_isa_t *isa, unsigned vector_bits)
{
    return vector_bits == 0 || (isa->widths & ANVIL_MIR_WIDTH(vector_bits)) != 0;
}

const anvil_vector_isa_t *anvil_vector_isa_find(const anvil_vector_isa_t *table, size_t count, const anvil_vector_key_t *key,
                                                anvil_cpu_features_t features)
{
    for (size_t entry = 0; entry < count; entry++) {
        const anvil_vector_isa_t *isa = &table[entry];
        if (isa->operation == key->operation && (isa->lane_bits == 0 || isa->lane_bits == key->lane_bits) &&
            lane_kind_matches(isa->lanes, key->floating) && isa->shape == key->shape && width_matches(isa, key->vector_bits) &&
            features_satisfy(isa, features))
            return isa;
    }
    return NULL;
}

unsigned anvil_vector_isa_cost(const anvil_vector_isa_t *table, size_t count, anvil_ctx_t *ctx, anvil_op_t operation, anvil_type_t *type,
                               anvil_vector_shape_t shape)
{
    bool scalar = anvil_vector_shape_is_scalar(shape);
    if (!type || (scalar ? type->kind == ANVIL_TYPE_VECTOR : type->kind != ANVIL_TYPE_VECTOR))
        return 0;
    anvil_type_t *element = scalar ? type : type->data.vector.element;
    anvil_vector_key_t key = {
        .operation = operation,
        .lane_bits = (unsigned)element->size * 8,
        .floating = anvil_type_is_floating(element),
        .shape = operation == ANVIL_OP_SPLAT ? ANVIL_VECTOR_SHAPE_LANES : shape,
        .vector_bits = scalar ? 0 : (unsigned)type->size * 8,
    };
    const anvil_vector_isa_t *isa = anvil_vector_isa_find(table, count, &key, anvil_ctx_get_cpu_features(ctx));
    return isa ? isa->cost : 0;
}

size_t anvil_vector_isa_widest_bytes(const anvil_vector_isa_t *table, size_t count, anvil_ctx_t *ctx, anvil_type_t *element)
{
    if (!element || element->kind == ANVIL_TYPE_VECTOR || !element->size)
        return 0;
    anvil_cpu_features_t features = anvil_ctx_get_cpu_features(ctx);
    unsigned lane_bits = (unsigned)element->size * 8;
    for (unsigned bits = ANVIL_VECTOR_ISA_MAX_BITS; bits >= 2 * lane_bits; bits /= 2) {
        anvil_vector_key_t key = {.operation = ANVIL_OP_LOAD, .lane_bits = lane_bits, .floating = anvil_type_is_floating(element),
                                  .shape = ANVIL_VECTOR_SHAPE_LANES, .vector_bits = bits};
        if (anvil_vector_isa_find(table, count, &key, features))
            return bits / 8;
    }
    return 0;
}

uint8_t anvil_vector_isa_load_widths(const anvil_vector_isa_t *table, size_t count, anvil_cpu_features_t features)
{
    uint8_t widths = 0;
    for (size_t entry = 0; entry < count; entry++) {
        if (table[entry].operation == ANVIL_OP_LOAD && features_satisfy(&table[entry], features))
            widths |= table[entry].widths;
    }
    return widths;
}

/* Whether the operation's lanes are FP: for a conversion, its result's. */
static bool is_floating_operation(anvil_op_t operation)
{
    switch (operation) {
    case ANVIL_OP_FADD:
    case ANVIL_OP_FSUB:
    case ANVIL_OP_FMUL:
    case ANVIL_OP_FDIV:
    case ANVIL_OP_FNEG:
    case ANVIL_OP_FABS:
    case ANVIL_OP_FCMP:
    case ANVIL_OP_REDUCE_FADD:
    case ANVIL_OP_FMA:
    case ANVIL_OP_FSQRT:
    case ANVIL_OP_SITOFP:
    case ANVIL_OP_UITOFP:
    case ANVIL_OP_FPEXT:
    case ANVIL_OP_FPTRUNC:
        return true;
    default:
        return false;
    }
}

bool anvil_vector_mir_key(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, anvil_vector_key_t *key)
{
    if (info->op == ANVIL_MIR_OP_SCALAR && info->has_imm) {
        *key = (anvil_vector_key_t){.operation = info->ir_op, .lane_bits = (unsigned)info->imm,
                                    .floating = is_floating_operation(info->ir_op), .shape = ANVIL_VECTOR_SHAPE_SCALAR};
        return true;
    }
    if ((info->op == ANVIL_MIR_OP_LOAD || info->op == ANVIL_MIR_OP_STORE) && info->byte_reversed) {
        const anvil_mir_vreg_info_t *value =
            anvil_mir_get_vreg_info(mir, info->op == ANVIL_MIR_OP_LOAD ? info->def : anvil_mir_get_instr_use(mir, index, 0));
        if (!value)
            return false;
        *key = (anvil_vector_key_t){.operation = ANVIL_OP_BSWAP, .lane_bits = value->size_bits,
                                    .shape = info->op == ANVIL_MIR_OP_LOAD ? ANVIL_VECTOR_SHAPE_LOAD : ANVIL_VECTOR_SHAPE_STORE};
        return true;
    }
    if (info->op != ANVIL_MIR_OP_VECTOR || !info->has_imm || info->num_uses == 0)
        return false;
    const anvil_mir_vreg_info_t *last = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, info->num_uses - 1));
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    if (!last || (!def && info->ir_op != ANVIL_OP_MASKED_STORE))
        return false;
    unsigned vector_bits = def ? def->size_bits : 0;
    for (size_t operand = 0; operand < info->num_uses; operand++) {
        const anvil_mir_vreg_info_t *use = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, operand));
        if (use && use->size_bits > vector_bits)
            vector_bits = use->size_bits;
    }
    bool scalar_last = last->size_bits != vector_bits;
    *key = (anvil_vector_key_t){
        .operation = info->ir_op,
        .lane_bits = (unsigned)info->imm,
        .floating = info->ir_op == ANVIL_OP_SPLAT ? last->reg_class == ANVIL_MIR_REG_FPR : is_floating_operation(info->ir_op),
        .shape = info->vector_shape       ? (anvil_vector_shape_t)info->vector_shape
                 : info->widening           ? anvil_vector_widen_shape(info->widening)
                 : scalar_last && info->ir_op != ANVIL_OP_SPLAT ? ANVIL_VECTOR_SHAPE_UNIFORM
                                                                 : ANVIL_VECTOR_SHAPE_LANES,
        .vector_bits = vector_bits,
    };
    return true;
}

void anvil_vector_compare_from_eq_gt(anvil_op_t op, bool *swap, bool *complement)
{
    *swap = op == ANVIL_OP_CMP_LT || op == ANVIL_OP_CMP_ULT || op == ANVIL_OP_CMP_GE || op == ANVIL_OP_CMP_UGE;
    *complement = op == ANVIL_OP_CMP_NE || op == ANVIL_OP_CMP_GE || op == ANVIL_OP_CMP_LE || op == ANVIL_OP_CMP_UGE || op == ANVIL_OP_CMP_ULE;
}

size_t anvil_vector_fold_steps(unsigned lane_bits, bool halves_only, unsigned bytes[ANVIL_VECTOR_FOLD_STEPS_MAX])
{
    enum { VECTOR_BYTES = 16 };
    size_t count = 0;
    bytes[count++] = VECTOR_BYTES / 2;
    for (unsigned step = VECTOR_BYTES / 4; !halves_only && step >= lane_bits / 8 && step > 0; step /= 2)
        bytes[count++] = step;
    return count;
}

bool anvil_vector_isa_print(anvil_strbuf_t *code, const char *mnemonic, const char *const *operands, size_t count)
{
    for (size_t operand = 0; operand < count; operand++) {
        if (!operands[operand])
            return false;
    }
    anvil_strbuf_appendf(code, "\t%s", mnemonic);
    for (size_t operand = 0; operand < count; operand++)
        anvil_strbuf_appendf(code, "%s%s", operand ? ", " : " ", operands[operand]);
    anvil_strbuf_append(code, "\n");
    return true;
}

/* Whether every definition of `vreg` leaves each lane all ones or zero: a
 * vector comparison, an AND/OR/XOR of such values, a copy of one, or a
 * splat of a constant that is all ones or zero in the lane's width. */
static bool mask_value(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg, unsigned depth)
{
    if (depth > 4)
        return false;
    bool defined = false;
    size_t count = anvil_mir_num_instrs(mir);
    for (size_t at = 0; at < count; at++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, at, &info) || info.def != vreg)
            continue;
        defined = true;
        bool compare = info.op == ANVIL_MIR_OP_VECTOR && anvil_op_is_any_compare(info.ir_op);
        if (compare)
            continue;
        if (info.op == ANVIL_MIR_OP_VECTOR && (info.ir_op == ANVIL_OP_AND || info.ir_op == ANVIL_OP_OR || info.ir_op == ANVIL_OP_XOR) &&
            info.num_uses == 2 && mask_value(mir, anvil_mir_get_instr_use(mir, at, 0), depth + 1) &&
            mask_value(mir, anvil_mir_get_instr_use(mir, at, 1), depth + 1))
            continue;
        if (info.op == ANVIL_MIR_OP_COPY && info.num_uses == 1 && mask_value(mir, anvil_mir_get_instr_use(mir, at, 0), depth + 1))
            continue;
        if (info.op == ANVIL_MIR_OP_VECTOR && info.ir_op == ANVIL_OP_SPLAT && info.num_uses == 1) {
            /* The splat lane: one constant definition, all ones or zero. */
            anvil_mir_vreg_t lane = anvil_mir_get_instr_use(mir, at, 0);
            const anvil_mir_vreg_info_t *lane_info = anvil_mir_get_vreg_info(mir, lane);
            unsigned bits = lane_info ? lane_info->size_bits : 0;
            uint64_t ones = anvil_opt_width_mask(bits);
            size_t constants = 0;
            bool all_or_none = bits > 0;
            for (size_t def = 0; def < count && all_or_none; def++) {
                anvil_mir_instr_info_t source;
                if (!anvil_mir_get_instr_info(mir, def, &source) || source.def != lane)
                    continue;
                constants++;
                uint64_t value = (uint64_t)source.imm & ones;
                all_or_none = source.op == ANVIL_MIR_OP_MOV && source.has_imm && source.num_uses == 0 && !source.symbol &&
                              (value == 0 || value == ones);
            }
            if (all_or_none && constants == 1)
                continue;
        }
        return false;
    }
    return defined;
}

bool anvil_vector_mir_is_mask(const anvil_mir_func_t *mir, size_t index, anvil_mir_vreg_t vreg)
{
    anvil_mir_instr_info_t user;
    return anvil_mir_get_instr_info(mir, index, &user) && mask_value(mir, vreg, 0);
}

const anvil_vector_isa_t *anvil_vector_isa_for_mir(const anvil_vector_isa_t *table, size_t count, const anvil_mir_func_t *mir, size_t index,
                                                   const anvil_mir_instr_info_t *info, anvil_cpu_features_t features)
{
    anvil_vector_key_t key;
    return anvil_vector_mir_key(mir, index, info, &key) ? anvil_vector_isa_find(table, count, &key, features) : NULL;
}

bool anvil_vector_mir_operands_legal(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, uint8_t vector_widths)
{
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    bool vector = def && (vector_widths & ANVIL_MIR_WIDTH(def->size_bits));
    for (size_t operand = 0; operand < info->num_uses && !vector; operand++) {
        const anvil_mir_vreg_info_t *use = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, operand));
        vector = use && (vector_widths & ANVIL_MIR_WIDTH(use->size_bits));
    }
    if (!vector)
        return true;
    switch (info->op) {
    case ANVIL_MIR_OP_VECTOR:
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_STORE:
    case ANVIL_MIR_OP_COPY:
    case ANVIL_MIR_OP_SPILL_LOAD:
    case ANVIL_MIR_OP_SPILL_STORE:
    case ANVIL_MIR_OP_KEEPALIVE:
        return true;
    default:
        return false;
    }
}
