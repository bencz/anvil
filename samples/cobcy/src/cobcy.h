/* cobcy: a COBOL compiler that generates code through ANVIL.  Declarations
 * shared by the compiler's sources: options and diagnostics, the source
 * reader and lexer, the abstract syntax tree the parser builds, the data
 * layout and the code generator's entry points. */
#ifndef COBCY_H
#define COBCY_H

#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

#include "../coblib/cob.h"
#include "../coblib/cob_screen.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef enum source_format {
    FORMAT_AUTO,
    FORMAT_FIXED,
    FORMAT_FREE
} source_format;

typedef struct options {
    const char *source;
    const char *output;
    anvil_arch_t arch;
    anvil_abi_t abi;
    const char *cpu;
    anvil_opt_level_t opt_level;
    bool dump_ir;
    bool no_main;
    bool debugging_lines;
    /* -g: source-level debug information (each paragraph's and statement's line). */
    bool debug_info;
    source_format format;
    const char *print_spool;
    const char *print_command;
    /* -compile-time=: the compilation time WHEN-COMPILED returns, as
     * YYYYMMDDHHMMSS in UTC (NULL: the time of the compilation). */
    const char *compile_time;
    /* The screen's driver the generated main chooses (cob_screen_driver). */
    int screen_driver;
    const char **copy_paths;
    size_t copy_path_count;
} options;

extern options cobcy_options;

/* Memory and growable arrays (util.c).  The compiler is short-lived: the
 * syntax tree is freed with the process. */
void *xmalloc(size_t size);
void *xcalloc(size_t count, size_t size);
void *xrealloc(void *memory, size_t size);
char *xstrdup(const char *text);
char *xstrndup(const char *text, size_t length);
char *xprintf(const char *format, ...) __attribute__((format(printf, 1, 2)));

typedef struct vec {
    void **items;
    size_t count;
    size_t capacity;
} vec;

void vec_push(vec *v, void *item);
#define VEC_AT(v, i) ((v).items[i])

typedef struct location {
    const char *file;
    int line;
} location;

/* Diagnostics: "file:line: error: message" on standard error. */
void error_at(location loc, const char *format, ...) __attribute__((format(printf, 2, 3)));
void warning_at(location loc, const char *format, ...) __attribute__((format(printf, 2, 3)));
_Noreturn void fatal_error(const char *format, ...) __attribute__((format(printf, 1, 2)));
int error_count(void);

/* Tokens (lexer.c).  Words are folded to lowercase; a string literal's text
 * is its bytes (quotes removed, doubled quotes single, hexadecimal decoded),
 * `length` their count; a number's text is as written. */
typedef enum token_kind {
    TOK_EOF,
    TOK_WORD,
    TOK_NUMBER,
    TOK_STRING,
    TOK_PICTURE,
    TOK_PERIOD,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_PLUS,
    TOK_MINUS,
    TOK_STAR,
    TOK_SLASH,
    TOK_POWER,
    TOK_EQUAL,
    TOK_LESS,
    TOK_GREATER,
    TOK_LESS_EQUAL,
    TOK_GREATER_EQUAL,
    TOK_NOT_EQUAL,
    TOK_COLON,
    TOK_AMPERSAND,
    TOK_PSEUDO
} token_kind;

typedef struct token {
    token_kind kind;
    char *text;
    size_t length;
    location loc;
    bool debug;
    /* A comma or semicolon separates it from the token before ("B, (C)"
     * is not a subscripted B). */
    bool after_comma;
} token;

/* The source reader (source.c): a file's logical text, its lines in
 * reference format or free format resolved to program text, each character
 * with its source line. */
typedef struct source_text {
    const char *file;
    char *text;
    int *lines;
    size_t length;
    bool *debug;
} source_text;

bool source_read(const char *path, source_format format, source_text *out);
/* The copybook `name` (OF/IN `library`, may be NULL) next to `including`,
 * in the -I directories, with the extensions .cpy, .cbl, .cob or none (lowercase or
 * uppercase); a library that is not a directory is ignored. */
char *source_find_copybook(const char *name, const char *library, const char *including);

/* The lexer (lexer.c): tokens of a source file after COPY and REPLACE. */
typedef struct lexer lexer;
lexer *lexer_open(const char *path);
/* Whether the source file (not its copybooks) holds END PROGRAM `name`: a program without it contains no program, so
 * a program after it is the next one, not one nested in it. */
bool lexer_has_end_program(const lexer *lex, const char *name);
token lexer_next(lexer *lex);
/* DECIMAL-POINT IS COMMA: a comma between digits is a decimal point. */
void lexer_set_decimal_comma(lexer *lex, bool on);
/* Whether the debugging lines (D in column 7) are compiled. */
void lexer_set_debugging(lexer *lex, bool on);
bool lexer_debugging(const lexer *lex);
/* Skips an identification division comment-entry: the rest of the current
 * line and the lines up to one that starts with a paragraph or division
 * header (the parser has consumed the paragraph's period and nothing more). */
void lexer_skip_comment_entry(lexer *lex);
/* Whether a word (any case) names a paragraph of comment entries: AUTHOR, INSTALLATION, DATE-WRITTEN, DATE-COMPILED,
 * SECURITY, REMARKS. */
bool is_comment_paragraph(const char *word, size_t length);

/* Data.  LEVELS_MAX bounds the items on a path from a record down (levels 01 to 49) and so the subscripts of an
 * item; INDEX_SIZE is an index name's (or USAGE INDEX item's) storage, a 32-bit integer, of which INT32_DIGITS
 * digits always fit (10^9 - 1 < 2^31): the most an integer of the source (an OCCURS count, a record length) may
 * have.  ITEM_SIZE_MAX bounds an item's bytes with its occurrences (1 GiB), so that offsets and sizes stay ints. */
enum { LEVELS_MAX = 64, INDEX_SIZE = 4, INT32_DIGITS = 9, ITEM_SIZE_MAX = 1 << 30 };
/* `value` as `size` bytes in the target's byte order. */
void target_integer(uint64_t value, int size, bool big_endian, unsigned char *out);

typedef enum figurative {
    FIG_NONE,
    FIG_ZERO,
    FIG_SPACE,
    FIG_HIGH_VALUE,
    FIG_LOW_VALUE,
    FIG_QUOTE,
    FIG_NULL
} figurative;

typedef enum literal_kind {
    LIT_NUMERIC,
    LIT_ALPHANUMERIC,
    LIT_FIGURATIVE
} literal_kind;

/* A numeric literal holds its digits without sign and point (`bytes`),
 * their count, its scale and sign; `text` is as written. */
typedef struct literal {
    literal_kind kind;
    bool all;
    figurative figurative;
    char *bytes;
    size_t length;
    bool negative;
    int scale;
    int digits;
    char *text;
    location loc;
} literal;

int64_t literal_integer(const literal *lit);
literal figurative_literal(figurative fig, location loc);

typedef enum category {
    CAT_NONE,
    CAT_GROUP,
    CAT_ALPHABETIC,
    CAT_ALPHANUMERIC,
    CAT_ALPHANUMERIC_EDITED,
    CAT_NUMERIC,
    CAT_NUMERIC_EDITED,
    CAT_INDEX,
    CAT_POINTER
} category;

/* A PICTURE: its category, character positions (an S counts only when the
 * sign is separate), digit positions and scale (cob_attr), and the
 * canonical expanded picture of an edited item. */
typedef struct picture {
    category category;
    int size;
    int digits;
    int scale;
    bool is_signed;
    char *edited;
} picture;

/* picture.c: false, with a message in `error`, for an invalid picture. */
bool picture_parse(const char *text, bool decimal_comma, char currency, picture *out, char *error, size_t error_size);

typedef enum usage {
    USAGE_NONE,
    USAGE_DISPLAY,
    USAGE_BINARY,
    USAGE_COMP5,
    USAGE_PACKED,
    USAGE_FLOAT,
    USAGE_DOUBLE,
    USAGE_INDEX,
    USAGE_POINTER
} usage;

typedef enum storage_section {
    SECTION_WORKING,
    SECTION_LOCAL,
    SECTION_LINKAGE,
    SECTION_FILE,
    SECTION_SCREEN,
    SECTION_SPECIAL
} storage_section;

typedef struct program program;
typedef struct data_item data_item;
typedef struct file_def file_def;
typedef struct expr expr;
typedef struct ref ref;
typedef struct cond cond;
typedef struct stmt stmt;
typedef struct section section;
typedef struct paragraph paragraph;

/* A name with its qualifiers (a OF b OF c), resolved later. */
typedef struct qualname {
    char *name;
    vec qualifiers;
    location loc;
} qualname;

typedef struct value_range {
    literal from;
    literal thru;
    bool has_thru;
} value_range;

typedef struct occurs_key {
    bool ascending;
    qualname name;
    data_item *item;
} occurs_key;

/* The screen clauses of a SCREEN SECTION item, or of an operand of an
 * extended DISPLAY or ACCEPT (AT, LINE, COLUMN, WITH ...): its place (a
 * literal or an identifier; `position` an AT item or literal of the form
 * LLCC or LLLCCC), colors, COB_SCREEN_* flags, FROM, TO (USING sets both),
 * PROMPT character and, for ACCEPT, UPDATE and the TIMEOUT in milliseconds
 * (an expression of seconds, or of hundredths with BEFORE TIME). */
typedef struct screen_info {
    expr *line;
    expr *column;
    expr *position;
    expr *foreground;
    expr *background;
    int flags;
    ref *from;
    ref *to;
    int prompt;
    bool update;
    expr *timeout;
    bool timeout_hundredths;
} screen_info;

struct data_item {
    char *name;
    int level;
    location loc;
    program *program;
    storage_section section;
    data_item *parent;
    data_item *first_child;
    data_item *last_child;
    data_item *next_sibling;
    file_def *file;
    char *picture_text;
    picture pic;
    usage usage;
    bool sign_leading;
    bool sign_separate;
    bool sign_clause;
    bool justified;
    bool blank_zero;
    bool synchronized;
    bool is_global;
    bool is_external;
    bool is_filler;
    bool is_index_name;
    int occurs_min;
    int occurs_max;
    qualname *depending_name;
    data_item *depending;
    vec keys;
    vec index_names;
    data_item *redefines;
    qualname *renames_from;
    qualname *renames_thru;
    bool has_value;
    literal value;
    vec condition_values;
    /* A condition name's WHEN SET TO FALSE value (SET ... TO FALSE stores it). */
    bool has_false_value;
    literal false_value;
    /* Layout (layout.c): category and size of the item, its offset from
     * the start of its record (the level-01 or 77 item) and, for a table
     * element, the size of one occurrence. */
    category category;
    int size;
    int offset;
    /* A record's storage: its size, or more when a larger record
     * REDEFINES it. */
    int storage_size;
    int digits;
    int scale;
    bool is_signed;
    data_item *record;
    screen_info *screen;
    /* Code generation. */
    anvil_value_t *field;
    anvil_value_t *storage;
    /* A screen item's descriptor table (cob_screen_item, one entry for it
     * and each item it contains), made when a statement first uses it. */
    anvil_value_t *screen_table;
};

/* The subscripted dimensions of an item: its own OCCURS and its parents'. */
int item_dimensions(const data_item *item);
/* Whether a table element or anything below it has OCCURS DEPENDING ON. */
data_item *item_odo(const data_item *item);

typedef enum organization_kind {
    ORG_SEQUENTIAL = COB_ORG_SEQUENTIAL,
    ORG_LINE_SEQUENTIAL = COB_ORG_LINE_SEQUENTIAL,
    ORG_RELATIVE = COB_ORG_RELATIVE,
    ORG_INDEXED = COB_ORG_INDEXED
} organization_kind;

typedef struct file_key {
    qualname name;
    data_item *item;
    bool duplicates;
} file_key;

struct file_def {
    char *name;
    location loc;
    program *program;
    organization_kind organization;
    int access;
    bool optional;
    bool is_sort;
    bool is_special;
    bool is_printer;
    bool print_file;
    bool is_global;
    bool is_external;
    char *assign_name;
    qualname *assign_item_name;
    /* VALUE OF FILE-ID IS data-name: assign_item_name is that name, and must name an item. */
    bool file_id_item;
    data_item *assign_item;
    char *file_id;
    qualname *status_name;
    data_item *status;
    qualname *relative_key_name;
    data_item *relative_key;
    vec keys;
    int record_min;
    int record_max;
    bool record_varying;
    qualname *depending_name;
    data_item *depending;
    vec records;
    section *use_section;
    int record_size;
    /* Code generation. */
    anvil_value_t *slot;
    anvil_value_t *desc;
    anvil_value_t *area;
    anvil_value_t *record_field;
};

/* A reference to data in the procedure division: an item (subscripted,
 * reference-modified), a literal, a figurative constant, an intrinsic
 * function, or LENGTH OF / ADDRESS OF an item. */
typedef enum ref_kind {
    REF_ITEM,
    REF_LITERAL,
    REF_FUNCTION,
    REF_LENGTH_OF,
    REF_ADDRESS_OF
} ref_kind;

struct ref {
    ref_kind kind;
    location loc;
    data_item *item;
    vec subscripts;
    expr *refmod_start;
    expr *refmod_length;
    literal lit;
    int function;
    vec arguments;
};

typedef enum expr_kind {
    EXPR_OPERAND,
    EXPR_ADD,
    EXPR_SUBTRACT,
    EXPR_MULTIPLY,
    EXPR_DIVIDE,
    EXPR_POWER,
    EXPR_NEGATE
} expr_kind;

struct expr {
    expr_kind kind;
    location loc;
    expr *left;
    expr *right;
    ref *operand;
};

typedef enum relation {
    REL_EQUAL,
    REL_NOT_EQUAL,
    REL_LESS,
    REL_LESS_EQUAL,
    REL_GREATER,
    REL_GREATER_EQUAL
} relation;

typedef enum class_kind {
    CLASS_NUMERIC,
    CLASS_ALPHABETIC,
    CLASS_ALPHABETIC_LOWER,
    CLASS_ALPHABETIC_UPPER,
    CLASS_USER
} class_kind;

typedef enum cond_kind {
    COND_AND,
    COND_OR,
    COND_NOT,
    COND_RELATION,
    COND_CLASS,
    COND_SIGN,
    COND_NAME,
    COND_CONSTANT
} cond_kind;

typedef struct user_class {
    char *name;
    unsigned char set[256];
    anvil_value_t *table;
} user_class;

struct cond {
    cond_kind kind;
    location loc;
    cond *left;
    cond *right;
    expr *subject;
    expr *object;
    /* COND_RELATION: the operator; COND_SIGN: the subject's relation to zero (POSITIVE >, NEGATIVE <, ZERO =). */
    relation relation;
    class_kind class_kind;
    user_class *user_class;
    /* COND_NAME: the condition name. */
    ref *name;
    bool constant;
};

/* Statements. */
typedef enum stmt_kind {
    ST_ACCEPT,
    ST_ALTER,
    ST_ARITHMETIC,
    ST_CALL,
    ST_CANCEL,
    ST_CLOSE,
    ST_CONTINUE,
    ST_DELETE,
    ST_DISPLAY,
    ST_EVALUATE,
    ST_EXIT,
    ST_GOBACK,
    ST_GO_TO,
    ST_IF,
    ST_INITIALIZE,
    ST_INSPECT,
    ST_MOVE,
    ST_NEXT_SENTENCE,
    ST_OPEN,
    ST_PERFORM,
    ST_READ,
    ST_RELEASE,
    ST_RETURN,
    ST_REWRITE,
    ST_SEARCH,
    ST_SET,
    ST_SORT,
    ST_START,
    ST_STOP_RUN,
    ST_STRING,
    ST_UNSTRING,
    ST_WRITE
} stmt_kind;

typedef enum arith_op {
    ARITH_ADD,
    ARITH_SUBTRACT,
    ARITH_MULTIPLY,
    ARITH_DIVIDE,
    ARITH_COMPUTE
} arith_op;

typedef struct arith_target {
    ref *target;
    bool rounded;
} arith_target;

/* A procedure name in GO TO, PERFORM, SORT: a paragraph (OF/IN a section)
 * or a section. */
typedef struct procref {
    char *name;
    char *qualifier;
    location loc;
    section *from;
    paragraph *paragraph;
    section *section;
} procref;

typedef enum exit_kind {
    EXIT_PLAIN,
    EXIT_PROGRAM,
    EXIT_PARAGRAPH,
    EXIT_SECTION,
    EXIT_PERFORM,
    EXIT_PERFORM_CYCLE
} exit_kind;

typedef enum perform_kind {
    PERFORM_ONCE,
    PERFORM_TIMES,
    PERFORM_UNTIL,
    PERFORM_VARYING
} perform_kind;

typedef struct perform_varying {
    ref *variable;
    expr *from;
    expr *by;
    cond *until;
} perform_varying;

typedef enum evaluate_object_kind {
    EVAL_ANY,
    EVAL_TRUE,
    EVAL_FALSE,
    EVAL_CONDITION,
    EVAL_VALUE
} evaluate_object_kind;

typedef struct evaluate_subject {
    evaluate_object_kind kind;
    expr *value;
    cond *condition;
} evaluate_subject;

typedef struct evaluate_object {
    evaluate_object_kind kind;
    bool negated;
    cond *condition;
    expr *value;
    expr *thru;
} evaluate_object;

/* WHEN a ALSO b ... [WHEN ...] statements: `alternatives` holds one vec of
 * evaluate_object per WHEN line. */
typedef struct evaluate_when {
    vec alternatives;
    vec statements;
} evaluate_when;

typedef enum display_target {
    DISPLAY_CONSOLE,
    DISPLAY_ERROR,
    DISPLAY_FILE
} display_target;

typedef enum accept_source {
    ACCEPT_CONSOLE,
    ACCEPT_DATE,
    ACCEPT_DATE_YYYYMMDD,
    ACCEPT_DAY,
    ACCEPT_DAY_YYYYDDD,
    ACCEPT_DAY_OF_WEEK,
    ACCEPT_TIME,
    /* The screen's size, the CRT STATUS of the last ACCEPT. */
    ACCEPT_LINES,
    ACCEPT_COLUMNS,
    ACCEPT_ESCAPE_KEY
} accept_source;

typedef struct inspect_region {
    bool after;
    ref *delimiter;
} inspect_region;

typedef struct inspect_phrase {
    int mode;
    ref *counter;
    ref *pattern;
    ref *by;
    vec regions;
} inspect_phrase;

typedef struct string_source {
    ref *source;
    ref *delimiter;
} string_source;

typedef struct unstring_delimiter {
    ref *delimiter;
    bool all;
} unstring_delimiter;

typedef struct unstring_target {
    ref *target;
    ref *delimiter;
    ref *count;
} unstring_target;

typedef struct call_argument {
    int mode;
    ref *value;
    bool omitted;
} call_argument;

enum { CALL_BY_REFERENCE, CALL_BY_CONTENT, CALL_BY_VALUE };

typedef struct open_file {
    int mode;
    file_def *file;
    bool no_rewind;
} open_file;

typedef struct sort_key {
    bool descending;
    ref *key;
} sort_key;

typedef struct initialize_replacing {
    category category;
    ref *value;
} initialize_replacing;

typedef enum set_kind {
    SET_TO,
    SET_UP,
    SET_DOWN,
    SET_TRUE,
    SET_FALSE
} set_kind;

typedef struct search_when {
    cond *condition;
    vec statements;
} search_when;

struct stmt {
    stmt_kind kind;
    location loc;
    /* Conditional phrases: AT END / INVALID KEY / ON SIZE ERROR / ON
     * OVERFLOW / ON EXCEPTION (`on`) and their NOT forms (`not_on`);
     * `has_on` and `has_not_on` say which were written. */
    vec on;
    vec not_on;
    bool has_on;
    bool has_not_on;
    union {
        struct {
            ref *target;
            accept_source source;
            screen_info *screen;
        } accept;
        struct {
            arith_op op;
            vec operands;
            expr *second;
            vec targets;
            bool giving;
            bool by;
            bool corresponding;
            ref *remainder;
            expr *expression;
        } arith;
        struct {
            ref *target;
            vec arguments;
            ref *returning;
        } call;
        struct {
            vec targets;
        } cancel;
        struct {
            vec files;
            vec options;
        } close;
        struct {
            file_def *file;
        } del;
        struct {
            vec operands;
            vec screens;
            display_target target;
            file_def *file;
            bool no_advancing;
        } display;
        struct {
            vec subjects;
            vec whens;
            vec other;
        } evaluate;
        struct {
            exit_kind kind;
        } exit;
        struct {
            vec targets;
            ref *depending;
        } go_to;
        struct {
            vec from;
            vec to;
        } alter;
        struct {
            cond *condition;
            vec then_part;
            vec else_part;
        } if_;
        struct {
            vec targets;
            vec replacing;
            bool filler;
        } initialize;
        struct {
            ref *target;
            vec tallying;
            vec replacing;
            ref *from;
            ref *to;
            vec converting_regions;
            bool converting;
        } inspect;
        struct {
            ref *source;
            vec targets;
            bool corresponding;
        } move;
        struct {
            vec files;
        } open;
        struct {
            procref *from;
            procref *thru;
            bool is_inline;
            vec body;
            perform_kind kind;
            expr *times;
            cond *until;
            bool test_after;
            vec varying;
        } perform;
        struct {
            file_def *file;
            int how;
            ref *into;
            data_item *key;
        } read;
        struct {
            data_item *record;
            ref *from;
        } release;
        struct {
            file_def *file;
            ref *into;
        } ret;
        struct {
            data_item *record;
            file_def *file;
            ref *from;
            int advancing;
            expr *lines;
        } write;
        struct {
            ref *table;
            ref *varying;
            vec whens;
            bool all;
        } search;
        struct {
            set_kind kind;
            vec targets;
            expr *value;
        } set;
        struct {
            file_def *file;
            vec keys;
            procref *input_from;
            procref *input_thru;
            vec using_files;
            procref *output_from;
            procref *output_thru;
            vec giving_files;
        } sort;
        struct {
            file_def *file;
            int relation;
            data_item *key;
        } start;
        struct {
            expr *status;
        } stop;
        struct {
            vec sources;
            ref *target;
            ref *pointer;
        } string;
        struct {
            ref *source;
            vec delimiters;
            vec targets;
            ref *pointer;
            ref *tallying;
        } unstring;
    } u;
};

/* The procedure division: sections of paragraphs of sentences of
 * statements.  Statements before the first paragraph or section header
 * form an unnamed paragraph of an unnamed section. */
typedef struct sentence {
    vec statements;
    location loc;
} sentence;

struct paragraph {
    char *name;
    location loc;
    section *section;
    vec sentences;
    int id;
    bool range_end;
    anvil_block_t *block;
    anvil_block_t *end_block;
    /* A paragraph an ALTER changes: its GO TO's targets (the first the
     * written one, possibly none) and the number of the current one. */
    vec alter_targets;
    anvil_value_t *alter_state;
};

struct section {
    char *name;
    location loc;
    vec paragraphs;
    int id;
    bool declarative;
    bool range_end;
    bool use_error;
    int use_mode;
    vec use_files;
    anvil_block_t *block;
    anvil_block_t *end_block;
};

typedef struct mnemonic {
    char *name;
    char *device;
    file_def *file;
} mnemonic;

typedef struct switch_condition {
    char *name;
    bool truth;
} switch_condition;

typedef struct symbolic_char {
    char *name;
    unsigned char value;
} symbolic_char;

typedef struct using_param {
    int mode;
    data_item *item;
    qualname name;
} using_param;

/* A program: its data, files and procedure division, and the programs
 * nested in it. */
struct program {
    char *name;
    char *symbol;
    location loc;
    program *parent;
    vec children;
    bool common;
    bool initial;
    bool recursive;
    bool decimal_comma;
    char currency;
    bool debugging_mode;
    vec mnemonics;
    vec classes;
    vec symbolics;
    vec switch_conditions;
    qualname *crt_status;
    qualname *cursor;
    data_item *crt_status_item;
    data_item *cursor_item;
    vec records;
    vec files;
    vec using_params;
    qualname *returning_name;
    data_item *returning;
    vec sections;
    vec procedure_refs;
    data_item *return_code;
    /* Symbol table (layout.c). */
    struct symtab *symbols;
    /* Code generation (cg_proc.c). */
    anvil_func_t *function;
    bool cancelled_used;
    anvil_value_t *cancel_flag;
};

expr *expr_of_ref(ref *r);

/* Intrinsic functions (parse_expr.c): the result category and the argument
 * counts of each enum cob_function. */
typedef enum function_result {
    FUNCTION_NUMERIC,
    FUNCTION_ALPHANUMERIC,
    /* MAX and MIN: the category of their arguments. */
    FUNCTION_AS_ARGUMENTS
} function_result;

typedef struct function_info {
    const char *name;
    int function;
    function_result result;
    int min_arguments;
    int max_arguments;
} function_info;

const function_info *function_lookup(const char *name);
const function_info *function_by_code(int function);

/* The parser (parse*.c): every program of a source file, outermost ones in
 * order (each with the programs it contains); none when the file cannot be
 * read.  Syntax errors are counted (error_count) and the programs kept. */
vec parse_source(const char *path);
/* The assembler symbol of a program name: lowercase, every character other
 * than a letter or digit an '_' (a leading digit after an '_'). */
char *program_symbol(const char *name);

/* Layout and names (layout.c). */
struct symtab *symtab_create(void);
void symtab_add_item(program *prog, data_item *item);
void symtab_add_file(program *prog, file_def *file);
/* The data item a qualified name designates in `prog` (or a containing
 * program's GLOBAL item); NULL after a diagnostic. */
data_item *resolve_item(program *prog, const qualname *name);
data_item *find_item(program *prog, const qualname *name, bool report);
file_def *find_file(program *prog, const char *name);
/* Lays out every record of the program: sizes, offsets, categories. */
bool layout_program(program *prog);
/* The value an elementary item without VALUE starts with, and INITIALIZE gives it: SPACE for the alphanumeric
 * categories (alphabetic and alphanumeric edited included), ZERO for the others. */
literal initial_fill(const data_item *item);
/* The image of a record's initial content (VALUE clauses, and every other
 * item initialized as INITIALIZE does) for the target of `target`:
 * `record->size` bytes. */
unsigned char *record_image(const data_item *record, anvil_ctx_t *target);
/* Encodes a literal as the storage of an elementary item on the target of
 * `target` (its byte order and floating-point format), as a MOVE of it
 * would; false, with an error, when the target cannot hold the value. */
bool encode_value(const data_item *item, const literal *lit, unsigned char *out, anvil_ctx_t *target);
/* The run-time attributes of an item, and of a literal as a field (its
 * bytes and size); coblib's own routines encode compile-time images. */
cob_attr group_attr(void);
void item_attr(const data_item *item, cob_attr *attr);
void literal_attr(const literal *lit, cob_attr *attr, unsigned char **data, int32_t *size);
/* The data literal_attr gave, freed when it is a copy (a negative number's, with its sign). */
void literal_data_release(const literal *lit, unsigned char *data);
/* Whether the bytes of a native item (COMP-5, COMP-1, COMP-2, INDEX,
 * POINTER) are in the target's order, not the host's. */
bool item_is_native(const data_item *item);
/* The elementary items of a group that CORRESPONDING pairs. */
void corresponding_pairs(data_item *source, data_item *target, bool numeric_only, vec *sources, vec *targets);

/* Code generation (cg*.c). */
bool codegen_program_set(vec *programs);

#endif
