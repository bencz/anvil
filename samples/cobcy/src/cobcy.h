/* cobcy: a COBOL compiler that generates code through ANVIL.  Declarations
 * shared by the compiler's sources. */
#ifndef COBCY_H
#define COBCY_H

#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

#include "../coblib/cob.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Options (main.c). */
typedef struct options {
    const char *source;
    const char *output;
    anvil_arch_t arch;
    const char *cpu;
    anvil_opt_level_t opt_level;
    bool dump_ir;
    const char *print_spool;
    const char *print_command;
} options;

extern options cobcy_options;

/* Diagnostics and memory (util.c). */
void cob_error(const char *format, ...) __attribute__((format(printf, 1, 2)));
void cob_warning(const char *format, ...) __attribute__((format(printf, 1, 2)));
void sem_not_implemented(const char *what);
bool cob_error_occurred(void);
void *xcalloc(size_t count, size_t size);
void *xrealloc(void *memory, size_t size);
char *xstrdup(const char *text);

/* The scanner (scanner.l). */
enum { SCANNER_TEXT_MAX = 1024 };
extern int current_line;
extern int64_t scanner_integer;
extern double scanner_float;
extern char scanner_text[SCANNER_TEXT_MAX];
extern FILE *yyin;
int yyparse(void);
int yylex(void);
int yylex_destroy(void);

/* The token stack the grammar's actions share (util.c).  Terminals push
 * their text and value; marks delimit lists. */
typedef enum stack_kind {
    SE_ERROR,
    SE_MARK,
    SE_NULL,
    SE_INTEGER,
    SE_FLOAT,
    SE_STRING,
    SE_IDENTIFIER,
    SE_PICTURE,
    SE_RELATION,
    SE_CLASS,
    SE_CONNECTOR,
    SE_OPERATOR,
    SE_QUOTE
} stack_kind;

typedef enum operator_kind {
    OP_ADD,
    OP_SUBTRACT,
    OP_MULTIPLY,
    OP_DIVIDE,
    OP_LPAREN,
    OP_RPAREN,
    OP_EQUAL
} operator_kind;

typedef struct stack_entry {
    stack_kind kind;
    operator_kind op;
    int64_t ival;
    double fval;
    char *text;
} stack_entry;

/* Pushes the token the scanner just read. */
void push_token(stack_kind kind);
void push_text(stack_kind kind, const char *text, int64_t value);
void push_operator(operator_kind op);
stack_entry *top_token(void);
/* The entry on top; an SE_ERROR entry when the stack is empty. */
stack_entry pop_token(void);
/* The entries above the topmost mark, in source order, and the mark. */
stack_entry *pop_list(size_t *count);
void free_token(stack_entry *entry);
void free_list(stack_entry *list, size_t count);
void clear_stack(void);

/* Pictures (picture.c). */
typedef enum picture_kind {
    PIC_UNDEFINED,
    PIC_INTEGER,
    PIC_FLOAT,
    PIC_STRING
} picture_kind;

typedef struct picture {
    char *text;               /* expanded: "x(3)" is "xxx" */
    uint32_t size;            /* character positions other than insertion characters */
    picture_kind kind;
    uint32_t digits_before;   /* digit positions before the decimal point (cob_picture_scan) */
    uint32_t digits_after;    /* and after it */
    bool is_signed;           /* holds a sign: an unsigned item stores magnitudes */
} picture;

bool picture_set(picture *pic, const char *source);
static inline bool picture_is_numeric(const picture *pic)
{
    return pic->kind == PIC_INTEGER || pic->kind == PIC_FLOAT;
}

/* Symbols (symbol.c). */
typedef enum symbol_kind {
    SYM_RECORD,
    SYM_VARIABLE,
    SYM_FILE,
    SYM_LABEL
} symbol_kind;

typedef enum figurative {
    FIG_NONE,
    FIG_ZERO,
    FIG_SPACE
} figurative;

typedef struct cobol_file cobol_file;
typedef struct symbol symbol;

struct symbol {
    char *name;
    symbol_kind kind;
    /* Data items: a record (group) or a variable (elementary). */
    int level;
    symbol *parent;
    symbol **children;
    size_t child_count;
    unsigned field_index;
    picture pic;
    anvil_type_t *type;
    anvil_value_t *global;
    figurative figurative;
    cobol_file *record_file;   /* the file this record is the record area of */
    /* Files. */
    cobol_file *file;
    /* Paragraphs. */
    struct paragraph *paragraph;
};

symbol *symbol_find(const char *name);
symbol *symbol_add(const char *name, symbol_kind kind);
/* The data item `name`, or NULL after a diagnostic. */
symbol *lookup_data(const char *name);
symbol *lookup_variable(const char *name);
/* The C-style form of a COBOL name: '-' becomes '_'. */
char *c_name(const char *prefix, const char *name);
void symbols_free(void);

/* Code generation (codegen.c). */
typedef struct codegen {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    /* The function being built, its entry block (which holds its allocas)
     * and the block its code starts in. */
    anvil_func_t *function;
    anvil_block_t *allocas;
    anvil_block_t *body;
    anvil_type_t *i32;
    anvil_type_t *i64;
    anvil_type_t *f64;
    anvil_type_t *byte;
    anvil_type_t *pointer;
} codegen;

extern codegen cg;

bool codegen_init(void);
bool codegen_finish(void);
void cg_begin_function(anvil_func_t *function);
/* Joins the entry block to the body; the caller has terminated the code. */
void cg_end_function(void);
anvil_block_t *cg_block(const char *name);
void cg_set_block(anvil_block_t *block);
/* An unconditional branch; code after it goes to a new unreachable block. */
void cg_branch(anvil_block_t *target);
anvil_value_t *cg_alloca(anvil_type_t *type, const char *name);
anvil_value_t *cg_i32(int32_t value);
anvil_value_t *cg_i64(int64_t value);
anvil_value_t *cg_f64(double value);
anvil_value_t *cg_string(const char *text);
anvil_value_t *cg_byte_pointer(anvil_value_t *pointer);
/* The storage of a data item: a pointer to its type.  The figurative
 * SPACE is a constant of SPACE_LENGTH blanks; ZERO has no storage. */
enum { SPACE_LENGTH = 200 };
anvil_value_t *data_address(const symbol *item);
/* A new internal global of `type`; the caller sets its initializer. */
anvil_value_t *cg_global(const char *name, anvil_type_t *type);

/* The run-time library's entry points (runtime.c). */
typedef enum runtime_function {
    RT_FINISH,
    RT_STOP_RUN,
    RT_CONSOLE,
    RT_WRITE_TEXT,
    RT_WRITE_ALNUM,
    RT_WRITE_INT,
    RT_WRITE_FLOAT,
    RT_READ_ALNUM,
    RT_READ_INT,
    RT_READ_FLOAT,
    RT_MOVE_ALNUM,
    RT_FIT_INT,
    RT_FIT_FLOAT,
    RT_FIT_FLOAT_INT,
    RT_ROUND,
    RT_ACCEPT_INT,
    RT_ACCEPT_FLOAT,
    RT_MOVE_INT_ALNUM,
    RT_MOVE_FLOAT_ALNUM,
    RT_ALNUM_TO_INT,
    RT_ALNUM_TO_FLOAT,
    RT_COMPARE_ALNUM,
    RT_IS_ALPHABETIC,
    RT_ACCEPT_DATE,
    RT_ACCEPT_DAY,
    RT_ACCEPT_TIME,
    RT_ACCEPT_WEEKDAY,
    RT_OPEN,
    RT_CLOSE,
    RT_SET_KEY_INT,
    RT_SET_KEY_ALNUM,
    RT_WRITE_BEGIN,
    RT_REWRITE_BEGIN,
    RT_WRITE_END,
    RT_READ_BEGIN,
    RT_READ_END,
    RT_AT_END,
    RT_COUNT
} runtime_function;

/* Calls a run-time function; returns its result (NULL for void). */
anvil_value_t *rt_call(runtime_function function, anvil_value_t **args, size_t count);
anvil_type_t *rt_file_desc_type(void);
void runtime_reset(void);

/* Values and data movement (value.c). */
typedef enum value_class {
    CLASS_INT,
    CLASS_FLOAT,
    CLASS_ALNUM
} value_class;

/* A source operand: a constant or an elementary data item. */
typedef struct operand {
    value_class cls;
    symbol *item;            /* NULL for a constant */
    const stack_entry *constant;
} operand;

bool operand_from_entry(const stack_entry *entry, operand *out);
operand item_operand(symbol *item);
/* An i1: the i64 or f64 value is zero. */
anvil_value_t *is_zero(anvil_value_t *value);
/* An i64 or f64 value; numeric operands only. */
anvil_value_t *operand_value(const operand *op);
anvil_value_t *convert_numeric(anvil_value_t *value, value_class to);
anvil_value_t *divide_integers(anvil_value_t *dividend, anvil_value_t *divisor);
void store_numeric(const symbol *target, anvil_value_t *value);
bool item_is_writable(const symbol *item);
/* MOVE source TO target (an elementary item). */
void move_operand(const operand *source, symbol *target);
anvil_value_t *alnum_pointer(const operand *op);
anvil_value_t *alnum_length(const operand *op);
const char *constant_text(const stack_entry *entry);
/* Rounds half away from zero to `digits` decimals (f64 in, f64 out). */
anvil_value_t *round_value(anvil_value_t *value, uint32_t digits);
/* Writes (DISPLAY) or reads (ACCEPT) every elementary item of `item`. */
void write_item(anvil_value_t *file, const symbol *item);
void read_item(anvil_value_t *file, const symbol *item);
/* The edited picture passed to the run-time library. */
anvil_value_t *picture_value(const symbol *item);

/* Data division (data.c). */
void sem_start_program(void);
void sem_program_name(void);
void sem_object_computer(void);
void sem_discard(size_t count);
void sem_data_item(void);
void close_records(int level);
void initialize_values(void);

/* Files (fileio.c). */
struct cobol_file {
    symbol *symbol;
    char *data_name;
    char *index_name;
    char *record_name;
    char *key_name;
    const char *print_command;
    int32_t organization;
    int32_t access;
    bool access_given;
    bool special;
    anvil_value_t *slot;
    anvil_value_t *desc;
};

void sem_special_name(void);
void sem_select_begin(void);
void sem_select_end(void);
void sem_file_status(void);
void sem_access_mode(int32_t access);
void sem_organization(int32_t organization);
void sem_record_key(void);
void sem_file_description(void);
void sem_file_record(void);
void files_finish_declarations(void);
void open_special_files(void);
void sem_open(int32_t mode);
void sem_close(void);
void sem_read(void);
void sem_read_end(void);
void sem_write(bool rewrite);
anvil_value_t *file_handle(const cobol_file *file);
/* Relative and indexed files (dBASE III data files). */
bool file_is_keyed(const cobol_file *file);

/* Procedure division (procedure.c). */
void sem_start_code(void);
void sem_end_code(void);
void sem_paragraph(void);
void sem_goto(void);
void sem_perform(void);
void sem_stop_run(void);
void sem_if_begin(void);
void sem_if_condition(void);
void sem_elsif_begin(void);
void sem_else(void);
void sem_if_end(void);
void sem_condition(void);
void sem_condition_open(void);
void sem_condition_close(void);
void sem_connect(void);
void sem_loop_begin(void);
void sem_loop_init(void);
void sem_loop_to(void);
void sem_loop_until(void);
void sem_loop_step(void);
void sem_call_by_content(bool content);
void sem_call(void);

/* Statements (statement.c). */
typedef enum accept_source {
    ACCEPT_CONSOLE,
    ACCEPT_DATE,
    ACCEPT_DAY,
    ACCEPT_WEEKDAY,
    ACCEPT_TIME
} accept_source;

void sem_accept_source(accept_source source);
void sem_accept(void);
void sem_display(void);
void sem_display_upon(void);
void sem_display_upon_console(void);
void sem_display_no_advancing(void);
void sem_move(void);
void sem_rounded(void);
void sem_arithmetic(bool source_first, operator_kind op);
void sem_divide_operands(bool by);
void sem_divide(void);
void sem_divide_end(void);
void sem_compute(void);
void sem_initialize(void);

#endif
