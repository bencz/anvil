/*
 * MCC - Micro C Compiler
 * C Type System
 */

#ifndef MCC_TYPES_H
#define MCC_TYPES_H

/* Type kinds */
typedef enum {
    TYPE_VOID,
    TYPE_CHAR,
    TYPE_SHORT,
    TYPE_INT,
    TYPE_LONG,
    TYPE_LONG_LONG,     /* C99 long long */
    TYPE_FLOAT,
    TYPE_DOUBLE,
    TYPE_LONG_DOUBLE,
    TYPE_BOOL,          /* C99 _Bool */
    TYPE_COMPLEX_FLOAT,     /* C99 float _Complex */
    TYPE_COMPLEX_DOUBLE,    /* C99 double _Complex */
    TYPE_COMPLEX_LDOUBLE,   /* C99 long double _Complex */
    TYPE_POINTER,
    TYPE_ARRAY,
    TYPE_FUNCTION,
    TYPE_STRUCT,
    TYPE_UNION,
    TYPE_ENUM,
    TYPE_TYPEDEF,       /* Reference to typedef'd type */
    TYPE_TYPEOF_EXPR,   /* Deferred typeof(expression), resolved by sema */
    
    TYPE_COUNT
} mcc_type_kind_t;

/* Type qualifiers (can be combined) */
typedef enum {
    QUAL_NONE     = 0,
    QUAL_CONST    = 1 << 0,
    QUAL_VOLATILE = 1 << 1,
    QUAL_RESTRICT = 1 << 2,     /* C99 restrict */
    QUAL_ATOMIC   = 1 << 3      /* C11 _Atomic */
} mcc_type_qual_t;

/* Storage class */
typedef enum {
    STORAGE_NONE,
    STORAGE_AUTO,
    STORAGE_REGISTER,
    STORAGE_STATIC,
    STORAGE_EXTERN,
    STORAGE_TYPEDEF,
    STORAGE_THREAD_LOCAL    /* C11 _Thread_local */
} mcc_storage_class_t;

/* Forward declarations */
typedef struct mcc_type mcc_type_t;
typedef struct mcc_struct_field mcc_struct_field_t;
typedef struct mcc_func_param mcc_func_param_t;
typedef struct mcc_record_assert mcc_record_assert_t;

/* A C11 static assertion declared inside a struct/union body. It belongs to
 * the record declaration but is not a physical field. */
struct mcc_record_assert {
    struct mcc_ast_node *expr;
    const char *message;
    mcc_location_t location;
    mcc_record_assert_t *next;
};

/* Struct/union field */
struct mcc_struct_field {
    const char *name;
    mcc_type_t *type;
    size_t offset;              /* Byte offset (computed) */
    int bitfield_width;         /* 0 if not a bitfield */
    size_t alignment;           /* _Alignas on the member (0: none) */
    mcc_struct_field_t *next;
};

/* Enum constant */
typedef struct mcc_enum_const {
    const char *name;
    int64_t value;
    struct mcc_enum_const *next;
} mcc_enum_const_t;

/* Function parameter */
struct mcc_func_param {
    const char *name;           /* Can be NULL */
    mcc_type_t *type;
    mcc_func_param_t *next;
};

/* Type structure */
struct mcc_type {
    mcc_type_kind_t kind;
    mcc_type_qual_t qualifiers;
    bool is_unsigned;           /* For integer types */
    bool is_plain_char;         /* char, a type of its own beside signed and unsigned char */
    
    /* Size and alignment (computed) */
    size_t size;
    size_t align;
    
    union {
        /* Pointer type */
        struct {
            mcc_type_t *pointee;
        } pointer;
        
        /* Array type */
        struct {
            mcc_type_t *element;
            size_t length;      /* 0 for incomplete array */
            bool is_vla;        /* Variable length array (C99) */
            bool is_flexible;   /* Flexible array member (C99) */
            /* For VLAs, the codegen needs the runtime expression to pass
             * as `count` to anvil_build_alloca_dyn. Null for non-VLAs. */
            struct mcc_ast_node *length_expr;
        } array;
        /* Union-fields below. Anything that needs a per-mcc_type cache
         * (e.g., the codegen's Anvil type) lives here to avoid recomputing. */
        
        /* Function type */
        struct {
            mcc_type_t *return_type;
            mcc_func_param_t *params;
            int num_params;
            bool is_variadic;
            bool is_oldstyle;   /* declared without a prototype: () before C23 */
        } function;
        
        /* Struct/union type */
        struct {
            const char *tag;    /* NULL for anonymous */
            mcc_struct_field_t *fields;
            mcc_record_assert_t *static_asserts;
            int num_fields;
            bool is_complete;   /* Has definition? */
        } record;               /* Used for both struct and union */
        
        /* Enum type */
        struct {
            const char *tag;
            mcc_enum_const_t *constants;
            int num_constants;
            bool is_complete;
            /* Its constants are in the scope that defines it (sema). */
            bool constants_declared;
        } enumeration;
        
        /* Typedef reference */
        struct {
            const char *name;
            mcc_type_t *underlying;
        } typedef_ref;

        struct {
            struct mcc_ast_node *expr;
            bool unqualified;
        } typeof_expr;
    } data;
    
    /* For type caching */
    struct mcc_type *next;

    /* A struct or union type is one object, compared by identity, and an
     * enum type one object for the declarations naming it; a qualified one
     * (`const struct s`) is a variant of it: a copy that names the type in
     * `canonical` and that the type keeps current (its `variants` list,
     * mcc_type_sync_variants) as its definition goes on. */
    struct mcc_type *canonical;
    struct mcc_type *variants;
    struct mcc_type *next_variant;

    /* Codegen-side cache: the Anvil type derived from this mcc_type_t.
     * Opaque to the type system; only codegen_type() populates/reads it.
     * Avoids recomputing struct field layouts on every access. */
    void *anvil_cached;
    bool anvil_body_lowered;
    bool anvil_lowering;
    bool anvil_lower_failed;
    /* -g: the debug type describing it (codegen_debug_type), and for a
     * record whether its members are described. */
    void *debug_cached;
    bool debug_completed;
};

/* Type context for caching */
typedef struct mcc_type_context {
    mcc_context_t *ctx;

    /* Exact target object layout copied from ANVIL when the type context is
     * created.  This is the only layout contract used by the C frontend;
     * record/array layout must not grow a second architecture table. */
    anvil_arch_t arch;
    anvil_abi_t abi;
    anvil_data_layout_t layout;
    
    /* Architecture-specific sizes */
    int ptr_size;               /* Pointer size from ANVIL arch info */
    size_t ptr_align;           /* Pointer ABI alignment from DataLayout */
    /* The most an object on the stack and a static one may be aligned to
     * (anvil_ctx_max_stack_alignment, anvil_ctx_max_global_alignment). */
    size_t max_stack_align;
    size_t max_static_align;
    
    /* Cached primitive types */
    mcc_type_t *type_void;
    mcc_type_t *type_char;
    mcc_type_t *type_schar;
    mcc_type_t *type_uchar;
    mcc_type_t *type_short;
    mcc_type_t *type_ushort;
    mcc_type_t *type_int;
    mcc_type_t *type_uint;
    mcc_type_t *type_long;
    mcc_type_t *type_ulong;
    mcc_type_t *type_llong;     /* C99 long long */
    mcc_type_t *type_ullong;    /* C99 unsigned long long */
    mcc_type_t *type_float;
    mcc_type_t *type_double;
    mcc_type_t *type_ldouble;
    mcc_type_t *type_bool;
    mcc_type_t *type_cfloat;    /* C99 float _Complex */
    mcc_type_t *type_cdouble;   /* C99 double _Complex */
    mcc_type_t *type_cldouble;  /* C99 long double _Complex */
    
    /* Type hash table for deduplication */
    mcc_type_t **type_table;
    size_t type_table_size;
} mcc_type_context_t;

/* Type context management */
mcc_type_context_t *mcc_type_context_create(mcc_context_t *ctx);
void mcc_type_context_destroy(mcc_type_context_t *tctx);

/* Primitive type getters */
mcc_type_t *mcc_type_void(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_char(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_schar(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_uchar(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_short(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_ushort(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_int(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_uint(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_long(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_ulong(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_llong(mcc_type_context_t *tctx);   /* C99 long long */
mcc_type_t *mcc_type_ullong(mcc_type_context_t *tctx);  /* C99 unsigned long long */
mcc_type_t *mcc_type_size_t(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_ptrdiff_t(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_float(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_double(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_long_double(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_bool(mcc_type_context_t *tctx);
mcc_type_t *mcc_type_complex_float(mcc_type_context_t *tctx);   /* C99 float _Complex */
mcc_type_t *mcc_type_complex_double(mcc_type_context_t *tctx);  /* C99 double _Complex */
mcc_type_t *mcc_type_complex_ldouble(mcc_type_context_t *tctx); /* C99 long double _Complex */

/* Derived type constructors */
mcc_type_t *mcc_type_pointer(mcc_type_context_t *tctx, mcc_type_t *pointee);
mcc_type_t *mcc_type_array(mcc_type_context_t *tctx, mcc_type_t *element, size_t length);
mcc_type_t *mcc_type_incomplete_array(mcc_type_context_t *tctx, mcc_type_t *element);
mcc_type_t *mcc_type_function(mcc_type_context_t *tctx, mcc_type_t *return_type,
                               mcc_func_param_t *params, int num_params, bool variadic);
mcc_type_t *mcc_type_struct(mcc_type_context_t *tctx, const char *tag);
mcc_type_t *mcc_type_union(mcc_type_context_t *tctx, const char *tag);
mcc_type_t *mcc_type_enum(mcc_type_context_t *tctx, const char *tag);

/* Type completion */
bool mcc_type_complete_struct(mcc_type_context_t *tctx, mcc_type_t *type,
                              mcc_struct_field_t *fields, int num_fields);
bool mcc_type_complete_union(mcc_type_context_t *tctx, mcc_type_t *type,
                             mcc_struct_field_t *fields, int num_fields);
void mcc_type_complete_enum(mcc_type_t *type);

/* Type qualifiers */
mcc_type_t *mcc_type_qualified(mcc_type_context_t *tctx, mcc_type_t *type, mcc_type_qual_t quals);
/* The struct, union or enum type a qualified variant names (the type
 * itself otherwise). */
mcc_type_t *mcc_type_canonical(mcc_type_t *type);
/* Copies a struct, union or enum type's current definition into its
 * qualified variants (after each change to it). */
void mcc_type_sync_variants(mcc_type_t *type);

/* Type queries */
bool mcc_type_is_void(mcc_type_t *type);
bool mcc_type_is_integer(mcc_type_t *type);
bool mcc_type_is_floating(mcc_type_t *type);
bool mcc_type_is_arithmetic(mcc_type_t *type);
bool mcc_type_is_scalar(mcc_type_t *type);
bool mcc_type_is_pointer(mcc_type_t *type);
bool mcc_type_is_array(mcc_type_t *type);
/* The type a typedef names, through every level (the type itself when it is
 * no typedef). */
mcc_type_t *mcc_type_through_typedefs(mcc_type_t *type);
/* An array (through typedefs) of unknown size: no length and no
 * variable-length dimension. */
bool mcc_type_is_unsized_array(mcc_type_t *type);
/* An array (through typedefs) with a variable-length dimension at any
 * level of its element arrays. */
bool mcc_type_has_vla(mcc_type_t *type);
bool mcc_type_is_function(mcc_type_t *type);
bool mcc_type_is_struct(mcc_type_t *type);
bool mcc_type_is_union(mcc_type_t *type);
bool mcc_type_is_record(mcc_type_t *type);  /* struct or union */
bool mcc_type_is_enum(mcc_type_t *type);
bool mcc_type_is_aggregate(mcc_type_t *type); /* array or record */
bool mcc_type_is_complete(mcc_type_t *type);
bool mcc_type_is_compatible(mcc_type_t *a, mcc_type_t *b);
bool mcc_type_is_same(mcc_type_t *a, mcc_type_t *b);

/* Type conversions */
mcc_type_t *mcc_type_promote(mcc_type_context_t *tctx, mcc_type_t *type);
mcc_type_t *mcc_type_common(mcc_type_context_t *tctx, mcc_type_t *a, mcc_type_t *b);
mcc_type_t *mcc_type_decay(mcc_type_context_t *tctx, mcc_type_t *type);

/* Type utilities */
const char *mcc_type_kind_name(mcc_type_kind_t kind);
char *mcc_type_to_string(mcc_type_t *type);
size_t mcc_type_sizeof(mcc_type_t *type);
size_t mcc_type_alignof(mcc_type_t *type);
/* The alignment an object of `type` asked to `align` (its _Alignas, 0 for
 * none) takes: the larger of the two. */
size_t mcc_object_alignment(mcc_type_t *type, size_t align);

/* Struct field lookup */
mcc_struct_field_t *mcc_type_find_field(mcc_type_t *type, const char *name);

#endif /* MCC_TYPES_H */
