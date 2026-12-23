/* The code generator's shared state and helpers (cg*.c, runtime.c). */
#ifndef COBCY_CODEGEN_H
#define COBCY_CODEGEN_H

#include "cobcy.h"

/* The run-time library's entry points (runtime.c). */
typedef enum runtime_function {
    RT_FINISH,
    RT_STOP_RUN,
    RT_FATAL,
    RT_GET_INT,
    RT_SET_INT,
    RT_DECIMAL_SET_FIELD,
    RT_DECIMAL_SET_INT,
    RT_DECIMAL_ADD,
    RT_DECIMAL_SUBTRACT,
    RT_DECIMAL_MULTIPLY,
    RT_DECIMAL_DIVIDE,
    RT_DECIMAL_POWER,
    RT_DECIMAL_RESCALE,
    RT_DECIMAL_COMPARE,
    RT_DECIMAL_GET_FIELD,
    RT_DECIMAL_GET_INTEGER,
    RT_MOVE,
    RT_REPLICATE,
    RT_COMPARE,
    RT_IS_NUMERIC,
    RT_IS_ALPHABETIC,
    RT_IS_CLASS,
    RT_CONSOLE,
    RT_DISPLAY,
    RT_DISPLAY_END,
    RT_ACCEPT,
    RT_ACCEPT_FROM,
    RT_INSPECT_INIT,
    RT_INSPECT_BEFORE,
    RT_INSPECT_AFTER,
    RT_INSPECT_TALLY_TARGET,
    RT_INSPECT_TALLY,
    RT_INSPECT_REPLACE,
    RT_INSPECT_CONVERTING,
    RT_INSPECT_FINISH,
    RT_STRING_INIT,
    RT_STRING_DELIMITED,
    RT_STRING_APPEND,
    RT_STRING_FINISH,
    RT_UNSTRING_INIT,
    RT_UNSTRING_DELIMITER,
    RT_UNSTRING_INTO,
    RT_UNSTRING_FINISH,
    RT_LOOKUP_PROGRAM,
    RT_FUNCTION,
    RT_FUNCTION_RESERVE,
    RT_OPEN,
    RT_CLOSE,
    RT_FILE_OPEN_MODE,
    RT_SCREEN_DRIVER,
    RT_SCREEN_DISPLAY,
    RT_SCREEN_ACCEPT,
    RT_SCREEN_KEY,
    RT_SCREEN_STATUS,
    RT_SCREEN_LINES,
    RT_SCREEN_COLUMNS,
    RT_READ,
    RT_WRITE,
    RT_REWRITE,
    RT_DELETE,
    RT_START,
    RT_SORT_INIT,
    RT_SORT_USING,
    RT_SORT_RELEASE,
    RT_SORT_RETURN,
    RT_SORT_GIVING,
    RT_SORT_CLOSE,
    RT_COUNT
} runtime_function;

anvil_value_t *rt_call(runtime_function function, anvil_value_t **args, size_t count);
void runtime_reset(void);

/* A data operand: its attributes (static), its address and size (values),
 * and the cob_field describing it (built on demand). */
typedef struct operand {
    data_item *item;
    const literal *lit;
    const ref *source;
    cob_attr attr;
    anvil_value_t *attr_value;
    anvil_value_t *data;
    anvil_value_t *size;
    int static_size;
    anvil_value_t *field;
    bool numeric;
    bool is_float;
} operand;

typedef struct inline_loop {
    anvil_block_t *exit;
    anvil_block_t *cycle;
} inline_loop;

typedef struct codegen {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    bool big_endian;
    int pointer_size;
    anvil_type_t *i1;
    anvil_type_t *i8;
    anvil_type_t *i16;
    anvil_type_t *i32;
    anvil_type_t *i64;
    anvil_type_t *ptr;
    anvil_type_t *void_type;
    anvil_type_t *field_type;
    anvil_type_t *attr_type;
    anvil_type_t *decimal_type;
    /* The program and function being built. */
    program *prog;
    anvil_func_t *function;
    anvil_block_t *allocas;
    anvil_block_t *body;
    anvil_value_t *is_main;
    anvil_value_t *perform_depth;
    anvil_value_t *perform_end;
    anvil_value_t *perform_saved;
    anvil_value_t *perform_return_ids;
    anvil_block_t *perform_return;
    int next_return_id;
    vec field_slots;
    size_t field_slots_used;
    vec decimal_slots;
    size_t decimal_slots_used;
    /* Intrinsic function results: those of the current statement, the most one statement of the module holds, and
     * the module's global holding that count (each program reserves as many result slots when it starts). */
    int32_t function_results_used;
    int32_t function_results_max;
    anvil_value_t *function_results;
    anvil_block_t *sentence_end;
    paragraph *paragraph;
    section *section;
    vec inline_loops;
    anvil_value_t *main_flag;
    int unique;
    /* -g: the source file located last and its debug file number. */
    const char *debug_name;
    unsigned debug_file;
} codegen;

extern codegen cg;

/* cg.c */
/* With -g: the debug file of `loc` (0: none), and the location the
 * instructions built next take. */
unsigned cg_debug_file(location loc);
void cg_debug_loc(location loc);
anvil_block_t *cg_block(const char *name);
void cg_set_block(anvil_block_t *block);
/* An unconditional branch; code after it goes to a new unreachable block. */
void cg_branch(anvil_block_t *target);
void cg_cond_branch(anvil_value_t *condition, anvil_block_t *yes, anvil_block_t *no);
anvil_value_t *cg_alloca(anvil_type_t *type, const char *name);
anvil_value_t *cg_alloca_bytes(int size, const char *name);
anvil_value_t *cg_i32(int32_t value);
anvil_value_t *cg_i64(int64_t value);
anvil_value_t *cg_null(void);
/* A pointer to the bytes of a global, an alloca or a pointer value. */
anvil_value_t *cg_byte_pointer(anvil_value_t *pointer);
anvil_value_t *cg_offset(anvil_value_t *base, anvil_value_t *offset);
anvil_value_t *cg_offset_const(anvil_value_t *base, int64_t offset);
/* A NUL-terminated constant string. */
anvil_value_t *cg_cstring(const char *text);
/* Constant bytes (any value, NUL included). */
anvil_value_t *cg_bytes(const unsigned char *bytes, size_t length, bool writable);
anvil_value_t *cg_attr(const cob_attr *attr);
char *cg_symbol(const char *prefix);
anvil_value_t *cg_load(anvil_type_t *type, anvil_value_t *pointer, const char *name);
void cg_store(anvil_value_t *value, anvil_value_t *pointer);
anvil_value_t *cg_load_i32(anvil_value_t *pointer);
/* A fresh field or decimal temporary of the current statement. */
anvil_value_t *cg_field_slot(void);
anvil_value_t *cg_decimal_slot(void);
void cg_statement_start(void);

/* cg_data.c */
void data_program_storage(program *prog);
void data_function_storage(program *prog);
/* A record's storage back to its initial image (VALUE clauses). */
void cg_initial_image(data_item *record, anvil_value_t *storage);
/* The base address of an item's record. */
anvil_value_t *record_base(data_item *record);
operand cg_operand(const ref *r);
operand cg_item_operand(data_item *item);
/* A field (cob_field *) over a cob_decimal: an intermediate value as an operand of the run-time library. */
anvil_value_t *cg_decimal_field(anvil_value_t *decimal);
/* A MOVE receiver (cg_operand, the ODO rule of receiving groups applied). */
operand cg_receiving_operand(const ref *r);
/* The receiver of an implicit MOVE to an item (the FROM of WRITE, REWRITE and RELEASE): cg_item_operand, the same
 * rule applied. */
operand cg_receiving_item(data_item *item);
operand cg_literal_operand(const literal *lit);
operand cg_sub_operand(const operand *group, data_item *item);
/* The cob_field * of an operand. */
anvil_value_t *cg_field(operand *op);
anvil_value_t *cg_ref_field(const ref *r);
/* The most bytes an alphanumeric function's result (its reference modification taken) holds, known at compile time
 * from its arguments; -1 when it is not. */
int cg_function_result_bound(const ref *r);
/* An integer value (i64) of a numeric operand at scale 0 (subscripts,
 * counts). */
anvil_value_t *cg_integer(const expr *e);
anvil_value_t *cg_item_size(data_item *item);
/* The address of an item (subscripts given as i64 values). */
anvil_value_t *cg_index_value(data_item *index);
void cg_index_store(data_item *index, anvil_value_t *value);
/* The address of the n-th occurrence's storage of an item without
 * subscripts given (an index name's table). */
anvil_value_t *cg_item_address(data_item *item, anvil_value_t **subscripts, size_t count);
bool ref_is_numeric(const ref *r);
bool expr_is_numeric(const expr *e);

void cg_data_reset(void);

/* cg_arith.c */
/* A cob_decimal temporary holding the value of a numeric expression. */
anvil_value_t *cg_decimal_of(const expr *e);
void cg_arithmetic(stmt *s);
/* Stores the value of `e` into `target` (MOVE of an expression result,
 * SET); returns the size error flag (i1). */
anvil_value_t *cg_compute_into(const expr *e, operand *target, int options);
/* `relation` between two numeric expressions (i1). */
anvil_value_t *cg_numeric_compare(const expr *left, relation rel, const expr *right);
anvil_value_t *cg_relation_of(anvil_value_t *order, relation rel);
/* Adds `delta` (an expression) to a numeric item (PERFORM VARYING). */
void cg_add_to(operand *target, const expr *delta);
void cg_store_integer(operand *target, anvil_value_t *value);

/* cg_cond.c */
anvil_value_t *cg_compare(const expr *left, relation rel, const expr *right);
/* An operand compared as characters: a nonnumeric item, literal or function. */
bool cg_is_alphanumeric_operand(const expr *e);
/* Whether an operand of `type` is its bytes for MOVE and comparison (ISO 1989: group, alphanumeric and alphabetic
 * items compare and move character by character, no conversion). */
bool cg_byte_type(int type);
anvil_value_t *cg_order(const expr *left, const expr *right);
anvil_value_t *cg_condition(const cond *c);
void cg_set_condition(const ref *name, bool truth);

/* cg_stmt.c */
void cg_statements(vec *statements);
void cg_statement(stmt *s);
void cg_move(operand *source, operand *target);
void cg_phrase(stmt *s, anvil_value_t *taken, anvil_value_t *not_taken);

/* cg_proc.c */
bool cg_programs(vec *programs);
/* PERFORM of a range: pushes a return point and branches to `start`. */
void cg_perform_range(anvil_block_t *start, int end_id);
anvil_block_t *procedure_start(const procref *p);
int procedure_end_id(const procref *from, const procref *thru);
/* PERFORM from THRU (NULL: from alone), as an out-of-line PERFORM does. */
void cg_perform_procedures(const procref *from, const procref *thru);
void cg_perform_section(section *sec);
void cg_go_to(stmt *s);
void cg_alter(stmt *s);
void cg_exit(stmt *s);
void cg_stop(stmt *s);
void cg_perform(stmt *s);
void cg_call(stmt *s);
void cg_cancel(stmt *s);

/* cg_screen.c */
void screen_display_statement(stmt *s);
void screen_accept_statement(stmt *s);

/* cg_file.c */
void file_program_storage(program *prog);
void file_program_descriptions(program *prog);
void cg_open(stmt *s);
void cg_close(stmt *s);
void cg_read(stmt *s);
void cg_write(stmt *s);
void cg_delete(stmt *s);
void cg_start(stmt *s);
void cg_sort(stmt *s);
void cg_release(stmt *s);
void cg_return(stmt *s);
anvil_value_t *file_handle(file_def *file);
void open_special_files(program *prog);

#endif
