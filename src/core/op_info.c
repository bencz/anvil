#include "anvil/anvil_internal.h"

#define FIXED(count) count, count
#define AT_LEAST(count) count, ANVIL_OP_OPERANDS_UNBOUNDED
#define RANGE(least, most) least, most

/* Each operation's name (in dumps) and properties.  The flags are what the
 * verifier, DCE, CSE and the passes that reorder operands ask of an
 * operation; its operand counts and ANVIL_OPF_RESULT are the shape the
 * verifier requires. */
static const anvil_op_info_t op_infos[ANVIL_OP_COUNT] = {
    [ANVIL_OP_ADD] = {"add", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_SUB] = {"sub", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_MUL] = {"mul", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_SDIV] = {"sdiv", ANVIL_OPF_PURE | ANVIL_OPF_TRAPS | ANVIL_OPF_RESULT, FIXED(2)},
    [ANVIL_OP_UDIV] = {"udiv", ANVIL_OPF_PURE | ANVIL_OPF_TRAPS | ANVIL_OPF_RESULT, FIXED(2)},
    [ANVIL_OP_SMOD] = {"smod", ANVIL_OPF_PURE | ANVIL_OPF_TRAPS | ANVIL_OPF_RESULT, FIXED(2)},
    [ANVIL_OP_UMOD] = {"umod", ANVIL_OPF_PURE | ANVIL_OPF_TRAPS | ANVIL_OPF_RESULT, FIXED(2)},
    [ANVIL_OP_NEG] = {"neg", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_AND] = {"and", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_OR] = {"or", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_XOR] = {"xor", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_NOT] = {"not", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_SHL] = {"shl", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES | ANVIL_OPF_COUNT, FIXED(2)},
    [ANVIL_OP_SHR] = {"shr", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES | ANVIL_OPF_COUNT, FIXED(2)},
    [ANVIL_OP_SAR] = {"sar", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES | ANVIL_OPF_COUNT, FIXED(2)},
    [ANVIL_OP_CMP_EQ] = {"cmp_eq", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_NE] = {"cmp_ne", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_LT] = {"cmp_lt", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_LE] = {"cmp_le", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_GT] = {"cmp_gt", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_GE] = {"cmp_ge", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_ULT] = {"cmp_ult", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_ULE] = {"cmp_ule", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_UGT] = {"cmp_ugt", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_CMP_UGE] = {"cmp_uge", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_LOAD] = {"load", ANVIL_OPF_MEMORY | ANVIL_OPF_TRAPS | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_STORE] = {"store", ANVIL_OPF_MEMORY | ANVIL_OPF_TRAPS, FIXED(2)},
    [ANVIL_OP_ALLOCA] = {"alloca", ANVIL_OPF_MEMORY | ANVIL_OPF_RESULT, RANGE(0, 1)},
    [ANVIL_OP_GEP] = {"gep", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, AT_LEAST(2)},
    [ANVIL_OP_STRUCT_GEP] = {"struct_gep", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, FIXED(2)},
    [ANVIL_OP_BR] = {"br", ANVIL_OPF_TERMINATOR, FIXED(0)},
    [ANVIL_OP_BR_COND] = {"br_cond", ANVIL_OPF_TERMINATOR, FIXED(1)},
    [ANVIL_OP_CALL] = {"call", ANVIL_OPF_MEMORY, AT_LEAST(1)},
    [ANVIL_OP_RET] = {"ret", ANVIL_OPF_TERMINATOR, RANGE(0, 1)},
    [ANVIL_OP_SWITCH] = {"switch", ANVIL_OPF_TERMINATOR, AT_LEAST(1)},
    [ANVIL_OP_TRUNC] = {"trunc", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_ZEXT] = {"zext", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_SEXT] = {"sext", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_FPTRUNC] = {"fptrunc", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_FPEXT] = {"fpext", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_FPTOSI] = {"fptosi", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_FPTOUI] = {"fptoui", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_SITOFP] = {"sitofp", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_UITOFP] = {"uitofp", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_PTRTOINT] = {"ptrtoint", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_INTTOPTR] = {"inttoptr", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_BITCAST] = {"bitcast", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_FADD] = {"fadd", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_FSUB] = {"fsub", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_FMUL] = {"fmul", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_FDIV] = {"fdiv", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_FNEG] = {"fneg", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_FABS] = {"fabs", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_FCMP] = {"fcmp", ANVIL_OPF_PURE | ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_PHI] = {"phi", ANVIL_OPF_RESULT, AT_LEAST(1)},
    [ANVIL_OP_SELECT] = {"select", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(3)},
    [ANVIL_OP_NOP] = {"nop", 0, FIXED(0)},
    [ANVIL_OP_VA_START] = {"va_start", ANVIL_OPF_RESULT, FIXED(0)},
    [ANVIL_OP_ATOMIC_LOAD] = {"atomic_load", ANVIL_OPF_MEMORY | ANVIL_OPF_RESULT, FIXED(1)},
    [ANVIL_OP_ATOMIC_STORE] = {"atomic_store", ANVIL_OPF_MEMORY, FIXED(2)},
    [ANVIL_OP_ATOMIC_RMW] = {"atomic_rmw", ANVIL_OPF_MEMORY | ANVIL_OPF_RESULT, FIXED(2)},
    [ANVIL_OP_ATOMIC_CMPXCHG] = {"atomic_cmpxchg", ANVIL_OPF_MEMORY | ANVIL_OPF_RESULT, FIXED(3)},
    [ANVIL_OP_ATOMIC_FENCE] = {"atomic_fence", ANVIL_OPF_MEMORY, FIXED(0)},
    [ANVIL_OP_SPLAT] = {"splat", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_OR] = {"reduce_or", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_ADD] = {"reduce_add", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_AND] = {"reduce_and", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_XOR] = {"reduce_xor", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_MUL] = {"reduce_mul", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_SMIN] = {"reduce_smin", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_SMAX] = {"reduce_smax", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_UMIN] = {"reduce_umin", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_UMAX] = {"reduce_umax", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_REDUCE_FADD] = {"reduce_fadd", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_FMA] = {"fma", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(3)},
    [ANVIL_OP_FSQRT] = {"fsqrt", ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_UMULH] = {"umulh", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_SMULH] = {"smulh", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_ACCUM_ZEXT] = {"accum_zext", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_ACCUM_SEXT] = {"accum_sext", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_ADD_SAT_U] = {"add_sat_u", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_ADD_SAT_S] = {"add_sat_s", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_SUB_SAT_U] = {"sub_sat_u", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_SUB_SAT_S] = {"sub_sat_s", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_ROTL] = {"rotl", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES | ANVIL_OPF_COUNT, FIXED(2)},
    [ANVIL_OP_CTPOP] = {"ctpop", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_CTLZ] = {"ctlz", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_CTTZ] = {"cttz", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_BSWAP] = {"bswap", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_MEM_COPY] = {"mem_copy", ANVIL_OPF_MEMORY | ANVIL_OPF_TRAPS, FIXED(3)},
    [ANVIL_OP_MEM_MOVE] = {"mem_move", ANVIL_OPF_MEMORY | ANVIL_OPF_TRAPS, FIXED(3)},
    [ANVIL_OP_MEM_FILL] = {"mem_fill", ANVIL_OPF_MEMORY | ANVIL_OPF_TRAPS, FIXED(3)},
    [ANVIL_OP_MEM_COMPARE] = {"mem_compare", ANVIL_OPF_MEMORY | ANVIL_OPF_TRAPS | ANVIL_OPF_RESULT, FIXED(3)},
    [ANVIL_OP_WIDEN_LOW] = {"widen_low", ANVIL_OPF_PURE | ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_WIDEN_HIGH] = {"widen_high", ANVIL_OPF_PURE | ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_NARROW] = {"narrow", ANVIL_OPF_PURE | ANVIL_OPF_FP_ENV | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_SMIN] = {"smin", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_SMAX] = {"smax", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_UMIN] = {"umin", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_UMAX] = {"umax", ANVIL_OPF_PURE | ANVIL_OPF_COMMUTATIVE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(2)},
    [ANVIL_OP_DOT_ZEXT] = {"dot_zext", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(3)},
    [ANVIL_OP_DOT_SEXT] = {"dot_sext", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(3)},
    [ANVIL_OP_DOT_ZEXT_SEXT] = {"dot_zext_sext", ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(3)},
    [ANVIL_OP_MASKED_LOAD] = {"masked_load", ANVIL_OPF_MEMORY | ANVIL_OPF_TRAPS | ANVIL_OPF_RESULT, FIXED(2)},
    [ANVIL_OP_MASKED_STORE] = {"masked_store", ANVIL_OPF_MEMORY | ANVIL_OPF_TRAPS, FIXED(3)},
    [ANVIL_OP_ABS] = {"abs", ANVIL_OPF_PURE | ANVIL_OPF_RESULT | ANVIL_OPF_LANES, FIXED(1)},
    [ANVIL_OP_STACK_SAVE] = {"stack_save", ANVIL_OPF_RESULT, FIXED(0)},
    [ANVIL_OP_STACK_RESTORE] = {"stack_restore", ANVIL_OPF_MEMORY, FIXED(1)},
};

const anvil_op_info_t *anvil_op_info(anvil_op_t op)
{
    static const anvil_op_info_t unknown = {NULL, 0, 0, 0};
    return (unsigned)op < (unsigned)ANVIL_OP_COUNT ? &op_infos[op] : &unknown;
}

bool anvil_narrow_compare_order(unsigned bits, anvil_op_t extension, bool equality, bool is_unsigned, unsigned compare_bits, bool *narrow_unsigned)
{
    bool widens = extension == ANVIL_OP_SEXT || extension == ANVIL_OP_ZEXT;
    if (bits < 1 || compare_bits > 64 || (widens ? compare_bits <= bits : extension != ANVIL_OP_NOP || compare_bits != bits))
        return false;
    if (!equality && extension == ANVIL_OP_SEXT && is_unsigned)
        return false;
    *narrow_unsigned = extension == ANVIL_OP_ZEXT || (!equality && extension == ANVIL_OP_NOP && is_unsigned);
    return true;
}

bool anvil_narrow_compare_constant(unsigned bits, anvil_op_t extension, bool equality, bool is_unsigned, unsigned compare_bits, int64_t value,
                                   int64_t *narrow, bool *narrow_unsigned)
{
    if (!anvil_narrow_compare_order(bits, extension, equality, is_unsigned, compare_bits, narrow_unsigned))
        return false;
    uint64_t raw = (uint64_t)value & anvil_opt_width_mask(compare_bits);
    int64_t as_signed = anvil_opt_sign_extend(raw, compare_bits);
    /* Within the extended value's range: [0, 2^bits - 1] zero-extended (the
     * wide compare is wider, so a signed order reads such a constant alike),
     * [-2^(bits-1), 2^(bits-1) - 1] sign-extended. */
    bool fits = extension == ANVIL_OP_ZEXT   ? raw <= anvil_opt_width_mask(bits)
                : extension == ANVIL_OP_SEXT ? as_signed == anvil_opt_sign_extend(raw, bits)
                                             : true;
    if (!fits)
        return false;
    *narrow = anvil_opt_extend(raw, bits, !*narrow_unsigned);
    return true;
}

bool anvil_op_operand_count_valid(anvil_op_t op, size_t count)
{
    const anvil_op_info_t *info = anvil_op_info(op);
    return count >= info->min_operands && (info->max_operands == ANVIL_OP_OPERANDS_UNBOUNDED || count <= info->max_operands);
}
