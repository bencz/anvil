#include "systemz_internal.h"

/* R0/R1 (the even/odd pair of multiply and divide), R14 and F0 are the
 * emitter's own temporaries.  The spill scratch registers are part of the
 * pools, reserved only for a function whose reloads cannot be placed
 * otherwise (the emitter never writes them as temporaries). */
const int systemz_alloc_gprs[] = {2, 3, 4, 5, 6, 7, 8, 9, 10};
const int systemz_os_alloc_gprs[] = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
/* Three: an indexed store reloads its value, base and index. */
const int systemz_scratch_gprs[] = {10, 9, 8};
/* FPRs by CPU facility: F0, F2, F4 and F6 on every model; F1-F15 (the
 * additional floating-point registers) arrived with the BFP facility on the
 * S/390 G5.  F0 is the emitter's temporary; an instruction may need a
 * scratch register for each spilled FP operand, hence two. */
const int systemz_s370_fprs[] = {2, 4, 6};
const int systemz_s370_scratch_fprs[] = {4, 6};
const int systemz_s390_fprs[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
const int systemz_s390_scratch_fprs[] = {14, 15};
/* Vectors (the vector facility, z13): V16-V29 first, which share no
 * storage, then V1-V13, which are F1-F13 (an FPR is its vector register's
 * leftmost doubleword).  V0 (F0) is the printer's temporary, V14 and V15
 * are the FPR spill scratch registers F14 and F15 (which share storage
 * with no other register), and V30 and V31 the vector spill scratch.
 * V29 (SYSTEMZ_VECTOR_SCRATCH) is a pool register the instructions that
 * need a second temporary declare their scratch. */
const int systemz_vector_regs[] = {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
const int systemz_scratch_vector_regs[] = {30, 31};
const anvil_regalloc_alias_t systemz_vector_fprs[] = {
    {1, ANVIL_MIR_REG_FPR, 1}, {2, ANVIL_MIR_REG_FPR, 2},   {3, ANVIL_MIR_REG_FPR, 3},   {4, ANVIL_MIR_REG_FPR, 4},   {5, ANVIL_MIR_REG_FPR, 5},
    {6, ANVIL_MIR_REG_FPR, 6}, {7, ANVIL_MIR_REG_FPR, 7},   {8, ANVIL_MIR_REG_FPR, 8},   {9, ANVIL_MIR_REG_FPR, 9},   {10, ANVIL_MIR_REG_FPR, 10},
    {11, ANVIL_MIR_REG_FPR, 11}, {12, ANVIL_MIR_REG_FPR, 12}, {13, ANVIL_MIR_REG_FPR, 13},
};

/* Indexed by anvil_mainframe_variant_t. */
static const anvil_mainframe_target_desc_t *const targets[] = {&s370_target_desc,    &s370_xa_target_desc,    &s390_target_desc,
                                                                &zarch_target_desc,   &zarch_linux_target_desc, &s370_os_target_desc,
                                                                &s370_xa_os_target_desc, &s390_os_target_desc,  &zarch_os_target_desc};

const anvil_mainframe_target_desc_t *anvil_mainframe_get_target_desc(anvil_mainframe_variant_t variant)
{
    if ((size_t)variant >= sizeof(targets) / sizeof(targets[0]))
        return NULL;

    return targets[variant];
}

const anvil_mainframe_target_desc_t *systemz_backend_desc(const anvil_backend_t *be)
{
    anvil_abi_t abi = be && be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT;
    const anvil_mainframe_target_desc_t *first = NULL;
    for (size_t i = 0; be && be->ops && i < sizeof(targets) / sizeof(targets[0]); i++) {
        if (targets[i]->arch != be->ops->arch)
            continue;
        if (targets[i]->abi_ops->abi == abi)
            return targets[i];
        if (!first)
            first = targets[i];
    }
    return first;
}

anvil_error_t anvil_systemz_backend_init(anvil_backend_t *be, anvil_ctx_t *ctx)
{
    (void)ctx;
    return systemz_backend_desc(be) ? ANVIL_OK : ANVIL_ERR_NO_BACKEND;
}

void anvil_systemz_backend_cleanup(anvil_backend_t *be)
{
    (void)be;
}

void anvil_systemz_backend_reset(anvil_backend_t *be)
{
    (void)be;
}

anvil_error_t anvil_systemz_backend_codegen_module(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    return desc ? anvil_mainframe_codegen_module(be, mod, desc->variant, output, len) : ANVIL_ERR_NO_BACKEND;
}

anvil_error_t anvil_systemz_backend_codegen_func(anvil_backend_t *be, anvil_func_t *func, char **output, size_t *len)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    return desc ? anvil_mainframe_codegen_func(be, func, desc->variant, output, len) : ANVIL_ERR_NO_BACKEND;
}

size_t anvil_systemz_backend_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element)
{
    size_t count;
    const anvil_vector_isa_t *table = systemz_isa_table(&count);
    return anvil_vector_isa_widest_bytes(table, count, be->ctx, element);
}

bool anvil_systemz_backend_sibling_calls(anvil_backend_t *be)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    return desc && desc->abi_ops->sibling_calls;
}

/* CS covers a word and every narrower field of one, CSG a doubleword
 * where the registers have 64 bits. */
bool anvil_systemz_backend_atomic_is_lock_free(anvil_backend_t *be, anvil_type_t *type)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    return desc && anvil_atomic_type_valid(type) && type->size <= desc->word_size;
}

/* A page: every linkage's prologue realigns a frame whose slots ask for
 * more than the stack's alignment. */
size_t anvil_systemz_backend_max_stack_alignment(anvil_backend_t *be)
{
    return systemz_backend_desc(be) ? ANVIL_MIR_FRAME_ALIGN_MAX : 0;
}

size_t anvil_systemz_backend_max_global_alignment(anvil_backend_t *be)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    if (!desc)
        return 0;
    return desc->asm_ops->format ? desc->asm_ops->format->max_alignment : SYSTEMZ_HLASM_MAX_DATA_ALIGN;
}

anvil_syntax_t anvil_systemz_backend_abi_syntax(anvil_backend_t *be, anvil_abi_t abi)
{
    for (size_t i = 0; be && be->ops && i < sizeof(targets) / sizeof(targets[0]); i++)
        if (targets[i]->arch == be->ops->arch && targets[i]->abi_ops->abi == abi)
            return targets[i]->asm_ops->syntax;
    return ANVIL_SYNTAX_DEFAULT;
}

/* The table (systemz_isa.c), its FP arithmetic (BFP, scalar or in vector
 * lanes) only for IEEE values; accesses, selects and broadcasts move any
 * bits.  A scalar integer ABS is LPR/LPGR only where the linkage masks the
 * fixed-point overflow (the most negative value overflows, IR's ABS wraps):
 * elsewhere it is unpriced, and the lowering's (x ^ s) - s subtracts
 * logically (R271). */
unsigned anvil_systemz_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    size_t count;
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    const anvil_vector_isa_t *table = systemz_isa_table(&count);
    anvil_type_t *element = type && type->kind == ANVIL_TYPE_VECTOR ? type->data.vector.element : type;
    bool moves_bits = operation == ANVIL_OP_LOAD || operation == ANVIL_OP_STORE || operation == ANVIL_OP_SELECT || operation == ANVIL_OP_SPLAT;
    if (!be || (element && anvil_type_is_floating(element) && !moves_bits && !anvil_fp_format_is_ieee(be->ctx->fp_format)))
        return 0;
    if (operation == ANVIL_OP_ABS && shape == ANVIL_VECTOR_SHAPE_SCALAR && element && !anvil_type_is_floating(element) &&
        !(desc && desc->abi_ops->overflow_masked))
        return 0;
    unsigned cost = anvil_vector_isa_cost(table, count, be->ctx, operation, type, shape);
    /* A 31-bit target's integer reduction takes its result through R0 (LR, asm/vector.c). */
    if (cost && desc && !desc->has_64bit_gprs && anvil_op_is_reduction(operation) && element && !anvil_type_is_floating(element))
        cost++;
    return cost;
}

anvil_mem_lowering_t anvil_systemz_backend_mem_lowering(anvil_backend_t *be, const anvil_mem_request_t *request)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    if (!desc || !desc->abi_ops->mem_routines)
        return ANVIL_MEM_LOWER_EXPAND;
    return anvil_mem_default_lowering(request);
}

/* On z/Architecture models, divisions take tens of cycles beside a
 * pipelined multiply (DR and DLR some 30 on z196 to z15, DSGR and DLGR
 * near 60).  The 31-bit variants price in instructions, as their MR row
 * does (their models' timings span microcoded S/370s to the S/390 G6): DR
 * divides the R0:R1 pair, loaded and extended first (LR, SRDA, DR, LR, and
 * the divisor's load); with no logical divide, an unsigned division is a
 * 32-step shift-and-subtract loop (systemz_emit_unsigned_divmod), as long
 * as a run-time routine.  One DR yields the quotient and the remainder. */
unsigned anvil_systemz_division_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    unsigned bits = anvil_type_bit_width(type);
    bool is_unsigned = operation == ANVIL_OP_UDIV || operation == ANVIL_OP_UMOD;
    if (!desc)
        return 0;
    if (!desc->has_64bit_gprs && is_unsigned)
        return ANVIL_RUNTIME_DIVISION_COST;
    return !desc->has_64bit_gprs ? 5 : bits > 32 ? 60 : 30;
}

/* Every model has the storage-to-storage decimal instructions (ZAP, AP, SP,
 * CP), which take a packed field where it is and raise the data exception
 * an invalid digit or sign raises: the call stays, performed in them. */
anvil_decimal_lowering_t anvil_systemz_decimal_lowering(anvil_backend_t *be, const anvil_decimal_request_t *request)
{
    (void)be;
    (void)request;
    return ANVIL_DECIMAL_LOWER_CALL;
}

/* Without 64-bit registers a 64-bit operand compares in two word compares. */
bool anvil_systemz_backend_compare_immediate(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    bool wide = bits > 32;
    int64_t v = systemz_imm_in_width(value, wide);
    return desc && be->ctx && (!wide || desc->has_64bit_gprs) && systemz_compare_immediate(v, wide, is_unsigned, anvil_ctx_get_cpu_features(be->ctx));
}

/* Without 64-bit registers a 64-bit operation works on each word, against
 * a literal; its multiply is a run-time call. */
bool anvil_systemz_backend_operation_immediate(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    bool wide = bits > 32;
    if (!desc || !be->ctx)
        return false;
    if (wide && !desc->has_64bit_gprs)
        return op != ANVIL_OP_MUL;
    return systemz_operation_immediate(op, value, wide, anvil_ctx_get_cpu_features(be->ctx), desc->has_64bit_gprs);
}

bool systemz_features_suffice(const anvil_mainframe_target_desc_t *desc, anvil_cpu_features_t features)
{
    anvil_cpu_features_t needed = desc->abi_ops->required_features | (desc->has_64bit_gprs ? ANVIL_FEATURE_ZARCH_64BIT : 0);
    return (features & needed) == needed;
}
