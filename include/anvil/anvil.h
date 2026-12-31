/*
 * ANVIL - Abstract Intermediate Representation Library
 * 
 * A portable IR library for compiler code generation
 * Supports multiple backends through source IR and optional MachineIR lowering.
 * 
 */

#ifndef ANVIL_H
#define ANVIL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* CPU Model System - models and feature flags */
#include "anvil_cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Version info */
#define ANVIL_VERSION_MAJOR 0
#define ANVIL_VERSION_MINOR 1
#define ANVIL_VERSION_PATCH 0

/* Forward declarations */
typedef struct anvil_ctx anvil_ctx_t;
typedef struct anvil_module anvil_module_t;
typedef struct anvil_func anvil_func_t;
typedef struct anvil_block anvil_block_t;
typedef struct anvil_value anvil_value_t;
typedef struct anvil_type anvil_type_t;
typedef struct anvil_backend anvil_backend_t;
typedef struct anvil_instr anvil_instr_t;

/* Target data-layout entry. ABI alignment controls object layout; preferred
 * alignment is the target's optimization preference and may be larger. */
typedef struct {
    size_t size;
    size_t abi_align;
    size_t preferred_align;
} anvil_layout_entry_t;

typedef struct {
    anvil_layout_entry_t pointer;
    anvil_layout_entry_t i1, i8, i16, i32, i64;
    anvil_layout_entry_t f32, f64;
    size_t aggregate_abi_align;
    size_t aggregate_preferred_align;
} anvil_data_layout_t;

/* Target architecture */
typedef enum {
    ANVIL_ARCH_NONE = -1,   /* No target has been selected */
    ANVIL_ARCH_X86,          /* x86 32-bit, little-endian, stack grows down */
    ANVIL_ARCH_X86_64,       /* x86-64, little-endian, stack grows down */
    ANVIL_ARCH_S370,         /* IBM S/370, 24-bit addressing, big-endian, stack grows up */
    ANVIL_ARCH_S370_XA,      /* IBM S/370-XA, 31-bit addressing, big-endian, stack grows up */
    ANVIL_ARCH_S390,         /* IBM S/390, 31-bit addressing, big-endian, stack grows up */
    ANVIL_ARCH_ZARCH,        /* IBM z/Architecture, 64-bit, big-endian, stack grows up */
    ANVIL_ARCH_PPC32,        /* PowerPC 32-bit, big-endian, stack grows down */
    ANVIL_ARCH_PPC64,        /* PowerPC 64-bit, big-endian, stack grows down */
    ANVIL_ARCH_PPC64LE,      /* PowerPC 64-bit, little-endian, stack grows down */
    ANVIL_ARCH_ARM64,        /* ARM64/AArch64, little-endian, stack grows down */
    ANVIL_ARCH_M68K,         /* Motorola 68000 family and ColdFire, 32-bit, big-endian, stack grows down */
    ANVIL_ARCH_COUNT
} anvil_arch_t;

/* Output format */
typedef enum {
    ANVIL_OUTPUT_ASM         /* Assembly text output */
} anvil_output_t;

/* Assembly syntax for mainframe */
typedef enum {
    ANVIL_SYNTAX_DEFAULT,    /* Default for architecture */
    ANVIL_SYNTAX_HLASM,      /* IBM HLASM for mainframes */
    ANVIL_SYNTAX_GAS         /* GNU Assembler syntax */
} anvil_syntax_t;

/* Endianness */
typedef enum {
    ANVIL_ENDIAN_LITTLE,
    ANVIL_ENDIAN_BIG
} anvil_endian_t;

/* Stack growth direction */
typedef enum {
    ANVIL_STACK_DOWN,        /* Stack grows toward lower addresses (x86) */
    ANVIL_STACK_UP           /* Stack grows toward higher addresses (mainframe) */
} anvil_stack_dir_t;

/* Floating-point format */
typedef enum {
    ANVIL_FP_UNSPECIFIED = -1, /* No target-selected floating-point format */
    ANVIL_FP_IEEE754,        /* IEEE 754 (x86, x86-64, PowerPC, z/Architecture) */
    ANVIL_FP_HFP,            /* IBM Hexadecimal Floating Point (S/370, S/390) */
    ANVIL_FP_HFP_IEEE        /* HFP with IEEE 754 support (z/Architecture, some S/390) */
} anvil_fp_format_t;

/* Decimal storage format (doc/IR.md, "Decimal types") */
typedef enum {
    ANVIL_DECIMAL_PACKED,      /* Two digits a byte, then a sign nibble (C plus, D minus; F unsigned) */
    ANVIL_DECIMAL_ZONED,       /* A digit a byte in IBM's zones (F), the last byte's zone the sign (C, D; F unsigned) */
    ANVIL_DECIMAL_ZONED_ASCII  /* A digit a byte as ASCII's digits (zone 3), the last byte's zone 7 for minus */
} anvil_decimal_encoding_t;

/* OS ABI / Platform variant */
typedef enum {
    ANVIL_ABI_DEFAULT,       /* Default for architecture */
    ANVIL_ABI_SYSV,          /* System V ABI (Linux, BSD) */
    ANVIL_ABI_DARWIN,        /* Darwin/macOS (Mach-O, underscore prefix) */
    ANVIL_ABI_WIN64,         /* Windows x64 ABI */
    ANVIL_ABI_MVS,           /* IBM MVS and z/OS: ANVIL's arena linkage (calls among ANVIL code alone) */
    ANVIL_ABI_MVS_OS         /* IBM MVS and z/OS: the standard OS linkage of chained save areas and parameter lists (doc/MAINFRAME.md) */
    /* A linkage added after the last moves the library's count with it (ANVIL_ABI_COUNT). */
} anvil_abi_t;

/* How generated code reaches symbols.  STATIC: absolute or PC-relative
 * addresses resolved at link time.  PIE: a position-independent
 * executable (symbols it does not define go through the GOT, calls to them
 * through the PLT).  PIC: a shared object (every symbol another module could
 * preempt goes through the GOT/PLT).  DEFAULT: the target's convention
 * (Mach-O is always PIE). */
typedef enum {
    ANVIL_RELOC_DEFAULT = 0,
    ANVIL_RELOC_STATIC,
    ANVIL_RELOC_PIE,
    ANVIL_RELOC_PIC
} anvil_reloc_model_t;

/* Data types */
typedef enum {
    ANVIL_TYPE_VOID,
    ANVIL_TYPE_I1,
    ANVIL_TYPE_I8,
    ANVIL_TYPE_I16,
    ANVIL_TYPE_I32,
    ANVIL_TYPE_I64,
    ANVIL_TYPE_U8,
    ANVIL_TYPE_U16,
    ANVIL_TYPE_U32,
    ANVIL_TYPE_U64,
    ANVIL_TYPE_F32,
    ANVIL_TYPE_F64,
    ANVIL_TYPE_DECIMAL,
    ANVIL_TYPE_PTR,
    ANVIL_TYPE_STRUCT,
    ANVIL_TYPE_ARRAY,
    ANVIL_TYPE_FUNC,
    ANVIL_TYPE_VECTOR
} anvil_type_kind_t;

/* IEEE-754 comparison predicates. Ordered predicates are false on NaN;
 * unordered predicates are true when either operand is NaN. */
typedef enum {
    ANVIL_FCMP_FALSE,
    ANVIL_FCMP_OEQ,
    ANVIL_FCMP_OGT,
    ANVIL_FCMP_OGE,
    ANVIL_FCMP_OLT,
    ANVIL_FCMP_OLE,
    ANVIL_FCMP_ONE,
    ANVIL_FCMP_ORD,
    ANVIL_FCMP_UEQ,
    ANVIL_FCMP_UGT,
    ANVIL_FCMP_UGE,
    ANVIL_FCMP_ULT,
    ANVIL_FCMP_ULE,
    ANVIL_FCMP_UNE,
    ANVIL_FCMP_UNO,
    ANVIL_FCMP_TRUE
} anvil_fcmp_pred_t;

/* IR Operations */
typedef enum {
    /* Arithmetic */
    ANVIL_OP_ADD,
    ANVIL_OP_SUB,
    ANVIL_OP_MUL,
    ANVIL_OP_SDIV,           /* Signed division */
    ANVIL_OP_UDIV,           /* Unsigned division */
    ANVIL_OP_SMOD,           /* Signed modulo */
    ANVIL_OP_UMOD,           /* Unsigned modulo */
    ANVIL_OP_NEG,
    
    /* Bitwise */
    ANVIL_OP_AND,
    ANVIL_OP_OR,
    ANVIL_OP_XOR,
    ANVIL_OP_NOT,
    ANVIL_OP_SHL,            /* Shift left */
    ANVIL_OP_SHR,            /* Shift right (logical) */
    ANVIL_OP_SAR,            /* Shift right (arithmetic) */
    
    /* Comparison */
    ANVIL_OP_CMP_EQ,
    ANVIL_OP_CMP_NE,
    ANVIL_OP_CMP_LT,
    ANVIL_OP_CMP_LE,
    ANVIL_OP_CMP_GT,
    ANVIL_OP_CMP_GE,
    ANVIL_OP_CMP_ULT,        /* Unsigned less than */
    ANVIL_OP_CMP_ULE,
    ANVIL_OP_CMP_UGT,
    ANVIL_OP_CMP_UGE,
    
    /* Memory */
    ANVIL_OP_LOAD,
    ANVIL_OP_STORE,
    ANVIL_OP_ALLOCA,         /* Stack allocation */
    ANVIL_OP_GEP,            /* Typed aggregate/pointer address walk */
    ANVIL_OP_STRUCT_GEP,     /* Get struct field pointer (fixed offset) */
    
    /* Control flow */
    ANVIL_OP_BR,             /* Unconditional branch */
    ANVIL_OP_BR_COND,        /* Conditional branch */
    ANVIL_OP_CALL,
    ANVIL_OP_RET,
    ANVIL_OP_SWITCH,
    
    /* Type conversion */
    ANVIL_OP_TRUNC,          /* Truncate */
    ANVIL_OP_ZEXT,           /* Zero extend */
    ANVIL_OP_SEXT,           /* Sign extend */
    ANVIL_OP_FPTRUNC,
    ANVIL_OP_FPEXT,
    ANVIL_OP_FPTOSI,
    ANVIL_OP_FPTOUI,
    ANVIL_OP_SITOFP,
    ANVIL_OP_UITOFP,
    ANVIL_OP_PTRTOINT,
    ANVIL_OP_INTTOPTR,
    ANVIL_OP_BITCAST,
    
    /* Floating-point arithmetic */
    ANVIL_OP_FADD,           /* FP add */
    ANVIL_OP_FSUB,           /* FP subtract */
    ANVIL_OP_FMUL,           /* FP multiply */
    ANVIL_OP_FDIV,           /* FP divide */
    ANVIL_OP_FNEG,           /* FP negate */
    ANVIL_OP_FABS,           /* FP absolute value */
    ANVIL_OP_FCMP,           /* FP compare */
    
    /* Misc */
    ANVIL_OP_PHI,
    ANVIL_OP_SELECT,
    ANVIL_OP_NOP,
    ANVIL_OP_VA_START,       /* Address of the first unnamed argument */
    ANVIL_OP_ATOMIC_LOAD,
    ANVIL_OP_ATOMIC_STORE,
    ANVIL_OP_ATOMIC_RMW,
    ANVIL_OP_ATOMIC_CMPXCHG,
    ANVIL_OP_ATOMIC_FENCE,

    /* Vectors */
    ANVIL_OP_SPLAT,          /* Scalar copied into every lane of a vector */
    /* Reductions: every lane of a vector combined into one lane-typed
     * value (anvil_op_is_reduction). */
    ANVIL_OP_REDUCE_OR,      /* Bitwise OR of the lanes of an integer vector */
    ANVIL_OP_REDUCE_ADD,     /* Wrapping sum of integer lanes */
    ANVIL_OP_REDUCE_AND,
    ANVIL_OP_REDUCE_XOR,
    ANVIL_OP_REDUCE_MUL,     /* Wrapping product of integer lanes */
    ANVIL_OP_REDUCE_SMIN,    /* Signed minimum of integer lanes */
    ANVIL_OP_REDUCE_SMAX,
    ANVIL_OP_REDUCE_UMIN,    /* Unsigned minimum of integer lanes */
    ANVIL_OP_REDUCE_UMAX,
    ANVIL_OP_REDUCE_FADD,    /* Sum of FP lanes in an unspecified order */
    ANVIL_OP_FMA,            /* a * b + c rounded once (FP scalars or vectors) */
    ANVIL_OP_FSQRT,          /* IEEE square root, correctly rounded (FP scalars or vectors) */
    ANVIL_OP_UMULH,          /* High half of the double-width unsigned product */
    ANVIL_OP_SMULH,          /* High half of the double-width signed product */
    /* acc + the zero/sign-extended lanes of a narrower vector of the same
     * size, summed in groups into acc's lanes (anvil_build_accumulate). */
    ANVIL_OP_ACCUM_ZEXT,
    ANVIL_OP_ACCUM_SEXT,
    /* Saturating integer arithmetic: the exact result clamped to the
     * type's range, unsigned or signed (anvil_build_saturating). */
    ANVIL_OP_ADD_SAT_U,
    ANVIL_OP_ADD_SAT_S,
    ANVIL_OP_SUB_SAT_U,
    ANVIL_OP_SUB_SAT_S,
    ANVIL_OP_ROTL,           /* Rotate left by an amount taken modulo the width */
    /* Bit counting and byte order (integers; the counts of a zero operand
     * are its width). */
    ANVIL_OP_CTPOP,          /* Number of one bits */
    ANVIL_OP_CTLZ,           /* Number of zero bits above the highest one bit */
    ANVIL_OP_CTTZ,           /* Number of zero bits below the lowest one bit */
    ANVIL_OP_BSWAP,          /* Bytes in reverse order (16, 32 or 64 bits) */
    /* Operations on ranges of bytes (anvil_build_mem_copy...; doc/IR.md,
     * "Block Memory Operations"). */
    ANVIL_OP_MEM_COPY,       /* Copies a range to itself or one it does not overlap */
    ANVIL_OP_MEM_MOVE,       /* Copies a range to one it may overlap */
    ANVIL_OP_MEM_FILL,       /* Sets every byte of a range to one value */
    ANVIL_OP_MEM_COMPARE,    /* Orders two ranges by their first differing byte */
    /* Lanes changing width (anvil_build_widen, anvil_build_narrow): each
     * lane converted by the instruction's lane_cast.  WIDEN_LOW/HIGH take
     * the low or high half of a vector's lanes into lanes twice as wide;
     * NARROW joins two vectors' lanes into lanes half as wide. */
    ANVIL_OP_WIDEN_LOW,
    ANVIL_OP_WIDEN_HIGH,
    ANVIL_OP_NARROW,
    /* Integer minimum and maximum, signed or unsigned (anvil_build_min_max). */
    ANVIL_OP_SMIN,
    ANVIL_OP_SMAX,
    ANVIL_OP_UMIN,
    ANVIL_OP_UMAX,
    /* acc + the products of two narrower vectors' lanes, both zero- or both
     * sign-extended, or the first zero- and the second sign-extended, each
     * product summed into some lane of acc (anvil_build_dot_accumulate). */
    ANVIL_OP_DOT_ZEXT,
    ANVIL_OP_DOT_SEXT,
    ANVIL_OP_DOT_ZEXT_SEXT,
    /* Vector accesses of some lanes (anvil_build_masked_load/store): the
     * first `count` lanes (an integer control) or those whose lane-mask
     * lane is all ones (a vector control); the other lanes touch no
     * memory and a load gives them zero. */
    ANVIL_OP_MASKED_LOAD,
    ANVIL_OP_MASKED_STORE,
    ANVIL_OP_ABS,            /* Integer absolute value; the most negative value is itself */

    /* The stack's current extent, and its return to one saved earlier
     * (anvil_build_stack_save, anvil_build_stack_restore). */
    ANVIL_OP_STACK_SAVE,
    ANVIL_OP_STACK_RESTORE,

    ANVIL_OP_COUNT
} anvil_op_t;

typedef enum {
    ANVIL_ORDER_RELAXED,
    ANVIL_ORDER_ACQUIRE,
    ANVIL_ORDER_RELEASE,
    ANVIL_ORDER_ACQ_REL,
    ANVIL_ORDER_SEQ_CST
} anvil_memory_order_t;

typedef enum {
    ANVIL_ATOMIC_EXCHANGE,
    ANVIL_ATOMIC_ADD,
    ANVIL_ATOMIC_SUB,
    ANVIL_ATOMIC_AND,
    ANVIL_ATOMIC_OR,
    ANVIL_ATOMIC_XOR,
    ANVIL_ATOMIC_RMW_COUNT
} anvil_atomic_rmw_t;

typedef struct {
    anvil_memory_order_t order;
    anvil_memory_order_t failure_order;
    anvil_atomic_rmw_t rmw;
} anvil_atomic_info_t;

/* Atomic storage must be aligned to its size. Scalar integer and pointer
 * objects are supported; I1 and aggregate atomics require frontend expansion.
 * RMW and strong compare-exchange return the previous value. A failed compare
 * does not write the object; callers may compare the result with expected.
 * Consume may be represented conservatively as acquire. */
bool anvil_atomic_is_lock_free(anvil_ctx_t *ctx, anvil_type_t *type);
anvil_value_t *anvil_build_atomic_load(anvil_ctx_t *ctx, anvil_value_t *pointer, anvil_memory_order_t order, const char *name);
bool anvil_build_atomic_store(anvil_ctx_t *ctx, anvil_value_t *value, anvil_value_t *pointer, anvil_memory_order_t order);
anvil_value_t *anvil_build_atomic_rmw(anvil_ctx_t *ctx, anvil_atomic_rmw_t operation, anvil_value_t *pointer, anvil_value_t *value, anvil_memory_order_t order, const char *name);
anvil_value_t *anvil_build_atomic_cmpxchg(anvil_ctx_t *ctx, anvil_value_t *pointer, anvil_value_t *expected, anvil_value_t *desired,
                                       anvil_memory_order_t success, anvil_memory_order_t failure, const char *name);
bool anvil_build_atomic_fence(anvil_ctx_t *ctx, anvil_memory_order_t order);

/* Calling conventions */
typedef enum {
    ANVIL_CC_DEFAULT,        /* Default for target */
    ANVIL_CC_CDECL,          /* C calling convention */
    ANVIL_CC_STDCALL,        /* Windows stdcall */
    ANVIL_CC_FASTCALL,       /* Fastcall */
    ANVIL_CC_SYSV,           /* System V AMD64 ABI */
    ANVIL_CC_WIN64,          /* Windows x64 */
    ANVIL_CC_MVS,            /* MVS linkage (mainframe): the arena's; under ANVIL_ABI_MVS_OS the same as ANVIL_CC_MVS_OS */
    ANVIL_CC_MVS_OS,         /* OS linkage, a list of the arguments' values (GCCMVS, PDPCLIB, JCC, Metal C) */
    ANVIL_CC_MVS_OS_REF      /* OS linkage, a list of addresses, the last flagged: a pointer argument by reference, another by content (COBOL, PL/I) */
    /* A convention added after the last moves the library's count with it (ANVIL_CC_COUNT). */
} anvil_cc_t;

/* Linkage types */
typedef enum {
    ANVIL_LINK_INTERNAL,     /* Internal/static linkage */
    ANVIL_LINK_EXTERNAL,     /* External linkage */
    ANVIL_LINK_WEAK,         /* Weak linkage */
    ANVIL_LINK_COMMON        /* Common linkage */
} anvil_linkage_t;

/* Architecture properties (read-only).  stack_dir, fp_format, abi and
 * syntax are those of the default ABI; another ABI may differ (the context's
 * own: anvil_ctx_get_fp_format, anvil_ctx_get_abi). */
typedef struct {
    anvil_arch_t arch;
    const char *name;
    int ptr_size;            /* Pointer size in bytes */
    int addr_bits;           /* Address bits (24, 31, 32, 64) */
    int word_size;           /* Native word size in bytes */
    /* The architecture's register counts; passes weigh pressure against
     * the CPU's (anvil_backend_ops_t.register_count). */
    int num_gpr;             /* Number of general purpose registers */
    int num_fpr;             /* Number of floating point registers */
    anvil_endian_t endian;
    anvil_stack_dir_t stack_dir;
    anvil_fp_format_t fp_format; /* Floating-point format */
    anvil_abi_t abi;         /* OS ABI / platform variant */
    bool has_condition_codes;
    bool has_delay_slots;
    unsigned fp_formats;     /* ANVIL_FP_FORMAT_BIT of each format offered */
    anvil_cpu_features_t ieee_features; /* CPU features the IEEE formats need */
    /* CPU features under which floating loads, stores and register copies
     * keep every bit pattern, a signalling NaN included (0: always).
     * Without them a load may convert into a wider register format, and a
     * floating value keeps only bits that floating operations produce. */
    anvil_cpu_features_t exact_float_features;
    /* CPU features under which they do not, whatever else the CPU has (0:
     * none): a unit whose loads convert into a register format of its own
     * and quiet a signalling NaN there. */
    anvil_cpu_features_t inexact_float_features;
    /* Memory protection granularity in bytes (a power of two; the page or
     * storage-key block size): an access within one aligned block of this
     * size cannot fault when another byte of the block is accessible.  0
     * when not known; optimizations that read ahead are then off. */
    size_t access_fault_granularity;
    /* Address forms of loads and stores, for passes that shape address
     * arithmetic: bit k of index_scales says base + index * 2^k folds into
     * an access of any width; index_scale_access says base + index * the
     * access's own size does; address_increments holds the
     * ANVIL_ADDRESS_*_INCREMENT forms that also update the base.
     * index_scale_features[k], when not 0, are the CPU features with which
     * index * 2^k folds as well: anvil_ctx_get_arch_info answers for the
     * context's CPU, anvil_arch_get_info for any model. */
    uint8_t index_scales;
    anvil_cpu_features_t index_scale_features[4];
    bool index_scale_access;
    uint8_t address_increments;
    uint8_t address_increment_bytes;  /* the widest access with those forms */
    /* A counter counting down to zero is decremented, tested and branched
     * on by one instruction (a counter register or branch on count): a
     * loop whose index only counts needs no add and compare of its own. */
    bool counter_branches;
    /* A 32-bit integer operation leaves the 64-bit register zero above
     * its result: an unsigned word widens for nothing. */
    bool narrow_results_zero_extended;
    /* No protection lets a store write where a load may not read (page
     * tables and protection keys have no write-only access): a store
     * faults wherever a load of its bytes would. */
    bool writes_imply_reads;
    /* The assembly syntax the architecture prints under its default ABI
     * (anvil_backend_ops_t.abi_syntax: under another). */
    anvil_syntax_t syntax;
    /* The ABI alignment of 64-bit integers and doubles (their size is the
     * preferred one). */
    uint8_t wide_scalar_align;
    /* Where hot loop headers are aligned, in bytes, when the CPU model
     * prefers nothing of its own (1: not aligned). */
    uint8_t loop_align;
    /* The largest ABI alignment of any scalar (0: each scalar's own size,
     * or wide_scalar_align for 64-bit ones). */
    uint8_t max_scalar_align;
    /* A scalar load or store wider than a byte faults (or traps to the
     * operating system's alignment handler, slowly) at an address that is
     * not a multiple of the smaller of its size and aligned_access_bytes
     * (a power of two; 0: at no address), unless the CPU has every feature of
     * misaligned_access_features (when not 0): anvil_ctx_get_arch_info
     * answers for the context's CPU, anvil_arch_get_info for the family's
     * least capable model.  Where accesses may be at any address, packed
     * members are accessed whole and bytes loaded one by one from
     * consecutive addresses may become one load. */
    uint8_t aligned_access_bytes;
    anvil_cpu_features_t misaligned_access_features;
    /* Calling conventions: under the ABIs in `abis` (ANVIL_ABI_BIT), the
     * default convention and those in `synonyms` (ANVIL_CC_BIT) mean `cc`,
     * those in `own` stay what they are, and any other is refused. */
    struct {
        unsigned abis;
        anvil_cc_t cc;
        unsigned synonyms;
        unsigned own;
    } cc_rules[3];
} anvil_arch_info_t;

#define ANVIL_ABI_BIT(abi) (1u << (abi))
#define ANVIL_CC_BIT(cc) (1u << (cc))

/* base += displacement, then the access at the new base. */
#define ANVIL_ADDRESS_PRE_INCREMENT 1u
/* The access at base, then base += displacement. */
#define ANVIL_ADDRESS_POST_INCREMENT 2u

#define ANVIL_FP_FORMAT_BIT(format) (1u << (unsigned)(format))

/* Error codes */
typedef enum {
    ANVIL_OK = 0,
    ANVIL_ERR_NOMEM,
    ANVIL_ERR_INVALID_ARG,
    ANVIL_ERR_INVALID_TYPE,
    ANVIL_ERR_INVALID_OP,
    ANVIL_ERR_NO_TARGET,
    ANVIL_ERR_NO_BACKEND,
    ANVIL_ERR_CODEGEN,
    ANVIL_ERR_IO
} anvil_error_t;

/* ============================================================================
 * Context API
 * ============================================================================ */

/* Create a new anvil context */
anvil_ctx_t *anvil_ctx_create(void);

/* Atomically create a context configured for the requested target.  NULL
 * on failure; `error`, when not NULL, receives ANVIL_OK or why it failed
 * (ANVIL_ERR_INVALID_ARG for an unknown architecture, ANVIL_ERR_NOMEM, or
 * what anvil_ctx_set_target returned: ANVIL_ERR_NO_BACKEND, ...), since no
 * context is left to read an error from. */
anvil_ctx_t *anvil_ctx_create_for_target(anvil_arch_t arch, anvil_error_t *error);

/* Destroy context and free all resources */
void anvil_ctx_destroy(anvil_ctx_t *ctx);

/* Set target architecture */
anvil_error_t anvil_ctx_set_target(anvil_ctx_t *ctx, anvil_arch_t arch);

/* Get current target architecture */
anvil_arch_t anvil_ctx_get_target(anvil_ctx_t *ctx);

/* True only after a target and its backend/layout were initialized atomically. */
bool anvil_ctx_has_target(const anvil_ctx_t *ctx);

/* Set output format */
anvil_error_t anvil_ctx_set_output(anvil_ctx_t *ctx, anvil_output_t output);

/* Set assembly syntax */
anvil_error_t anvil_ctx_set_syntax(anvil_ctx_t *ctx, anvil_syntax_t syntax);

/* Set OS ABI / platform variant */
anvil_error_t anvil_ctx_set_abi(anvil_ctx_t *ctx, anvil_abi_t abi);

/* Get current OS ABI */
anvil_abi_t anvil_ctx_get_abi(anvil_ctx_t *ctx);
/* Selects the relocation model; rejected when the target (for its ABI)
 * cannot produce it. */
anvil_error_t anvil_ctx_set_reloc_model(anvil_ctx_t *ctx, anvil_reloc_model_t model);
/* The effective model: the one set, or the target's default. */
anvil_reloc_model_t anvil_ctx_get_reloc_model(anvil_ctx_t *ctx);

/* Set floating-point format (for architectures that support multiple formats) */
anvil_error_t anvil_ctx_set_fp_format(anvil_ctx_t *ctx, anvil_fp_format_t fp_format);

/* Get current floating-point format */
anvil_fp_format_t anvil_ctx_get_fp_format(anvil_ctx_t *ctx);

/* The floating-point environment setting functions created from now on
 * take (anvil_func_set_fp_environment_access); not accessed by default.
 * ANVIL_ERR_INVALID_ARG without a context. */
anvil_error_t anvil_ctx_set_fp_environment_access(anvil_ctx_t *ctx, bool accessed);

/* The bytes of `value` as a floating-point number of `size` bytes (4 or 8)
 * in the target's format (anvil_ctx_get_fp_format) and byte order, for a
 * front end that lays out data itself: IEEE 754 binary32 (`value` rounded
 * to it) or binary64, or under ANVIL_FP_HFP IBM hexadecimal floating point
 * short or long, rounded to nearest from `value` once (below HFP's smallest
 * magnitude, about 5.4e-79, its true zero).  A value HFP cannot hold (an
 * infinity, a NaN, a magnitude past about 7.2e75) becomes the largest
 * magnitude of its sign, as code generation makes a constant of code or
 * data; anvil_ctx_float_fits tells which.  ANVIL_ERR_INVALID_ARG for
 * another size. */
anvil_error_t anvil_ctx_encode_float(anvil_ctx_t *ctx, double value, size_t size, unsigned char *out);
/* Whether the target's floating-point format of `size` bytes (4 or 8)
 * holds `value`, rounded to it: false for a finite value past its largest
 * magnitude (1e40 as an IEEE binary32, 1e76 as HFP) and, under ANVIL_FP_HFP,
 * for an infinity or a NaN, which HFP lacks.  A front end diagnoses such a
 * constant (C11 6.4.4p2); code generation and anvil_ctx_encode_float give
 * the largest magnitude of its sign. */
bool anvil_ctx_float_fits(anvil_ctx_t *ctx, double value, size_t size);
/* `value` rounded once to the target's floating-point format of `size`
 * bytes (4 or 8; another size leaves it), as anvil_ctx_encode_float
 * encodes it: a value the format cannot hold is its largest magnitude of
 * the sign under HFP (a NaN the positive one; HFP long's largest has more
 * bits than a double, so it is 2^252, which encodes back to it), an
 * infinity under IEEE.  IEEE 754 before a target is selected.  For a front
 * end folding constants in the target's format. */
double anvil_ctx_round_float(anvil_ctx_t *ctx, double value, size_t size);

/* Get architecture info, for the context's CPU (valid until its target or
 * CPU changes) */
const anvil_arch_info_t *anvil_ctx_get_arch_info(anvil_ctx_t *ctx);
const anvil_data_layout_t *anvil_ctx_get_data_layout(const anvil_ctx_t *ctx);
/* The largest alignment the target gives an object on the stack and a
 * global object (anvil_backend_ops_t.max_stack_alignment and
 * .max_global_alignment; the largest natural alignment when the target does
 * not say): a front end diagnoses a larger requested one. */
size_t anvil_ctx_max_stack_alignment(anvil_ctx_t *ctx);
size_t anvil_ctx_max_global_alignment(anvil_ctx_t *ctx);

/* Get architecture info without context (for early initialization) */
const anvil_arch_info_t *anvil_arch_get_info(anvil_arch_t arch);
/* Whether base + index * `scale` folds into an access on a CPU with
 * `features` (index_scales and index_scale_features). */
bool anvil_arch_index_scale_folds(const anvil_arch_info_t *info, anvil_cpu_features_t features, unsigned scale);

/* Get last error message */
const char *anvil_ctx_get_error(anvil_ctx_t *ctx);
/* A short description of an error code ("out of memory", ...). */
const char *anvil_error_string(anvil_error_t error);
anvil_error_t anvil_ctx_get_last_error(anvil_ctx_t *ctx);
void anvil_ctx_clear_error(anvil_ctx_t *ctx);

/* Set CPU model for target-specific code generation */
anvil_error_t anvil_ctx_set_cpu(anvil_ctx_t *ctx, anvil_cpu_model_t cpu);

/* Set the CPU model and features by name: "model", "model+feature+nofeature..."
 * or "+feature..." (the current model; the model is the longest part before
 * a '+' that names one).  Names are those of anvil_cpu_model_lookup and
 * anvil_cpu_feature_lookup.  A named model starts from its own feature set
 * (earlier changes are dropped); the features then apply in order, each as
 * anvil_ctx_enable_feature or anvil_ctx_disable_feature.  Nothing
 * changes when a part is unknown (ANVIL_ERR_INVALID_ARG, the context's
 * error names it). */
anvil_error_t anvil_ctx_set_cpu_by_name(anvil_ctx_t *ctx, const char *name);

/* Get current CPU model */
anvil_cpu_model_t anvil_ctx_get_cpu(anvil_ctx_t *ctx);

/* Get CPU features for current CPU model */
anvil_cpu_features_t anvil_ctx_get_cpu_features(anvil_ctx_t *ctx);

/* Check if a specific feature is available */
bool anvil_ctx_has_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature);

/* Manually enable/disable specific features (overrides CPU model defaults);
 * a target mode's own feature (64-bit mode) and what it needs are never
 * disabled in that mode (ANVIL_ERR_INVALID_ARG). */
anvil_error_t anvil_ctx_enable_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature);
anvil_error_t anvil_ctx_disable_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature);

/* The widest vectors, in bytes, the vectorizers may form (as a C compiler's
 * -mprefer-vector-width): 0, the default, leaves the width to the target's
 * tuning (preferred_vector_bytes); a power of two replaces the tuning, up
 * to the widest vector the CPU runs (widest_vector_bytes), so it may widen
 * as well as narrow (anvil_vector_preferred_bytes).  Vector types a front
 * end builds itself are not limited. */
anvil_error_t anvil_ctx_set_vector_width_limit(anvil_ctx_t *ctx, size_t bytes);
size_t anvil_ctx_get_vector_width_limit(anvil_ctx_t *ctx);

/* Get CPU model name as string */
const char *anvil_cpu_model_name(anvil_cpu_model_t cpu);

/* CPU model by its name (as anvil_cpu_model_name spells it, e.g. "power7",
 * "pentium4", "z13") among those that run code for `arch` (names repeat
 * across families: "g4" is a PowerPC and an S/390 model); false when none
 * matches. */
bool anvil_cpu_model_lookup(anvil_arch_t arch, const char *name, anvil_cpu_model_t *cpu);

/* Get default CPU model for an architecture */
anvil_cpu_model_t anvil_arch_default_cpu(anvil_arch_t arch);
/* Every feature bit of the architecture family of `arch` that `arch` has
 * (a feature some modes of the family lack is left out of theirs): the
 * bits anvil_ctx_enable_feature accepts there. */
anvil_cpu_features_t anvil_cpu_arch_feature_mask(anvil_arch_t arch);
/* A feature `arch` has by its name (as clang and GCC spell it where they
 * have one), and a feature's name; false / NULL when there is none. */
bool anvil_cpu_feature_lookup(anvil_arch_t arch, const char *name, anvil_cpu_features_t *feature);
const char *anvil_cpu_feature_name(anvil_arch_t arch, anvil_cpu_features_t feature);

/* Get features for a specific CPU model */
anvil_cpu_features_t anvil_cpu_model_features(anvil_cpu_model_t cpu);
/* The scheduling model of a CPU model (anvil_cpu.h); NULL for the generic
 * models and the architecture levels, which are never scheduled. */
const anvil_sched_model_t *anvil_cpu_sched_model(anvil_cpu_model_t cpu);

/* Instruction scheduling of the MachineIR, before register allocation
 * and, for a CPU model that issues in order, after it (doc/BACKENDS.md,
 * "Instruction Scheduling"). */
typedef enum {
    /* From ANVIL_OPT_STANDARD (-O2), for a CPU model that issues in order. */
    ANVIL_SCHEDULE_DEFAULT = 0,
    /* Never: every block keeps the order the lowering gave it. */
    ANVIL_SCHEDULE_OFF,
    /* For every CPU model with a scheduling model, at every level. */
    ANVIL_SCHEDULE_ALWAYS
} anvil_schedule_mode_t;
anvil_error_t anvil_ctx_set_scheduling(anvil_ctx_t *ctx, anvil_schedule_mode_t mode);
anvil_schedule_mode_t anvil_ctx_get_scheduling(anvil_ctx_t *ctx);

/* ============================================================================
 * Module API
 * ============================================================================ */

/* Create a new module */
anvil_module_t *anvil_module_create(anvil_ctx_t *ctx, const char *name);

/* Destroy a module */
void anvil_module_destroy(anvil_module_t *mod);

/* Add a global variable */
anvil_value_t *anvil_module_add_global(anvil_module_t *mod, const char *name,
                                        anvil_type_t *type, anvil_linkage_t linkage);

/* Add an external declaration */
anvil_value_t *anvil_module_add_extern(anvil_module_t *mod, const char *name,
                                        anvil_type_t *type);
anvil_value_t *anvil_module_declare_global(anvil_module_t *mod,
                                            const char *name,
                                            anvil_type_t *type,
                                            anvil_linkage_t linkage);

/* Unified global/function symbol namespace. Lookup is average O(1);
 * enumeration uses stable insertion order for the module lifetime. */
anvil_value_t *anvil_module_lookup_symbol(const anvil_module_t *mod,
                                           const char *name);
size_t anvil_module_symbol_count(const anvil_module_t *mod);
anvil_value_t *anvil_module_symbol_at(const anvil_module_t *mod, size_t index);

/* The routine code generation calls for a block memory operation
 * (ANVIL_OP_MEM_COPY, _MOVE, _FILL or _COMPARE) where the target prefers a
 * call to its own instructions or the shared expansion (doc/IR.md, "Block
 * Memory Operations"); NULL, the default, removes it, and the operation is
 * then always performed inline.  Copy and move routines take the
 * destination, the source and the size, fill routines the destination, the
 * byte value zero-extended to an i32 and the size, compare routines both
 * pointers and the size and return an i32 ordered as anvil_build_mem_compare's
 * result; each pointer an i8 pointer and the size an unsigned integer of the
 * pointer's width; a copy, move or fill routine's result is ignored, and a
 * copy routine takes a range copied onto itself (anvil_build_mem_copy).  A
 * function of that name the module declares keeps its own type when it has
 * that shape, and none is called from the function of its own name.  False
 * for another operation, a name that is no assembler symbol or no memory. */
bool anvil_module_set_mem_routine(anvil_module_t *mod, anvil_op_t operation, const char *name);
const char *anvil_module_get_mem_routine(const anvil_module_t *mod, anvil_op_t operation);

/* Generate code for the module */
anvil_error_t anvil_module_codegen(anvil_module_t *mod, char **output, size_t *len);

/* Write generated code to file */
anvil_error_t anvil_module_write(anvil_module_t *mod, const char *filename);

/* Verify source-level IR invariants before optimization/code generation. */
bool anvil_module_verify(const anvil_module_t *mod, char *error, size_t error_len);
bool anvil_func_verify(const anvil_func_t *func, char *error, size_t error_len);

/* ============================================================================
 * Source locations (doc/API.md, "Source-level debug information")
 * ============================================================================ */

/* A place in the source: a file of the module's debug file table, a line
 * and a column, both counted from 1.  File 0 is no location (its line and
 * column are 0); a line or column of 0 in a file is not known. */
typedef struct anvil_debug_loc {
    unsigned file;
    unsigned line;
    unsigned column;
} anvil_debug_loc_t;

/* Adds a source file to the module's debug file table and returns its
 * number (from 1); the same name and directory give the same number.
 * `directory` (NULL: none) is where a relative `name` is found.  0 when
 * `name` is NULL or empty, or memory runs out. */
unsigned anvil_module_add_debug_file(anvil_module_t *mod, const char *name, const char *directory);
size_t anvil_module_debug_file_count(const anvil_module_t *mod);
/* File `file`'s name and directory (NULL: none); false for a number the
 * table does not hold. */
bool anvil_module_debug_file(const anvil_module_t *mod, unsigned file, const char **name, const char **directory);

/* The builder's current location: every instruction built afterwards takes
 * it until it changes or is cleared (file 0 clears it).  The optimizer and
 * code generation do not use it: what they create takes the location of
 * the instruction it replaces or expands. */
void anvil_set_debug_loc(anvil_ctx_t *ctx, unsigned file, unsigned line, unsigned column);
void anvil_clear_debug_loc(anvil_ctx_t *ctx);
anvil_debug_loc_t anvil_get_debug_loc(const anvil_ctx_t *ctx);

/* An instruction's location; for a value, that of the instruction defining
 * it (no location for any other value). */
anvil_debug_loc_t anvil_instr_get_debug_loc(const anvil_instr_t *instr);
anvil_debug_loc_t anvil_value_get_debug_loc(const anvil_value_t *value);

/* Where a function is declared: the line its prologue maps to and its
 * debug entry's.  ANVIL_ERR_INVALID_ARG for a file its module does not
 * hold. */
anvil_error_t anvil_func_set_debug_loc(anvil_func_t *func, unsigned file, unsigned line, unsigned column);
anvil_debug_loc_t anvil_func_get_debug_loc(const anvil_func_t *func);

/* The source language a module's debug information names, and the producer
 * it records (NULL: "ANVIL").  NONE names no language; OTHER is a language
 * with no DWARF code: the unit names none, and the front end names the
 * language in its producer (anvil_module_set_debug_producer).  A language
 * DWARF 5 added is named in an older unit by its predecessor (C11 as C99,
 * the C++ revisions as C++, Fortran 2003 and 2008 as Fortran 95), or not at
 * all. */
typedef enum {
    ANVIL_DEBUG_LANG_NONE,
    ANVIL_DEBUG_LANG_C89,
    ANVIL_DEBUG_LANG_C99,
    ANVIL_DEBUG_LANG_C11,
    ANVIL_DEBUG_LANG_COBOL74,
    ANVIL_DEBUG_LANG_COBOL85,
    ANVIL_DEBUG_LANG_OTHER,
    ANVIL_DEBUG_LANG_CPP,
    ANVIL_DEBUG_LANG_CPP03,
    ANVIL_DEBUG_LANG_CPP11,
    ANVIL_DEBUG_LANG_CPP14,
    ANVIL_DEBUG_LANG_OBJC,
    ANVIL_DEBUG_LANG_OBJCPP,
    ANVIL_DEBUG_LANG_ADA83,
    ANVIL_DEBUG_LANG_ADA95,
    ANVIL_DEBUG_LANG_FORTRAN77,
    ANVIL_DEBUG_LANG_FORTRAN90,
    ANVIL_DEBUG_LANG_FORTRAN95,
    ANVIL_DEBUG_LANG_FORTRAN03,
    ANVIL_DEBUG_LANG_FORTRAN08,
    ANVIL_DEBUG_LANG_PASCAL83,
    ANVIL_DEBUG_LANG_MODULA2,
    ANVIL_DEBUG_LANG_MODULA3,
    ANVIL_DEBUG_LANG_PLI,
    ANVIL_DEBUG_LANG_JAVA,
    ANVIL_DEBUG_LANG_D,
    ANVIL_DEBUG_LANG_PYTHON,
    ANVIL_DEBUG_LANG_GO,
    ANVIL_DEBUG_LANG_RUST,
    ANVIL_DEBUG_LANG_SWIFT,
    ANVIL_DEBUG_LANG_OCAML,
    ANVIL_DEBUG_LANG_HASKELL,
    ANVIL_DEBUG_LANG_JULIA,
    ANVIL_DEBUG_LANG_COUNT
} anvil_debug_language_t;

anvil_error_t anvil_module_set_debug_language(anvil_module_t *mod, anvil_debug_language_t language);
anvil_error_t anvil_module_set_debug_producer(anvil_module_t *mod, const char *producer);

/* Source-level types, for debug information only: they describe how a
 * debugger shows a value, not how code handles it.  A module owns its debug
 * types; a type is used only within its module.  Every constructor returns
 * NULL for a bad argument or when memory runs out, and every call refusing
 * an argument sets the context's error. */
typedef struct anvil_debug_type anvil_debug_type_t;

typedef enum {
    ANVIL_DEBUG_ENCODING_SIGNED,
    ANVIL_DEBUG_ENCODING_UNSIGNED,
    ANVIL_DEBUG_ENCODING_SIGNED_CHAR,
    ANVIL_DEBUG_ENCODING_UNSIGNED_CHAR,
    ANVIL_DEBUG_ENCODING_BOOLEAN,
    ANVIL_DEBUG_ENCODING_FLOAT,
    /* A real and an imaginary part, each a binary floating-point number of
     * half the (even) size. */
    ANVIL_DEBUG_ENCODING_COMPLEX_FLOAT,
    /* Decimal digits, two to a byte, the sign in the last half byte. */
    ANVIL_DEBUG_ENCODING_PACKED_DECIMAL,
    /* Decimal digits, one character each (a sign, when there is one, over
     * the last digit). */
    ANVIL_DEBUG_ENCODING_NUMERIC_STRING
} anvil_debug_encoding_t;

typedef enum {
    ANVIL_DEBUG_QUALIFIER_CONST,
    ANVIL_DEBUG_QUALIFIER_VOLATILE
} anvil_debug_qualifier_t;

/* Where a decimal's sign is (DWARF's DW_AT_decimal_sign).  A numeric
 * string takes any; a packed decimal's sign is the half byte after its
 * digits, NONE when it is unsigned and TRAILING_SEPARATE when signed.  The
 * values start past 0 and 1, so a `bool` passed for one is rejected. */
typedef enum {
    ANVIL_DEBUG_SIGN_NONE = 2,           /* unsigned */
    ANVIL_DEBUG_SIGN_LEADING_OVERPUNCH,  /* over the first digit */
    ANVIL_DEBUG_SIGN_TRAILING_OVERPUNCH, /* over the last digit */
    ANVIL_DEBUG_SIGN_LEADING_SEPARATE,   /* a character before the digits */
    ANVIL_DEBUG_SIGN_TRAILING_SEPARATE,  /* a character (packed: half byte) after the digits */
    ANVIL_DEBUG_SIGN_END                 /* one past the last value */
} anvil_debug_decimal_sign_t;

/* A scalar of `size_bytes` (at least 1).  The decimal encodings take their
 * digits, scale (digits after the point; negative: zeros before it) and
 * sign through anvil_debug_type_set_decimal, at most as many digits as the
 * bytes hold besides a separate sign; until then a packed decimal holds two
 * digits a byte but the sign's half byte and is signed (TRAILING_SEPARATE),
 * a numeric string a digit a byte and is unsigned, both of scale 0. */
anvil_debug_type_t *anvil_debug_type_base(anvil_module_t *mod, const char *name, size_t size_bytes, anvil_debug_encoding_t encoding);
anvil_error_t anvil_debug_type_set_decimal(anvil_debug_type_t *type, unsigned digits, int scale, anvil_debug_decimal_sign_t sign);
/* A pointer to `pointee` (NULL: to nothing in particular), the target's
 * pointer size. */
anvil_debug_type_t *anvil_debug_type_pointer(anvil_module_t *mod, anvil_debug_type_t *pointee);
/* A structure or union of `size_bytes` (NULL name: anonymous); its members
 * follow through anvil_debug_type_add_member.  One without members and of
 * size 0 is incomplete (declared, not defined) until code generation, which
 * shows it as it is then: one declared before its definition takes its
 * size through anvil_debug_type_set_size and its members once defined. */
anvil_debug_type_t *anvil_debug_type_struct(anvil_module_t *mod, const char *name, size_t size_bytes, bool is_union);
anvil_error_t anvil_debug_type_set_size(anvil_debug_type_t *aggregate, size_t size_bytes);
/* A member at `offset_bytes` (NULL name: anonymous); a bit-field when
 * `bit_size` is not 0, its first bit `bit_offset` bits past `offset_bytes`
 * in the target's bit order. */
anvil_error_t anvil_debug_type_add_member(anvil_debug_type_t *aggregate, const char *name, anvil_debug_type_t *type, size_t offset_bytes, unsigned bit_size,
                                          unsigned bit_offset);
/* An array of `count` elements (0: of unknown count). */
anvil_debug_type_t *anvil_debug_type_array(anvil_module_t *mod, anvil_debug_type_t *element, size_t count);
/* A function type: its result (NULL: none) and parameters, in order, and
 * whether it is prototyped (C's `int f()` is not; a variadic one must be,
 * refused otherwise). */
anvil_debug_type_t *anvil_debug_type_function(anvil_module_t *mod, anvil_debug_type_t *result, anvil_debug_type_t *const *params, size_t num_params,
                                              bool variadic, bool prototyped);
anvil_debug_type_t *anvil_debug_type_typedef(anvil_module_t *mod, const char *name, anvil_debug_type_t *type);
anvil_debug_type_t *anvil_debug_type_qualified(anvil_module_t *mod, anvil_debug_type_t *type, anvil_debug_qualifier_t qualifier);
/* An enumeration of `size_bytes` (1 to 8), whose values read as signed or
 * unsigned numbers of that size; they follow through
 * anvil_debug_type_add_enumerator. */
anvil_debug_type_t *anvil_debug_type_enum(anvil_module_t *mod, const char *name, size_t size_bytes, bool is_signed);
anvil_error_t anvil_debug_type_add_enumerator(anvil_debug_type_t *enumeration, const char *name, int64_t value);

/* A function's source type (a function type of its module). */
anvil_error_t anvil_func_set_debug_type(anvil_func_t *func, anvil_debug_type_t *type);
/* A source variable living in the memory `alloca` (the result of an
 * ALLOCA of a function of the module) points to, declared at
 * `file`:`line` (0: not known); `arg_no` from 1 is the function's
 * parameter it holds, 0 a local.  A variable whose memory the optimizer
 * removes is shown without a value. */
anvil_error_t anvil_debug_declare_variable(anvil_value_t *alloca, const char *name, anvil_debug_type_t *type, unsigned file, unsigned line,
                                           unsigned arg_no);
/* A source variable living in global `global` (a global variable of the
 * module), declared at `file`:`line`. */
anvil_error_t anvil_debug_declare_global(anvil_value_t *global, const char *name, anvil_debug_type_t *type, unsigned file, unsigned line);

/* ============================================================================
 * Type API
 * ============================================================================ */

/* Get primitive types */
anvil_type_t *anvil_type_void(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_i1(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_i8(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_i16(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_i32(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_i64(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_u8(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_u16(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_u32(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_u64(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_f32(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_f64(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_decimal(anvil_ctx_t *ctx,
                                  anvil_decimal_encoding_t encoding,
                                  unsigned precision,
                                  unsigned scale);
anvil_type_t *anvil_type_decimal_packed(anvil_ctx_t *ctx,
                                         unsigned precision,
                                         unsigned scale);
anvil_type_t *anvil_type_decimal_zoned(anvil_ctx_t *ctx,
                                        unsigned precision,
                                        unsigned scale);
/* A decimal without a sign: it holds a magnitude (packed sign F, zoned
 * without a sign zone).  The other constructors make signed decimals. */
anvil_type_t *anvil_type_decimal_unsigned(anvil_ctx_t *ctx,
                                          anvil_decimal_encoding_t encoding,
                                          unsigned precision,
                                          unsigned scale);
anvil_type_t *anvil_type_ptr(anvil_ctx_t *ctx, anvil_type_t *pointee);

/* Create struct type */
anvil_type_t *anvil_type_struct(anvil_ctx_t *ctx, const char *name,
                                 anvil_type_t **fields, size_t num_fields);
/* Literal structs compare structurally. Identified structs compare nominally
 * and may be obtained opaque first to form recursive pointer graphs. */
anvil_type_t *anvil_type_literal_struct(anvil_ctx_t *ctx,
                                         anvil_type_t **fields,
                                         size_t num_fields, bool packed);
anvil_type_t *anvil_type_named_struct(anvil_ctx_t *ctx, const char *name);
/* Union layout for an opaque identified struct: every member starts at
 * offset 0; the size is the largest member rounded to the largest
 * alignment.  Member addresses come from struct GEP like struct fields, and
 * target ABIs classify a by-value union from all of its members. */
bool anvil_type_union_set_body(anvil_type_t *type, anvil_type_t **members,
                               size_t num_members);
bool anvil_type_is_union(const anvil_type_t *type);
bool anvil_type_struct_set_body(anvil_type_t *type, anvil_type_t **fields,
                                size_t num_fields, bool packed);
/* The same with an alignment for each member beyond its type's (C's
 * _Alignas on a member; 0: the type's): a power of two at least the type's
 * alignment, which places the member and raises the record's alignment. */
bool anvil_type_struct_set_body_aligned(anvil_type_t *type, anvil_type_t **fields, const size_t *aligns, size_t num_fields);
bool anvil_type_union_set_body_aligned(anvil_type_t *type, anvil_type_t **members, const size_t *aligns, size_t num_members);
bool anvil_type_struct_is_identified(const anvil_type_t *type);
bool anvil_type_struct_is_opaque(const anvil_type_t *type);
bool anvil_type_struct_is_packed(const anvil_type_t *type);
const char *anvil_type_struct_name(const anvil_type_t *type);
size_t anvil_type_struct_field_count(const anvil_type_t *type);
anvil_type_t *anvil_type_struct_field_type(const anvil_type_t *type,
                                            size_t field_idx);
size_t anvil_type_struct_field_offset(const anvil_type_t *type,
                                      size_t field_idx);

/* Create array type */
anvil_type_t *anvil_type_array(anvil_ctx_t *ctx, anvil_type_t *elem, size_t count);
#define ANVIL_VECTOR_MAX_LANES 64
/* Fixed-width vectors of 2 to ANVIL_VECTOR_MAX_LANES FP or integer (not i1)
 * lanes, a power of two. Operations
 * are lane-wise: FP without reassociation or contraction, integers wrapping.
 * Storage needs element alignment; preferred alignment is the vector width.
 * Vector calling conventions are not implicit. */
anvil_type_t *anvil_type_vector(anvil_ctx_t *ctx, anvil_type_t *element, size_t lanes);
anvil_type_t *anvil_type_vector_element(anvil_type_t *type);
/* What comparing two `vector`s produces: signed integers of the lane width,
 * all ones in a lane where the comparison holds and zero elsewhere.  A
 * select with such a mask picks each lane separately. */
anvil_type_t *anvil_type_vector_mask(anvil_ctx_t *ctx, anvil_type_t *vector);
size_t anvil_type_vector_lanes(anvil_type_t *type);
/* Zero means unsupported; positive values are relative instruction costs. */
/* Operand shapes a vector operation's cost is asked for. */
typedef enum {
    ANVIL_VECTOR_SHAPE_LANES,      /* every operand is a vector */
    ANVIL_VECTOR_SHAPE_UNIFORM,    /* the last operand is one scalar for every lane (a shift count) */
    ANVIL_VECTOR_SHAPE_SCALAR,     /* the operation on single values: `type` is a scalar (FMA, FSQRT, MULH) */
    /* Widening (ACCUM_*): `type` is the result; the last operand has 2, 4
     * or 8 times its lanes, each 1/2, 1/4 or 1/8 as wide. */
    ANVIL_VECTOR_SHAPE_WIDEN2,
    ANVIL_VECTOR_SHAPE_WIDEN4,
    ANVIL_VECTOR_SHAPE_WIDEN8,
    /* The operation on a single value folded into the load of its operand
     * or the store of its result: `type` is the scalar accessed (BSWAP: a
     * byte-reversed access). */
    ANVIL_VECTOR_SHAPE_LOAD,
    ANVIL_VECTOR_SHAPE_STORE,
    /* A lane conversion (the cast's operation, `type` the result) of the
     * low or high half of a vector's lanes into lanes twice as wide, or of
     * two vectors' lanes into one of lanes half as wide (anvil_build_widen,
     * anvil_build_narrow).  A conversion between vectors of one lane count
     * and lane width is the LANES shape. */
    ANVIL_VECTOR_SHAPE_WIDEN_LOW,
    ANVIL_VECTOR_SHAPE_WIDEN_HIGH,
    ANVIL_VECTOR_SHAPE_NARROW
} anvil_vector_shape_t;

/* Whether a shape asks about single values (SCALAR, LOAD, STORE) rather
 * than vectors. */
bool anvil_vector_shape_is_scalar(anvil_vector_shape_t shape);

/* The target's cost of `operation` on vector `type` (0: no instruction for
 * it on the configured CPU), in units where a scalar operation costs 1. */
unsigned anvil_vector_operation_cost(anvil_ctx_t *ctx, anvil_op_t operation, anvil_type_t *type);
unsigned anvil_vector_shape_cost(anvil_ctx_t *ctx, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);
/* The widest vector, in bytes, the vectorizers form of `element` lanes on
 * the configured CPU: the target's preference (its preferred_vector_bytes),
 * or the context's width limit where one is set, up to the widest vector
 * the CPU runs; 0 when they form none.  They choose by cost among the
 * power-of-two widths up to it. */
size_t anvil_vector_preferred_bytes(anvil_ctx_t *ctx, anvil_type_t *element);

/* Create function type */
anvil_type_t *anvil_type_func_cc(anvil_ctx_t *ctx, anvil_type_t *ret,
                                  anvil_type_t **params, size_t num_params,
                                  bool variadic, anvil_cc_t cc);
/* Convenience constructor using the target/ABI's canonical default calling
 * convention.  DEFAULT and accepted C aliases are resolved when the type is
 * constructed, so function-type equality always includes the effective CC. */
anvil_type_t *anvil_type_func(anvil_ctx_t *ctx, anvil_type_t *ret,
                               anvil_type_t **params, size_t num_params, bool variadic);

/* Parameter attributes for passing aggregates with C by-value semantics.
 * The selected target's ABI decides the machine placement (registers, a
 * stack copy or a reference); frontends only describe the C signature. */
typedef enum {
    ANVIL_PARAM_PLAIN = 0,
    /* A ptr<T> to a struct or array passed by value.  The callee receives a
     * pointer to an object it owns and may modify.  The caller's object may
     * be passed by reference, so it must be one the callee may write (a
     * temporary copy). */
    ANVIL_PARAM_BYVAL = 1,
    /* Only as the first parameter of a function returning void: a ptr<T> to
     * the caller-owned object that receives an aggregate result.  The target
     * returns it in registers or through its hidden result-pointer rule. */
    ANVIL_PARAM_SRET = 2
} anvil_param_attr_t;

/* Function type with per-parameter attributes (NULL attrs = all plain). */
anvil_type_t *anvil_type_func_attrs(anvil_ctx_t *ctx, anvil_type_t *ret,
                                    anvil_type_t **params,
                                    const anvil_param_attr_t *attrs,
                                    size_t num_params, bool variadic,
                                    anvil_cc_t cc);
anvil_param_attr_t anvil_type_func_param_attr(const anvil_type_t *type,
                                              size_t index);
/* True when the selected target's backend implements `attr`. */
bool anvil_ctx_supports_param_attr(anvil_ctx_t *ctx, anvil_param_attr_t attr);
anvil_cc_t anvil_type_func_cc_value(const anvil_type_t *type);

/* Get type size in bytes */
size_t anvil_type_size(anvil_type_t *type);
unsigned anvil_type_bit_width(const anvil_type_t *type);

/* Get type alignment */
size_t anvil_type_align(anvil_type_t *type);
size_t anvil_type_preferred_align(anvil_type_t *type);

/* Decimal type metadata */
anvil_decimal_encoding_t anvil_type_decimal_encoding(anvil_type_t *type);
unsigned anvil_type_decimal_precision(anvil_type_t *type);
unsigned anvil_type_decimal_scale(anvil_type_t *type);
bool anvil_type_decimal_is_signed(anvil_type_t *type);

/* Type predicates; each is false for NULL. */
bool anvil_type_is_void(const anvil_type_t *type);
/* Check if type is boolean (i1) */
bool anvil_type_is_bool(const anvil_type_t *type);
bool anvil_type_is_integer(const anvil_type_t *type);
bool anvil_type_is_floating(const anvil_type_t *type);
bool anvil_type_is_signed(const anvil_type_t *type);
bool anvil_type_is_pointer(const anvil_type_t *type);
/* True when the two types are one type: an identified (named) struct only
 * equals itself, any other type compares by structure, so two constructions
 * of one pointer or function type are equal though different pointers. */
bool anvil_types_equal(const anvil_type_t *lhs, const anvil_type_t *rhs);

/* ============================================================================
 * Value API
 * ============================================================================ */

/* Get the type of a value */
anvil_type_t *anvil_value_get_type(anvil_value_t *val);
anvil_module_t *anvil_value_get_module(const anvil_value_t *val);

/* Check if value is a comparison result (boolean) */
bool anvil_value_is_bool(anvil_value_t *val);
bool anvil_value_is_const_int(anvil_value_t *val);
/* True for a module global variable (an object with static storage). */
bool anvil_value_is_global(const anvil_value_t *val);
bool anvil_value_is_const_float(anvil_value_t *val);
int64_t anvil_const_int_signed_value(anvil_value_t *val);
uint64_t anvil_const_int_unsigned_value(anvil_value_t *val);
double anvil_const_float_value(anvil_value_t *val);

/* ============================================================================
 * Function API
 * ============================================================================ */

/* Create a new function */
anvil_func_t *anvil_func_create(anvil_module_t *mod, const char *name,
                                 anvil_type_t *type, anvil_linkage_t linkage);

/* Declare an external function (no body, for linking) */
anvil_func_t *anvil_func_declare(anvil_module_t *mod, const char *name,
                                  anvil_type_t *type);
anvil_func_t *anvil_func_declare_linkage(anvil_module_t *mod,
                                          const char *name,
                                          anvil_type_t *type,
                                          anvil_linkage_t linkage);

/* Get function as a value (for use in calls) */
anvil_value_t *anvil_func_get_value(anvil_func_t *func);
/* Permit packing independent FP operations. Results keep their lane-wise
 * arithmetic (bit for bit what the scalar code computes), but the FP
 * exception flags raised may differ: their order, and the flags of lanes a
 * masked remainder computes on zeros past the loop's end.  Enabled by
 * default, as clang's -O2 vectorizes; disable it where exception flags are
 * observed (the IR does not make them observable state, doc/IR.md).  This
 * does not permit reassociation (reductions) or contraction. */
void anvil_func_set_fp_vectorization(anvil_func_t *func, bool enabled);
/* Permit reordering FP additions (a vectorized sum adds its lanes in
 * another order, so the rounding differs).  Disabled by default. */
void anvil_func_set_fp_reassociation(anvil_func_t *func, bool enabled);
/* Permit contracting a*b + c into one fused multiply-add (one rounding
 * instead of two).  Disabled by default. */
void anvil_func_set_fp_contraction(anvil_func_t *func, bool enabled);
/* Whether the function may read the floating-point environment: test the
 * exception flags its FP operations raise, change the rounding mode or
 * unmask traps (C's FENV_ACCESS).  Not accessed by default: FP operations
 * run in the default environment (round to nearest, no trap), so the
 * optimizer may compute one ahead of a branch (hoisting out of a loop, an
 * if-converted compare) or drop one whose result goes unused.  Accessed,
 * they run only where and as often as the program runs them.  A new
 * function takes the context's setting
 * (anvil_ctx_set_fp_environment_access). */
void anvil_func_set_fp_environment_access(anvil_func_t *func, bool accessed);
/* Permit tail calls: from ANVIL_OPT_BASIC, a call whose result the function
 * returns unchanged may release the frame first and jump to the callee (a
 * sibling call), and a self-recursive one may become a loop (from
 * ANVIL_OPT_STANDARD).  Enabled by default; disable it for a function whose
 * frame must stay while its calls run: one calling a routine that returns
 * twice into it, or whose frames a debugger or a run-time walks. */
void anvil_func_set_tail_calls(anvil_func_t *func, bool enabled);
/* Permit loop idiom recognition (ANVIL_PASS_LOOP_IDIOM): a counted loop
 * that only fills or copies memory one element per iteration becomes a
 * block memory operation, which code generation may make a call of the
 * module's routine (anvil_module_set_mem_routine).  Enabled by default;
 * disable it where such loops must stay loops: a front end's freestanding
 * or no-builtin mode. */
void anvil_func_set_loop_idioms(anvil_func_t *func, bool enabled);

/* Get function parameter */
anvil_value_t *anvil_func_get_param(anvil_func_t *func, size_t index);

/* Get entry block */
anvil_block_t *anvil_func_get_entry(anvil_func_t *func);

/* Conservative call effects. Clearing a bit is a frontend assertion about
 * every execution of the function, including its callees. Declarations and
 * indirect calls default to ALL. Volatile/atomic accesses require OBSERVABLE.
 * MAY_NOT_RETURN includes nonlocal transfers and nontermination.
 * READ_MEMORY and WRITE_MEMORY say whether the function reads or writes
 * memory at all, any memory unless anvil_func_set_argument_memory_only
 * narrows them.  Memory nothing writes (a read-only global) and the
 * function's own stack never count.  While the pass manager runs a module,
 * the optimizer also rules out effects a defined function's body cannot
 * have (doc/OPTIMIZATION.md, "Call effects"); a call assumes both. */
typedef enum {
    ANVIL_EFFECT_READ_MEMORY = 1u << 0,
    ANVIL_EFFECT_WRITE_MEMORY = 1u << 1,
    ANVIL_EFFECT_CAPTURE_POINTERS = 1u << 2,
    ANVIL_EFFECT_MAY_TRAP = 1u << 3,
    ANVIL_EFFECT_MAY_UNWIND = 1u << 4,
    ANVIL_EFFECT_MAY_NOT_RETURN = 1u << 5,
    ANVIL_EFFECT_OBSERVABLE = 1u << 6,
    ANVIL_EFFECT_ALL = (1u << 7) - 1,
} anvil_effect_t;

anvil_error_t anvil_func_set_effects(anvil_func_t *func, unsigned effects);
unsigned anvil_func_get_effects(const anvil_func_t *func);
/* A frontend assertion (off by default) that every memory access of the
 * function, its callees' included, is based on its pointer arguments (any
 * offset from one), as strlen reads its string: its READ_MEMORY and
 * WRITE_MEMORY then name only memory its arguments point into. */
anvil_error_t anvil_func_set_argument_memory_only(anvil_func_t *func, bool only);
bool anvil_func_get_argument_memory_only(const anvil_func_t *func);
/* A function that rarely runs (an error reporter, a slow fallback): the
 * paths that call it are unlikely (doc/OPTIMIZATION.md, "Branch
 * probabilities"), and an inlined copy of its body, with the code after
 * the call, is cold blocks. */
void anvil_func_set_cold(anvil_func_t *func, bool cold);
bool anvil_func_is_cold(const anvil_func_t *func);
/* A frontend assertion that no call of the function returns to its caller
 * (it exits, traps or transfers control elsewhere): its calls have
 * ANVIL_EFFECT_MAY_NOT_RETURN, the paths that reach them are unlikely, and
 * an inlined copy of its body, with the code after the call, is cold
 * blocks. */
void anvil_func_set_noreturn(anvil_func_t *func, bool noreturn);
bool anvil_func_is_noreturn(const anvil_func_t *func);

/* ============================================================================
 * Basic Block API
 * ============================================================================ */

/* Create a new basic block */
anvil_block_t *anvil_block_create(anvil_func_t *func, const char *name);

/* Get block name */
const char *anvil_block_get_name(anvil_block_t *block);

/* Marks code that rarely runs (an error or fallback path).  Only placement
 * changes: back ends lay cold blocks, and the blocks only they lead to,
 * after the rest of the function. */
void anvil_block_set_cold(anvil_block_t *block, bool cold);

/* Branch weights: how often the conditional branch or switch ending
 * `block` goes to each of its successors, relative to one another (a
 * profile's counts, or any proportion).  A conditional branch takes two,
 * the true successor's then the false one's; a switch one per successor,
 * the default's first, then case i's in the order the cases were added.
 * ANVIL_ERR_INVALID_ARG when the block ends otherwise, `count` differs, or
 * every weight is 0.  Weights stay with their successors through the
 * passes that rewrite a branch in place (a successor retargeted or the
 * targets swapped keep them); a pass that builds a new terminator (loop
 * unrolling, versioning, invariant motion) gives it none, and adding a
 * switch case after them drops them.  Without weights the
 * probabilities come from static heuristics. */
anvil_error_t anvil_block_set_branch_weights(anvil_block_t *block, const uint32_t *weights, size_t count);
/* Copies up to `capacity` of the weights of `block`'s terminator into
 * `weights`; returns how many it has (0: none). */
size_t anvil_block_get_branch_weights(const anvil_block_t *block, uint32_t *weights, size_t capacity);

typedef enum {
    ANVIL_BRANCH_LIKELY,
    ANVIL_BRANCH_UNLIKELY
} anvil_branch_hint_t;

/* A likely or unlikely successor of the conditional branch or switch ending
 * `block` (successor numbered as for the weights: 0 the true successor or
 * the default): weights of ANVIL_BRANCH_HINT_WEIGHT for the likely
 * successor (every other one when it is the unlikely one) against 1. */
enum { ANVIL_BRANCH_HINT_WEIGHT = 2000 };
anvil_error_t anvil_block_set_branch_hint(anvil_block_t *block, size_t successor, anvil_branch_hint_t hint);

/* Check if block has a terminator instruction (ret, br, br_cond, switch) */
bool anvil_block_has_terminator(anvil_block_t *block);

/* Unlinks every block that no path from the entry block reaches and drops
 * the PHI incoming edges they contributed.  Frontends that emit code for
 * statements after a jump (to keep labels inside them reachable) call this
 * before verification. */
anvil_error_t anvil_func_remove_unreachable_blocks(anvil_func_t *func);

/* ============================================================================
 * IR Builder API
 * ============================================================================ */

/* Set insertion point */
bool anvil_set_insert_point(anvil_ctx_t *ctx, anvil_block_t *block);

/* Get current insertion block */
anvil_block_t *anvil_get_insert_block(anvil_ctx_t *ctx);

/* Constants */
anvil_value_t *anvil_const_i1(anvil_ctx_t *ctx, bool val);
anvil_value_t *anvil_const_i8(anvil_ctx_t *ctx, int8_t val);
anvil_value_t *anvil_const_i16(anvil_ctx_t *ctx, int16_t val);
anvil_value_t *anvil_const_i32(anvil_ctx_t *ctx, int32_t val);
anvil_value_t *anvil_const_i64(anvil_ctx_t *ctx, int64_t val);
anvil_value_t *anvil_const_u8(anvil_ctx_t *ctx, uint8_t val);
anvil_value_t *anvil_const_u16(anvil_ctx_t *ctx, uint16_t val);
anvil_value_t *anvil_const_u32(anvil_ctx_t *ctx, uint32_t val);
anvil_value_t *anvil_const_u64(anvil_ctx_t *ctx, uint64_t val);
/* An f32 constant holds a binary32 value: under a format whose single
 * precision is not binary32 (HFP short) the target rounds it once more. */
anvil_value_t *anvil_const_f32(anvil_ctx_t *ctx, float val);
anvil_value_t *anvil_const_f64(anvil_ctx_t *ctx, double val);
/* An f32 or f64 constant (`type`) of `value` rounded once to the target's
 * format of that width (anvil_ctx_round_float): binary32 or binary64, or
 * under ANVIL_FP_HFP HFP short or long with their whole range; the
 * constant for a source's literal on every target.  NULL (an error) for
 * another type. */
anvil_value_t *anvil_const_float_rounded(anvil_ctx_t *ctx, anvil_type_t *type, double value);
anvil_value_t *anvil_const_decimal(anvil_ctx_t *ctx, anvil_type_t *type,
                                    const char *digits);
const char *anvil_const_decimal_digits(anvil_value_t *value);
anvil_value_t *anvil_const_null(anvil_ctx_t *ctx, anvil_type_t *ptr_type);
/* The zero of `type`, a sized scalar, pointer, decimal, array or record
 * type (vectors have no constants): 0, 0.0, null, a decimal 0, or an array
 * or record of zero bytes (an initializer, or a member of one); an array or
 * record that holds a decimal is the aggregate of its members' zeros (a
 * decimal zero has a sign or zones, not zero bytes). */
anvil_value_t *anvil_const_zero(anvil_ctx_t *ctx, anvil_type_t *type);
anvil_value_t *anvil_const_string(anvil_ctx_t *ctx, const char *str);
/* The same, a pointer to bytes of `byte_type` (i8 or u8: a language whose
 * character type is unsigned); anvil_const_string's are i8. */
anvil_value_t *anvil_const_string_of(anvil_ctx_t *ctx, anvil_type_t *byte_type, const char *str);
anvil_value_t *anvil_const_array(anvil_ctx_t *ctx, anvil_type_t *elem_type,
                                  anvil_value_t **elements, size_t num_elements);
/* Constant of a union-layout type holding `value` in member `member`; the
 * remaining bytes of the union are zero. */
anvil_value_t *anvil_const_union(anvil_ctx_t *ctx, anvil_type_t *union_type,
                                 size_t member, anvil_value_t *value);
anvil_value_t *anvil_const_struct(anvil_ctx_t *ctx, anvil_type_t *struct_type,
                                   anvil_value_t **fields, size_t num_fields);
/* Relocatable constants are owned by the exact module containing `symbol`.
 * A function address has type ptr<func>; a global address has type ptr<T>. */
anvil_value_t *anvil_const_symbol_addr(anvil_value_t *symbol);
/* Constant typed GEP.  Every index must be an integer constant.  The result
 * retains the base symbol's provenance and a checked signed-byte addend. */
anvil_value_t *anvil_const_gep(anvil_value_t *base,
                                anvil_type_t *source_type,
                                anvil_value_t **indices,
                                size_t num_indices);
/* The same relocatable address viewed through another pointer type, e.g.
 * (void *)&object or (char *)function in a static initializer. */
anvil_value_t *anvil_const_ptr_cast(anvil_value_t *base, anvil_type_t *ptr_type);

/* Set global variable initializer */
bool anvil_global_set_initializer(anvil_value_t *global, anvil_value_t *init);

/* Marks a defined global as never written after initialization (C `const`
 * objects, literal tables). Targets place it in read-only storage, and
 * optimizations may read its initializer at compile time. */
bool anvil_global_set_constant(anvil_value_t *global, bool constant);
bool anvil_global_is_constant(const anvil_value_t *global);
/* A global's alignment beyond its type's (C's _Alignas on an object; 0:
 * the type's): a power of two at least the type's alignment.  Code
 * generation fails for an alignment beyond anvil_ctx_max_global_alignment. */
bool anvil_global_set_alignment(anvil_value_t *global, size_t align);
/* The alignment the global is laid out with: its own or its type's. */
size_t anvil_global_alignment(const anvil_value_t *global);

/* Arithmetic operations */
anvil_value_t *anvil_build_add(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_sub(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_mul(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_sdiv(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_udiv(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_smod(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_umod(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
/* The high half of the double-width product of two integers of one type
 * (unsigned or signed multiplication).  Only where the target prices it
 * (anvil_vector_shape_cost, ANVIL_VECTOR_SHAPE_SCALAR for scalars): the
 * optimizer divides by constants with it. */
anvil_value_t *anvil_build_umulh(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_smulh(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_neg(anvil_ctx_t *ctx, anvil_value_t *val, const char *name);
/* |val| of an integer (or each lane of an integer vector), wrapping: the
 * most negative value stays itself, as 0 - x does (an unsigned value read
 * as two's complement).  Every integer scalar lowers on every target: where
 * the target prices no instruction for it (anvil_vector_shape_cost) it is
 * (x ^ s) - s, s the sign mask of x.  A vector lowers where the target
 * prices ABS on its lanes, or their XOR, SUB and one sign mask: an
 * arithmetic shift by one count, a signed compare with zero (signed lanes),
 * a logical shift by one count subtracted from zero, or an unsigned compare
 * with a broadcast sign bit (unsigned lanes). */
anvil_value_t *anvil_build_abs(anvil_ctx_t *ctx, anvil_value_t *val, const char *name);
/* No-wrap: the frontend guarantees that the exact result of an integer
 * add, sub, mul, neg or abs (each lane of a vector) lies in the range of
 * its type under the type's signedness: a signed type does not overflow,
 * an unsigned one does not carry or borrow.  Where the guarantee fails the
 * operation does not trap, but its result is undefined (and so is every
 * value computed from it); it stays safe to execute speculatively.  That
 * lets the optimizer treat it as exact arithmetic (an extension of the sum
 * is the sum of the extensions; a narrow counter widens).  On an integer
 * trunc the flag means exact: the source is the extension of the result
 * under the result type's signedness (no bits are lost); on an integer
 * sdiv or udiv it means exact too: the dividend is a multiple of the
 * divisor (a pointer difference divided by the element size); on an abs
 * of a signed type it means the operand is not that type's most negative
 * value (the result being undefined if it is), so the result is never
 * negative; on an abs of an unsigned type it promises nothing, and no pass
 * reads it there.  Fails on any other value. */
bool anvil_set_no_wrap(anvil_value_t *value, bool no_wrap);
bool anvil_is_no_wrap(const anvil_value_t *value);

/* Bitwise operations */
anvil_value_t *anvil_build_and(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_or(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_xor(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_not(anvil_ctx_t *ctx, anvil_value_t *val, const char *name);
anvil_value_t *anvil_build_shl(anvil_ctx_t *ctx, anvil_value_t *val, anvil_value_t *amt, const char *name);
anvil_value_t *anvil_build_shr(anvil_ctx_t *ctx, anvil_value_t *val, anvil_value_t *amt, const char *name);
anvil_value_t *anvil_build_sar(anvil_ctx_t *ctx, anvil_value_t *val, anvil_value_t *amt, const char *name);

/* Comparison operations */
anvil_value_t *anvil_build_cmp_eq(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_ne(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_lt(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_le(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_gt(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_ge(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_ult(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_ule(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_ugt(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_cmp_uge(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);

/* Memory operations */
/* Alias classes: a front end declares a tree of classes of memory, each
 * inside its parent, and tags loads and stores with one.  Two classes of
 * one tree, neither containing the other, are disjoint: a load never reads
 * bytes a store of a disjoint class wrote last.  That orders a store before
 * a later load only; two stores, or a load and a later store, keep their
 * order whatever their classes (memory may change class between them).  An
 * access without a class, or of a class of another tree, may touch any
 * memory.  Classes belong to the context and live as long as it. */
typedef struct anvil_alias_class anvil_alias_class_t;

/* A class inside `parent` (NULL: the root of a new tree); NULL when the
 * allocation fails or `parent` belongs to another context. */
anvil_alias_class_t *anvil_alias_class_create(anvil_ctx_t *ctx, anvil_alias_class_t *parent, const char *name);
const char *anvil_alias_class_name(const anvil_alias_class_t *alias_class);
/* Whether `outer` is `inner` or contains it. */
bool anvil_alias_class_contains(const anvil_alias_class_t *outer, const anvil_alias_class_t *inner);

/* Zero alignment means the natural alignment of the accessed type; an integer
 * access may still be at any address where the CPU takes such accesses
 * (no anvil_arch_info_t.aligned_access_bytes for the context's CPU), as packed
 * members and bytes assembled into one load are. An explicit alignment is a
 * caller guarantee and must be a power of two at least as large as the
 * natural alignment. Volatile accesses remain observable and ordered
 * relative to other volatile accesses; volatile does not imply atomicity.
 * `alias_class` (NULL: none) is the class of the memory the access reads or
 * writes, a caller guarantee as the alignment is. */
typedef struct
{
    size_t alignment;
    bool is_volatile;
    const anvil_alias_class_t *alias_class;
} anvil_memory_access_t;

anvil_value_t *anvil_build_load_ex(anvil_ctx_t *ctx, anvil_type_t *type, anvil_value_t *ptr,
                                  const anvil_memory_access_t *access, const char *name);
bool anvil_build_store_ex(anvil_ctx_t *ctx, anvil_value_t *val, anvil_value_t *ptr,
                          const anvil_memory_access_t *access);

anvil_value_t *anvil_build_alloca(anvil_ctx_t *ctx, anvil_type_t *type, const char *name);
/* An alloca aligned beyond its type (C's _Alignas on an automatic object; 0:
 * the type's alignment): a power of two at least the type's alignment.
 * Code generation fails for an alignment beyond
 * anvil_ctx_max_stack_alignment. */
anvil_value_t *anvil_build_alloca_aligned(anvil_ctx_t *ctx, anvil_type_t *type, size_t align, const char *name);
/* Cursor-based varargs. VA_START requires a variadic function. VA_ARG advances
 * a cursor stored in an i8** and returns a pointer to the requested object.
 * Targets with a different va_list representation must provide their own ABI
 * implementation; unsupported layouts fail instead of assuming stack-only C. */
anvil_value_t *anvil_build_va_start(anvil_ctx_t *ctx, const char *name);
anvil_value_t *anvil_build_va_copy(anvil_ctx_t *ctx, anvil_value_t *cursor, const char *name);
/* Copy the target's native cursor state into caller-owned storage. Destination
 * must have the native va_list size/alignment; cursor is returned by va_start.
 * Unlike the convenience va_copy temporary, distinct destinations stay
 * independent when this operation executes repeatedly in a loop. */
bool anvil_build_va_copy_into(anvil_ctx_t *ctx, anvil_value_t *destination, anvil_value_t *cursor);
anvil_value_t *anvil_build_va_arg(anvil_ctx_t *ctx, anvil_value_t *cursor_storage, anvil_type_t *type, const char *name);
/* Dynamic-size alloca: stack area sized to `count` * sizeof(type). */
anvil_value_t *anvil_build_alloca_dyn(anvil_ctx_t *ctx, anvil_type_t *type,
                                       anvil_value_t *count, const char *name);
/* The same area aligned beyond its type (0: the type's alignment), as
 * anvil_build_alloca_aligned: up to anvil_ctx_max_stack_alignment on every
 * target, the area's address rounded up within it. */
anvil_value_t *anvil_build_alloca_dyn_aligned(anvil_ctx_t *ctx, anvil_type_t *type, anvil_value_t *count, size_t align, const char *name);
/* The stack's extent as it stands (an i8*), and its return to an extent
 * saved earlier in the function: every dynamic alloca made after that save
 * is released (its storage may be reused).  A front end brackets a scope's
 * dynamic allocations with them so a loop does not grow the stack. */
anvil_value_t *anvil_build_stack_save(anvil_ctx_t *ctx, const char *name);
bool anvil_build_stack_restore(anvil_ctx_t *ctx, anvil_value_t *saved);
anvil_value_t *anvil_build_load(anvil_ctx_t *ctx, anvil_type_t *type, anvil_value_t *ptr, const char *name);
bool anvil_build_store(anvil_ctx_t *ctx, anvil_value_t *val, anvil_value_t *ptr);
/* Block memory operations (doc/IR.md, "Block Memory Operations").  Each
 * pointer is a pointer value or a global (its storage); `size` is an integer
 * of any width, read unsigned: the bytes of each range, a constant or a
 * value.  The attributes may be NULL (nothing known, not volatile). */
typedef struct
{
    /* What the first and the second pointer are known to be multiples of:
     * a power of two, 0 or 1 when nothing is known.  `src_align` is a
     * compare's second pointer's, unused by a fill. */
    size_t dst_align;
    size_t src_align;
    /* Each byte of the destination is written exactly once and each byte
     * read at most once (a compare stops at the first difference), by
     * accesses that never overlap, inline (never by a routine); the
     * operation is never removed, merged or forwarded. */
    bool is_volatile;
} anvil_mem_op_attrs_t;

/* The `size` bytes at `src` copied to `dst`; the ranges are the same or do not overlap. */
bool anvil_build_mem_copy(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_value_t *src, anvil_value_t *size, const anvil_mem_op_attrs_t *attrs);
/* The same, the ranges possibly overlapping: `dst` receives the bytes `src`
 * held before the operation. */
bool anvil_build_mem_move(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_value_t *src, anvil_value_t *size, const anvil_mem_op_attrs_t *attrs);
/* Every one of the `size` bytes at `dst` set to `value`, an 8-bit integer. */
bool anvil_build_mem_fill(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_value_t *value, anvil_value_t *size, const anvil_mem_op_attrs_t *attrs);
/* An i32 ordering the `size` bytes at `a` against those at `b` by their
 * first differing byte, read unsigned: negative when a's is the smaller,
 * positive when it is the larger, zero when the ranges are equal (a zero
 * size included).  Only the sign is defined. */
anvil_value_t *anvil_build_mem_compare(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *size, const anvil_mem_op_attrs_t *attrs,
                                       const char *name);
anvil_value_t *anvil_build_gep(anvil_ctx_t *ctx, anvil_type_t *type, anvil_value_t *ptr,
                                anvil_value_t **indices, size_t num_indices, const char *name);
anvil_value_t *anvil_build_struct_gep(anvil_ctx_t *ctx, anvil_type_t *struct_type, 
                                       anvil_value_t *ptr, unsigned field_idx, const char *name);

/* Control flow */
bool anvil_build_br(anvil_ctx_t *ctx, anvil_block_t *dest);
bool anvil_build_br_cond(anvil_ctx_t *ctx, anvil_value_t *cond,
                         anvil_block_t *then_block, anvil_block_t *else_block);
anvil_instr_t *anvil_build_switch(anvil_ctx_t *ctx, anvil_value_t *value,
                                  anvil_block_t *default_block);
bool anvil_switch_add_case(anvil_instr_t *switch_instr,
                           anvil_value_t *case_value,
                           anvil_block_t *dest);
/* Build a direct or indirect typed call.  The signature and effective calling
 * convention are derived solely from callee's func/ptr<func> type.  `result`
 * may be NULL; when supplied it is cleared first and remains NULL for a
 * successful void call. */
/* As anvil_build_call_checked, with one attribute per argument (NULL: none).
 * Declared parameters keep their type's attribute (the entry must agree
 * or be PLAIN); an unnamed (variadic) argument may be ANVIL_PARAM_BYVAL, a
 * ptr<T> to an aggregate the target passes by value as its ABI says for
 * unnamed arguments. */
bool anvil_build_call_attrs(anvil_ctx_t *ctx, anvil_value_t *callee, anvil_value_t **args, const anvil_param_attr_t *attrs,
                            size_t num_args, const char *name, anvil_value_t **result);
bool anvil_build_call_checked(anvil_ctx_t *ctx, anvil_value_t *callee,
                               anvil_value_t **args, size_t num_args,
                               const char *name, anvil_value_t **result);
bool anvil_build_ret(anvil_ctx_t *ctx, anvil_value_t *val);
bool anvil_build_ret_void(anvil_ctx_t *ctx);

/* Type conversions */
anvil_value_t *anvil_build_trunc(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_zext(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_sext(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_bitcast(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_ptrtoint(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_inttoptr(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_fptrunc(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_fpext(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_fptosi(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_fptoui(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_sitofp(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_uitofp(anvil_ctx_t *ctx, anvil_value_t *val, anvil_type_t *type, const char *name);

/* Floating-point operations */
anvil_value_t *anvil_build_fadd(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_fsub(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_fmul(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_fdiv(anvil_ctx_t *ctx, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
anvil_value_t *anvil_build_fneg(anvil_ctx_t *ctx, anvil_value_t *val, const char *name);
anvil_value_t *anvil_build_fabs(anvil_ctx_t *ctx, anvil_value_t *val, const char *name);
/* A vector of `vector_type` with `scalar` (of its element type) in every
 * lane.  Like every vector operation, legal only where the backend's
 * vector_operation_cost accepts it. */
anvil_value_t *anvil_build_splat(anvil_ctx_t *ctx, anvil_value_t *scalar, anvil_type_t *vector_type, const char *name);
/* Every lane of `vector` combined by reduction `op` (ANVIL_OP_REDUCE_*)
 * into one lane-typed value.  REDUCE_OR of a lane mask is nonzero exactly
 * when some comparison held; REDUCE_FADD adds in an unspecified order (only
 * code allowed to reassociate FP addition may use it). */
anvil_value_t *anvil_build_reduce(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *vector, const char *name);
/* a * b + c with one rounding: FP scalars or vectors of one type.  Only
 * where the target's operation cost (ANVIL_VECTOR_SHAPE_SCALAR for
 * scalars) accepts it; the optimizer contracts a*b + c into it only in
 * functions that permit contraction. */
anvil_value_t *anvil_build_fma(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, const char *name);
/* Decimal arithmetic (doc/IR.md, "Decimal arithmetic").  Each operand is
 * a pointer to the storage of a decimal of the type given with it, of 31
 * digits at most; the receiver `dst` may overlap an operand.  The exact
 * result is brought to the receiver's scale by dropping the digits past it
 * (toward zero) and to its precision by dropping high-order digits; an
 * unsigned receiver takes the magnitude.  add, sub, mul, div and move
 * return an i32 that is nonzero when high-order digits were lost, or for
 * div when the divisor is zero (the receiver then unchanged).  The
 * operations call ANVIL's decimal run-time routines (runtime/anvil_decimal.c,
 * which the program links), which a target with decimal instructions
 * performs in them instead.  NULL for an invalid operand. */
anvil_value_t *anvil_build_decimal_add(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *a, anvil_type_t *a_type,
                                       anvil_value_t *b, anvil_type_t *b_type, const char *name);
anvil_value_t *anvil_build_decimal_sub(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *a, anvil_type_t *a_type,
                                       anvil_value_t *b, anvil_type_t *b_type, const char *name);
anvil_value_t *anvil_build_decimal_mul(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *a, anvil_type_t *a_type,
                                       anvil_value_t *b, anvil_type_t *b_type, const char *name);
/* The quotient at the receiver's scale, truncated toward zero. */
anvil_value_t *anvil_build_decimal_div(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *a, anvil_type_t *a_type,
                                       anvil_value_t *b, anvil_type_t *b_type, const char *name);
/* `src` stored into `dst`: another encoding, precision or scale. */
anvil_value_t *anvil_build_decimal_move(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *src, anvil_type_t *src_type,
                                        const char *name);
/* An i32 that is -1, 0 or 1 as a is less than, equal to or greater than b. */
anvil_value_t *anvil_build_decimal_compare(anvil_ctx_t *ctx, anvil_value_t *a, anvil_type_t *a_type, anvil_value_t *b, anvil_type_t *b_type,
                                           const char *name);
/* A decimal of 18 digits at most as an i64: its digits as an integer (the
 * value times 10^scale). */
anvil_value_t *anvil_build_decimal_to_int(anvil_ctx_t *ctx, anvil_value_t *src, anvil_type_t *src_type, const char *name);
/* An i64 as the digits of a decimal of 18 digits at most (the value is the
 * integer divided by 10^scale); the i32 result as add's. */
anvil_value_t *anvil_build_decimal_from_int(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *value, const char *name);
/* The correctly rounded square root of an FP scalar or vector (NaN for a
 * negative operand, -0 for -0).  Like FMA, only where the target's operation
 * cost accepts it (ANVIL_VECTOR_SHAPE_SCALAR for scalars); a front end
 * whose language routine has further duties (an error report, say) keeps
 * those around it. */
anvil_value_t *anvil_build_fsqrt(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
/* `acc` plus every lane of `lanes`, zero- (ACCUM_ZEXT) or sign-extended
 * (ACCUM_SEXT) to acc's lane width: `lanes` is an integer vector of acc's
 * size with 2, 4 or 8 times its lanes.  Which lanes of `lanes` add into
 * which lane of acc is the target's choice, so only the sum of all of the
 * result's lanes is defined: what a reduction needs (a u8 sum into an int
 * accumulator).  Only where the target's cost (ANVIL_VECTOR_SHAPE_WIDEN2/4/8)
 * accepts it. */
anvil_value_t *anvil_build_accumulate(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *acc, anvil_value_t *lanes, const char *name);
/* `acc` plus the products of the lanes of `a` and `b` (integer vectors of
 * one type, acc's size with 2 or 4 times its lanes), each lane extended to
 * acc's lane width first: both zero-extended (ANVIL_OP_DOT_ZEXT), both
 * sign-extended (DOT_SEXT), or a's zero- and b's sign-extended
 * (DOT_ZEXT_SEXT); the products and sums wrap at acc's lane width.  As with
 * ACCUM_*, which products add into which lane of acc is the target's
 * choice, so only the sum of the result's lanes is defined (a dot product
 * of bytes into an int accumulator).  Only where the target's cost
 * (ANVIL_VECTOR_SHAPE_WIDEN2/4) accepts it. */
anvil_value_t *anvil_build_dot_accumulate(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *acc, anvil_value_t *a, anvil_value_t *b,
                                          const char *name);
/* lhs op rhs computed exactly and clamped to the integer type's range
 * (op: ANVIL_OP_ADD_SAT_U/S, SUB_SAT_U/S; unsigned 8-bit 250 + 10 is 255).
 * Integer scalars or vectors of one type, only where the target prices
 * the operation; the loop vectorizer forms them from C's clamps of
 * widened sums. */
anvil_value_t *anvil_build_saturating(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
/* value rotated left by amount modulo its width (operands as a shift's).
 * Only where the target prices it (ANVIL_VECTOR_SHAPE_SCALAR); the
 * optimizer forms it from (x << k) | (x >> (width - k)). */
anvil_value_t *anvil_build_rotl(anvil_ctx_t *ctx, anvil_value_t *value, anvil_value_t *amount, const char *name);
/* Bit counts of an integer (not i1), of its type: the one bits (ctpop),
 * the zero bits above the highest one bit (ctlz) and below the lowest one
 * bit (cttz); a zero operand counts its width.  Every target computes them
 * (with its instructions where the CPU has them); vectors only where the
 * target prices the lane form. */
anvil_value_t *anvil_build_ctpop(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
anvil_value_t *anvil_build_ctlz(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
anvil_value_t *anvil_build_cttz(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
/* The bytes of a 16-, 32- or 64-bit integer in reverse order; every target
 * computes it, vectors only where the target prices the lane form. */
anvil_value_t *anvil_build_bswap(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
/* Half of `vector`'s lanes (the low ones, or the high ones when `high`),
 * each converted by `cast` to a lane twice as wide: a vector `type` of the
 * same size (cast: ZEXT, SEXT, FPEXT, SITOFP, UITOFP, FPTOSI or FPTOUI, with
 * the scalar cast's rules for the lane types).  <16 x i8> becomes
 * <8 x i16>, the low half lanes 0 to 7. */
anvil_value_t *anvil_build_widen(anvil_ctx_t *ctx, anvil_op_t cast, anvil_value_t *vector, bool high, anvil_type_t *type, const char *name);
/* The lanes of `low` then those of `high` (one vector type), each
 * converted by `cast` to a lane half as wide: a vector `type` of the same
 * size with twice the lanes (cast: TRUNC, FPTRUNC, FPTOSI, FPTOUI, SITOFP or
 * UITOFP; a truncation keeps the low bits).  Like every vector operation,
 * legal where the target's cost (ANVIL_VECTOR_SHAPE_WIDEN_LOW/HIGH,
 * ANVIL_VECTOR_SHAPE_NARROW, asked of `cast` and the result type) accepts
 * it. */
anvil_value_t *anvil_build_narrow(anvil_ctx_t *ctx, anvil_op_t cast, anvil_value_t *low, anvil_value_t *high, anvil_type_t *type,
                                  const char *name);
/* The smaller or larger of two integers (scalars or vectors of one type),
 * signed or unsigned (op: ANVIL_OP_SMIN, SMAX, UMIN, UMAX).  Only where the
 * target prices it (ANVIL_VECTOR_SHAPE_SCALAR for scalars); the optimizer
 * forms it from a select of a comparison of its arms. */
anvil_value_t *anvil_build_min_max(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
/* A load of the lanes of `vector_type` that `control` selects from `ptr`
 * (a pointer to that vector type), the other lanes zero; a store of the
 * selected lanes of `value`.  `control` is a 32- or 64-bit integer `count` from 0 to
 * the lane count, selecting lanes 0 to count - 1 (a larger count is
 * undefined), or a lane mask of the vector (anvil_type_vector_mask: each
 * lane all ones or zero) selecting the lanes that are all ones.  The other
 * lanes neither read nor write memory, so they cannot fault: a loop's last
 * partial vector.  Only where the target prices the form: the count in
 * the UNIFORM shape, the mask in the LANES shape (anvil_vector_shape_cost
 * on the vector type). */
anvil_value_t *anvil_build_masked_load(anvil_ctx_t *ctx, anvil_type_t *vector_type, anvil_value_t *ptr, anvil_value_t *control, const char *name);
bool anvil_build_masked_store(anvil_ctx_t *ctx, anvil_value_t *value, anvil_value_t *ptr, anvil_value_t *control);
/* The widening shape of `ratio` (2, 4 or 8), and the ratio of a widening
 * from `narrow` to `wide` (0: none). */
anvil_vector_shape_t anvil_vector_widen_shape(unsigned ratio);
unsigned anvil_vector_widening(const anvil_type_t *wide, const anvil_type_t *narrow);
/* Whether `op` is one of the ANVIL_OP_REDUCE_* operations. */
bool anvil_op_is_reduction(anvil_op_t op);
anvil_value_t *anvil_build_fcmp(anvil_ctx_t *ctx, anvil_fcmp_pred_t predicate,
                                anvil_value_t *lhs, anvil_value_t *rhs,
                                const char *name);

/* Misc */
anvil_value_t *anvil_build_phi(anvil_ctx_t *ctx, anvil_type_t *type, const char *name);
bool anvil_phi_add_incoming(anvil_value_t *phi, anvil_value_t *val, anvil_block_t *block);
anvil_value_t *anvil_build_select(anvil_ctx_t *ctx, anvil_value_t *cond,
                                   anvil_value_t *then_val, anvil_value_t *else_val, const char *name);

/* ============================================================================
 * Backend Registration API
 * ============================================================================ */

/* C-compatible value classification. Indirect parameters require a caller-owned
 * copy; an indirect result adds the first pointer parameter and returns that
 * pointer. This describes the scalar signature, not aggregate IR legalization.
 * Unsupported target/value combinations return ANVIL_ERR_INVALID_TYPE. */
typedef enum {
    ANVIL_ABI_VALUE_DIRECT,
    ANVIL_ABI_VALUE_INTEGER,
    ANVIL_ABI_VALUE_INDIRECT
} anvil_abi_value_kind_t;

typedef struct {
    anvil_abi_value_kind_t kind;
    anvil_type_t *transport_type;
    size_t temporary_alignment;
} anvil_abi_value_plan_t;

anvil_error_t anvil_abi_classify_value(anvil_ctx_t *ctx, anvil_type_t *type, bool is_return, anvil_abi_value_plan_t *plan);

/* A part of an aggregate passed (BYVAL) or returned (SRET) by value in
 * registers: bytes [offset, offset + size) of the object, moved by one
 * load or store between memory and one register, a floating one (4 or 8
 * bytes) or a general one (1, 2, 4 or 8 bytes, as wide as the register at
 * most). */
typedef struct {
    size_t offset;
    size_t size;
    bool fp;
} anvil_abi_part_t;

enum { ANVIL_ABI_MAX_PARTS = 8 };

/* Register files a pass weighs its register pressure against. */
typedef enum {
    ANVIL_REGISTERS_GENERAL,   /* integer and address registers */
    ANVIL_REGISTERS_VECTOR     /* the registers holding vectors (the FP ones where vectors share them) */
} anvil_register_file_t;

/* How code generation performs a block memory operation (doc/BACKENDS.md,
 * "Block Memory Operations"). */
typedef enum {
    ANVIL_MEM_LOWER_EXPAND,   /* the shared expansion: straight accesses for a known small size, a loop otherwise */
    ANVIL_MEM_LOWER_ROUTINE,  /* a call of the module's routine (anvil_module_set_mem_routine), the expansion without one */
    ANVIL_MEM_LOWER_NATIVE    /* left to the backend, which performs it in its own instructions */
} anvil_mem_lowering_t;

/* A block memory operation a backend chooses the lowering of; a volatile
 * one is never asked about (it is always expanded).  The default reads only
 * `expansion_accesses`; the size, alignments and `equality_only` are there
 * for a target's native forms. */
typedef struct {
    anvil_op_t operation;     /* ANVIL_OP_MEM_COPY, _MOVE, _FILL or _COMPARE */
    bool constant_size;
    uint64_t size;            /* the bytes, when constant_size */
    size_t dst_align;         /* at least 1 */
    size_t src_align;
    /* COMPARE: every reader of the result only tests it against zero. */
    bool equality_only;
    /* The accesses of the shared straight-line expansion for a constant
     * size, by the widest units the target loads and stores (0: none, a
     * variable size or more than the expansion makes). */
    unsigned expansion_accesses;
} anvil_mem_request_t;

/* The lowering a target without a preference of its own takes: the
 * straight-line expansion where there is one, the routine otherwise. */
anvil_mem_lowering_t anvil_mem_default_lowering(const anvil_mem_request_t *request);

/* The decimal operations (anvil_build_decimal_*), each a call of its
 * run-time routine (doc/IR.md, "Decimal Arithmetic"). */
typedef enum {
    ANVIL_DECIMAL_ADD,
    ANVIL_DECIMAL_SUB,
    ANVIL_DECIMAL_MUL,
    ANVIL_DECIMAL_DIV,
    ANVIL_DECIMAL_MOVE,
    ANVIL_DECIMAL_COMPARE,
    ANVIL_DECIMAL_TO_INT,
    ANVIL_DECIMAL_FROM_INT,
    ANVIL_DECIMAL_ROUTINES
} anvil_decimal_routine_t;

/* A decimal operand's type. */
typedef struct {
    unsigned precision;
    unsigned scale;
    anvil_decimal_encoding_t encoding;
    bool is_signed;
} anvil_decimal_operand_t;

/* How code generation performs a decimal operation (doc/BACKENDS.md,
 * "Decimal arithmetic"). */
typedef enum {
    ANVIL_DECIMAL_LOWER_CALL,     /* the call: its run-time routine, or the backend's own decimal instructions in its place */
    ANVIL_DECIMAL_LOWER_INTEGERS  /* loads of the operands, integer arithmetic on their digits, stores of the receiver */
} anvil_decimal_lowering_t;

/* The most decimal operands an operation has: a receiver and two operands. */
enum { ANVIL_DECIMAL_MAX_OPERANDS = 3 };

/* A decimal operation of a shape the integer expansion takes, which a
 * backend chooses the lowering of: its operands in the routine's order
 * (the receiver first for the arithmetic and a move). */
typedef struct {
    anvil_decimal_routine_t routine;
    unsigned count;
    anvil_decimal_operand_t operands[ANVIL_DECIMAL_MAX_OPERANDS];
} anvil_decimal_request_t;

/* A select a pass would make, which a backend tells it costs a branch or
 * not (anvil_backend_ops_t.select_branchless). */
typedef enum {
    ANVIL_SELECT_INTEGER,  /* an integer or a pointer */
    ANVIL_SELECT_FLOATING, /* a float or a double */
    ANVIL_SELECT_OTHER     /* anything else: a vector by a scalar condition, an aggregate, an x87 long double */
} anvil_select_kind_t;

typedef struct {
    anvil_select_kind_t kind;
    /* The function keeps the FP environment (its compares quiet ones). */
    bool fp_environment_kept;
    /* Its condition is an FP compare of the select's own block that only
     * the select reads, of `predicate`. */
    bool fp_compare;
    anvil_fcmp_pred_t predicate;
    /* An arm is computed for the select alone (work if-conversion moves
     * ahead of the branch). */
    bool computed_arms;
} anvil_select_query_t;

/* Backend interface - for implementing new backends */
typedef struct anvil_backend_ops {
    const char *name;
    anvil_arch_t arch;
    
    /* Initialize backend */
    anvil_error_t (*init)(anvil_backend_t *be, anvil_ctx_t *ctx);
    
    /* Cleanup backend */
    void (*cleanup)(anvil_backend_t *be);
    
    /* Reset backend state (clear cached pointers to IR values) */
    void (*reset)(anvil_backend_t *be);
    
    /* Prepare/lower IR for code generation (optional).
     * This is called before codegen_module to perform architecture-specific
     * analysis, lowering, or transformation of the entire IR. Examples:
     * - Lower unsupported operations to sequences of supported ones
     * - Perform target-specific peephole optimizations on IR
     * - Legalize types (e.g., split 64-bit ops on 32-bit targets)
     * - Insert spill/reload code for register pressure
     * Returns ANVIL_OK on success. If NULL, this step is skipped. */
    anvil_error_t (*prepare_ir)(anvil_backend_t *be, anvil_module_t *mod);
    
    /* Generate code for a module */
    anvil_error_t (*codegen_module)(anvil_backend_t *be, anvil_module_t *mod,
                                     char **output, size_t *len);
    
    /* Generate code for a function */
    anvil_error_t (*codegen_func)(anvil_backend_t *be, anvil_func_t *func,
                                   char **output, size_t *len);
    
    /* Get architecture info */
    const anvil_arch_info_t *(*get_arch_info)(anvil_backend_t *be);
    
    /* Private data */
    void *priv;
    anvil_error_t (*classify_abi_value)(anvil_backend_t *be, anvil_type_t *type, bool is_return, anvil_abi_value_plan_t *plan);
    anvil_value_t *(*build_va_arg)(anvil_backend_t *be, anvil_value_t *cursor_storage, anvil_type_t *type, const char *name);
    bool (*atomic_is_lock_free)(anvil_backend_t *be, anvil_type_t *type);
    unsigned (*vector_operation_cost)(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);
    /* The widest vector, in bytes, the vectorizers should form of
     * `element` lanes on the current CPU: a tuning choice, which may be
     * narrower than the widest vector the CPU runs (an FP-only width, a
     * clock penalty); vector_operation_cost still decides each operation
     * (NULL or 0: no vectors). */
    size_t (*preferred_vector_bytes)(anvil_backend_t *be, anvil_type_t *element);
    /* Optional: the widest vector of `element` lanes the CPU runs, which a
     * width the user sets (anvil_ctx_set_vector_width_limit) may reach past
     * the tuning (NULL: preferred_vector_bytes). */
    size_t (*widest_vector_bytes)(anvil_backend_t *be, anvil_type_t *element);
    anvil_value_t *(*build_va_copy)(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
    bool (*build_va_copy_into)(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);
    /* Bit mask of (1u << anvil_param_attr_t) values the target lowers. */
    unsigned param_attr_support;
    /* Bit mask of (1u << anvil_abi_t) values the target implements; 0 when
     * the backend does not say (no check). */
    unsigned abi_support;
    /* Whether the target, for the current ABI, can produce a relocation
     * model (STATIC is always available), and the model DEFAULT means
     * (NULL: STATIC). */
    bool (*reloc_model_supported)(anvil_backend_t *be, anvil_reloc_model_t model);
    anvil_reloc_model_t (*default_reloc_model)(anvil_backend_t *be);
    /* The convention an internal function called only directly may take
     * instead of the default one, for the current ABI (NULL or
     * ANVIL_CC_DEFAULT: none). */
    anvil_cc_t (*local_call_convention)(anvil_backend_t *be);
    /* Whether, under the current ABI, a call whose result the function
     * returns may release the frame and jump to the callee, a sibling call
     * (doc/BACKENDS.md, "Sibling Calls"; NULL: never). */
    bool (*sibling_calls)(anvil_backend_t *be);
    /* Whether a load or store of `access_bytes` at base + index +
     * `displacement` (bytes) is one instruction on the current CPU, the
     * index scaled by the access's size where the target scales indexes
     * (NULL: no such form). */
    bool (*indexed_displacement)(anvil_backend_t *be, int64_t displacement, size_t access_bytes);
    /* Whether, on the current CPU, x * (2^k - 1) runs sooner as a shift
     * and a subtract, (x << k) - x, than as one multiply (NULL: never). */
    bool (*shift_subtract_multiplies)(anvil_backend_t *be);
    /* Whether, on the current CPU, a select copies one arm into its result
     * and moves the other in conditionally, both from registers, while an
     * add of a constant writes any register in one instruction: x + (c ?
     * k1 : k2) then costs no more as c ? x + k1 : x + k2, which holds no
     * constant in a register (NULL: never). */
    bool (*select_spreads_constant_adds)(anvil_backend_t *be);
    /* Whether, on the current CPU, the code generator prints the select
     * `query` describes without a branch (a conditional move or select:
     * CMOVcc, csel, isel, LOCGR, an FP compare's mask or blend), the same
     * rule its printer applies; false where it prints a branch around a
     * copy, which runs arms computed ahead of it for nothing.  A
     * capability, no price (NULL: every integer and FP select is
     * branchless; ANVIL_SELECT_OTHER never is). */
    bool (*select_branchless)(anvil_backend_t *be, const anvil_select_query_t *query);
    /* Whether, on the current CPU, a compare of two `bits`-wide integers
     * holds `value` (sign-extended from that width for a signed order,
     * zero-extended for an unsigned one) as its second operand in the
     * instruction itself, neither built in a register nor read from memory
     * (NULL: never). */
    bool (*compare_immediate)(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned);
    /* Whether, on the current CPU, an add, sub, mul, and, or or xor (`op`)
     * of two `bits`-wide integers takes `value` (its low `bits` bits) as
     * its second operand without first building it in a register (NULL:
     * never). */
    bool (*operation_immediate)(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits);
    /* The largest alignment, for the current ABI, an object on the stack
     * (the stack's own alignment) and a global object (what the object
     * format places) can have (NULL: the types' natural ones only). */
    size_t (*max_stack_alignment)(anvil_backend_t *be);
    size_t (*max_global_alignment)(anvil_backend_t *be);
    /* How many registers of `file` the current CPU gives code to work in,
     * for passes weighing register pressure (NULL: the architecture's
     * num_gpr and num_fpr). */
    unsigned (*register_count)(anvil_backend_t *be, anvil_register_file_t file);
    /* The CPU model the current ABI's platform assumes when the client
     * names none (NULL or ANVIL_CPU_GENERIC: anvil_arch_default_cpu). */
    anvil_cpu_model_t (*default_cpu)(anvil_backend_t *be);
    /* How the current CPU performs block memory operation `request`
     * (NULL: anvil_mem_default_lowering).  NATIVE leaves the operation to
     * the backend's lowering, which then performs every operation it
     * returned NATIVE for. */
    anvil_mem_lowering_t (*mem_lowering)(anvil_backend_t *be, const anvil_mem_request_t *request);
    /* How the current CPU performs decimal operation `request`, which
     * code generation from ANVIL_OPT_BASIC would expand into integer
     * arithmetic (ANVIL_DECIMAL_LOWER_INTEGERS) or leave a call (CALL).
     * Required: anvil_register_backend refuses a backend without it. */
    anvil_decimal_lowering_t (*decimal_lowering)(anvil_backend_t *be, const anvil_decimal_request_t *request);
    /* The cost of one integer division or remainder (`operation`: SDIV,
     * UDIV, SMOD, UMOD) of the scalar `type`, at most a register wide, for
     * the current target, comparable with the scalar prices of
     * vector_operation_cost that the alternatives sum (each target's own
     * scale); a remainder costs what its quotient does where one
     * instruction yields both (0 or NULL: not known). */
    unsigned (*division_cost)(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type);
    /* The parts a by-value aggregate of `type` moves in under convention
     * `cc` when its ABI classifies it into registers (an argument: while
     * registers are left), at most ANVIL_ABI_MAX_PARTS, in order and
     * covering the object; 0 when it moves another way (memory, a
     * reference, a part no single access moves).  Code generation
     * preparation then copies the aggregate part by part at the call or
     * function boundary, so that its fields stay in registers (NULL:
     * none). */
    size_t (*aggregate_register_parts)(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS]);
    /* The assembly syntax the target prints under `abi` (NULL: the
     * architecture's, anvil_arch_info_t.syntax, under every ABI). */
    anvil_syntax_t (*abi_syntax)(anvil_backend_t *be, anvil_abi_t abi);
} anvil_backend_ops_t;

/* Register a custom backend */
anvil_error_t anvil_register_backend(const anvil_backend_ops_t *ops);

/* Get backend for architecture */
anvil_backend_t *anvil_get_backend(anvil_ctx_t *ctx, anvil_arch_t arch);

#ifdef __cplusplus
}
#endif

/* Include debug/dump API - must be after type declarations */
#include "anvil_debug.h"

#endif /* ANVIL_H */
