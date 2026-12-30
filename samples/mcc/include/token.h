/*
 * MCC - Micro C Compiler
 * Token definitions
 */

#ifndef MCC_TOKEN_H
#define MCC_TOKEN_H

/* Token types */
typedef enum {
    /* End of file */
    TOK_EOF = 0,
    
    /* Identifiers and literals */
    TOK_IDENT,          /* identifier */
    TOK_INT_LIT,        /* integer literal */
    TOK_FLOAT_LIT,      /* floating-point literal */
    TOK_CHAR_LIT,       /* character literal */
    TOK_STRING_LIT,     /* string literal */
    
    /* Keywords - Storage class specifiers */
    TOK_AUTO,
    TOK_REGISTER,
    TOK_STATIC,
    TOK_EXTERN,
    TOK_TYPEDEF,
    
    /* Keywords - Type specifiers */
    TOK_VOID,
    TOK_CHAR,
    TOK_SHORT,
    TOK_INT,
    TOK_LONG,
    TOK_FLOAT,
    TOK_DOUBLE,
    TOK_SIGNED,
    TOK_UNSIGNED,
    TOK_STRUCT,
    TOK_UNION,
    TOK_ENUM,
    
    /* Keywords - Type qualifiers */
    TOK_CONST,
    TOK_VOLATILE,
    
    /* Keywords - Statements */
    TOK_IF,
    TOK_ELSE,
    TOK_SWITCH,
    TOK_CASE,
    TOK_DEFAULT,
    TOK_WHILE,
    TOK_DO,
    TOK_FOR,
    TOK_GOTO,
    TOK_CONTINUE,
    TOK_BREAK,
    TOK_RETURN,
    
    /* Keywords - Other (C89) */
    TOK_SIZEOF,
    
    /* C99 Keywords */
    TOK_INLINE,         /* inline */
    TOK_RESTRICT,       /* restrict */
    TOK__BOOL,          /* _Bool */
    TOK__COMPLEX,       /* _Complex */
    TOK__IMAGINARY,     /* _Imaginary */
    
    /* C11 Keywords */
    TOK__ALIGNAS,       /* _Alignas */
    TOK__ALIGNOF,       /* _Alignof */
    TOK__ATOMIC,        /* _Atomic */
    TOK__GENERIC,       /* _Generic */
    TOK__NORETURN,      /* _Noreturn */
    TOK__STATIC_ASSERT, /* _Static_assert */
    TOK__THREAD_LOCAL,  /* _Thread_local */
    
    /* C23 Keywords */
    TOK_TRUE,           /* true */
    TOK_FALSE,          /* false */
    TOK_NULLPTR,        /* nullptr */
    TOK_CONSTEXPR,      /* constexpr */
    TOK_TYPEOF,         /* typeof */
    TOK_TYPEOF_UNQUAL,  /* typeof_unqual */
    TOK__BITINT,        /* _BitInt */
    TOK_ALIGNAS,        /* alignas (C23 alternative to _Alignas) */
    TOK_ALIGNOF,        /* alignof (C23 alternative to _Alignof) */
    TOK_BOOL,           /* bool (C23 alternative to _Bool) */
    TOK_STATIC_ASSERT,  /* static_assert (C23 alternative to _Static_assert) */
    TOK_THREAD_LOCAL,   /* thread_local (C23 alternative to _Thread_local) */

    /* GNU extensions */
    TOK_ATTRIBUTE,      /* __attribute__ */
    TOK_ASM,            /* __asm__ / asm (stmt-level inline assembly) */

    /* Operators - Arithmetic */
    TOK_PLUS,           /* + */
    TOK_MINUS,          /* - */
    TOK_STAR,           /* * */
    TOK_SLASH,          /* / */
    TOK_PERCENT,        /* % */
    
    /* Operators - Comparison */
    TOK_EQ,             /* == */
    TOK_NE,             /* != */
    TOK_LT,             /* < */
    TOK_GT,             /* > */
    TOK_LE,             /* <= */
    TOK_GE,             /* >= */
    
    /* Operators - Logical */
    TOK_AND,            /* && */
    TOK_OR,             /* || */
    TOK_NOT,            /* ! */
    
    /* Operators - Bitwise */
    TOK_AMP,            /* & */
    TOK_PIPE,           /* | */
    TOK_CARET,          /* ^ */
    TOK_TILDE,          /* ~ */
    TOK_LSHIFT,         /* << */
    TOK_RSHIFT,         /* >> */
    
    /* Operators - Assignment */
    TOK_ASSIGN,         /* = */
    TOK_PLUS_ASSIGN,    /* += */
    TOK_MINUS_ASSIGN,   /* -= */
    TOK_STAR_ASSIGN,    /* *= */
    TOK_SLASH_ASSIGN,   /* /= */
    TOK_PERCENT_ASSIGN, /* %= */
    TOK_AMP_ASSIGN,     /* &= */
    TOK_PIPE_ASSIGN,    /* |= */
    TOK_CARET_ASSIGN,   /* ^= */
    TOK_LSHIFT_ASSIGN,  /* <<= */
    TOK_RSHIFT_ASSIGN,  /* >>= */
    
    /* Operators - Increment/Decrement */
    TOK_INC,            /* ++ */
    TOK_DEC,            /* -- */
    
    /* Operators - Other */
    TOK_ARROW,          /* -> */
    TOK_DOT,            /* . */
    TOK_QUESTION,       /* ? */
    TOK_COLON,          /* : */
    TOK_COMMA,          /* , */
    TOK_SEMICOLON,      /* ; */
    
    /* Delimiters */
    TOK_LPAREN,         /* ( */
    TOK_RPAREN,         /* ) */
    TOK_LBRACKET,       /* [ */
    TOK_RBRACKET,       /* ] */
    TOK_LBRACE,         /* { */
    TOK_RBRACE,         /* } */
    
    /* Preprocessor (after preprocessing, these shouldn't appear) */
    TOK_HASH,           /* # */
    TOK_HASH_HASH,      /* ## */
    
    /* Special */
    TOK_ELLIPSIS,       /* ... */
    TOK_NEWLINE,        /* Used by preprocessor */
    TOK_PRAGMA_PACK,    /* #pragma pack, for the parser (literal.pack) */
    TOK_PRAGMA_FENV_ACCESS, /* #pragma STDC FENV_ACCESS; text ON, OFF or DEFAULT */
    
    /* C23: Attribute syntax */
    TOK_LBRACKET2,      /* [[ (an attribute ends with two TOK_RBRACKET) */

    /* A character no other preprocessing token takes (C11 6.4p1: "each
     * non-white-space character that cannot be one of the above"), or an
     * ill-formed UTF-8 sequence: text is its bytes.  It stands in skipped
     * groups, macro arguments, stringizing and #error; past preprocessing
     * its diagnostic is reported, which ends the compilation. */
    TOK_OTHER,
    
    TOK_COUNT
} mcc_token_type_t;

/* Integer literal suffix */
typedef enum {
    INT_SUFFIX_NONE = 0,
    INT_SUFFIX_U    = 1,    /* unsigned */
    INT_SUFFIX_L    = 2,    /* long */
    INT_SUFFIX_UL   = 3,    /* unsigned long */
    INT_SUFFIX_LL   = 4,    /* long long (C99, but we track it) */
    INT_SUFFIX_ULL  = 5     /* unsigned long long */
} mcc_int_suffix_t;

/* Float literal suffix */
typedef enum {
    FLOAT_SUFFIX_NONE = 0,  /* double */
    FLOAT_SUFFIX_F,         /* float */
    FLOAT_SUFFIX_L          /* long double */
} mcc_float_suffix_t;

/* An error a preprocessing token carries from the lexer, reported where the
 * token is converted to a token (C11 5.1.1.2 phase 7) or evaluated by #if:
 * a stray character, or a preprocessing number no constant matches. */
typedef struct mcc_token_diagnostic {
    mcc_location_t location;
    const char *error;
    const char *notes[2];  /* NULL: none */
    /* The error of the quotation mark look-alike whose seeming literal the
     * token stands in: once that one is reported, this one is not; NULL:
     * none. */
    const struct mcc_token_diagnostic *quoted_by;
    /* Reported once, however many copies of the token macro expansion
     * makes. */
    bool reported;
} mcc_token_diagnostic_t;

/* What a #pragma pack does to the alignment cap of record members. */
typedef enum {
    PACK_SET,   /* pack(n), or pack() for none */
    PACK_PUSH,  /* pack(push[, name][, n]): saves the cap, then sets n if given */
    PACK_POP    /* pack(pop[, name][, n]): restores the cap saved (by `name`), then sets n if given */
} mcc_pack_action_t;

/* Token structure */
typedef struct mcc_token {
    mcc_token_type_t type;
    mcc_location_t location;
    
    /* Token text (for identifiers, literals) */
    const char *text;
    size_t text_len;
    
    /* Raw text from source (with quotes for strings/chars, for preprocessor output) */
    const char *raw_text;
    
    /* Literal values */
    union {
        struct {
            uint64_t value;
            mcc_int_suffix_t suffix;
            unsigned radix;  /* 10, 16, 8 or 2 as written */
        } int_val;
        
        struct {
            double value;
            mcc_float_suffix_t suffix;
        } float_val;
        
        struct {
            int value;  /* Character code (source, UTF-8 or a code point) */
            bool prefixed;  /* L, u, U or u8: not a plain char constant */
            bool numeric;   /* an octal or hexadecimal escape: the value as written */
            bool invalid;   /* a source byte that is no UTF-8 character */
        } char_val;
        
        struct {
            const char *value;  /* the source's bytes, UTF-8 */
            size_t length;
            bool wide;  /* L, u or U: wide characters (u8 is narrow) */
            bool utf8;  /* u8: UTF-8 whatever the execution character set */
            /* One flag per byte of value: set for an octal or hexadecimal
             * escape's byte, kept as written (NULL: none). */
            const unsigned char *numeric;
        } string_val;

        struct {
            mcc_pack_action_t action;
            size_t value;           /* the cap in bytes; 0: none */
            bool has_value;
            const char *name;       /* a push or pop label, or NULL */
        } pack;
    } literal;
    
    /* For preprocessor: is at beginning of line? */
    bool at_bol;
    
    /* Has whitespace before this token? */
    bool has_space;

    /* NULL: none. */
    mcc_token_diagnostic_t *diagnostic;

    /* Next token in list (for preprocessor) */
    struct mcc_token *next;
} mcc_token_t;

/* Token utilities */
const char *mcc_token_type_name(mcc_token_type_t type);
const char *mcc_token_to_string(mcc_token_t *tok);
bool mcc_token_is_keyword(mcc_token_type_t type);
bool mcc_token_is_type_specifier(mcc_token_type_t type);
bool mcc_token_is_type_qualifier(mcc_token_type_t type);
bool mcc_token_is_storage_class(mcc_token_type_t type);
bool mcc_token_is_assignment_op(mcc_token_type_t type);
bool mcc_token_is_comparison_op(mcc_token_type_t type);
bool mcc_token_is_unary_op(mcc_token_type_t type);

#endif /* MCC_TOKEN_H */
