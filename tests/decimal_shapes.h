/* Decimal operations on packed operands that tests/decimal_runtime_codegen.c
 * generates as dec_shape(index, d, a, b) and tests/decimal_runtime_shim.c
 * checks against the run-time routines on random operands: shapes the
 * integer expansion (src/opt/decimal_lower.c) takes at its bounds (15
 * digits, a carry into the 16th, scales above and below the operands', even
 * precisions, unsigned operands and receivers) and some past them (left
 * calls).  A comparison reads a and b, a move a into d. */
#ifndef DECIMAL_SHAPES_H
#define DECIMAL_SHAPES_H

enum { SHAPE_ADD, SHAPE_SUB, SHAPE_COMPARE, SHAPE_MOVE };

typedef struct {
    unsigned precision;
    unsigned scale;
    int is_signed;
} shape_operand_t;

typedef struct {
    int operation;
    shape_operand_t d, a, b;
} decimal_shape_t;

#define S(p, s) { p, s, 1 }
#define U(p, s) { p, s, 0 }
#define NONE { 0, 0, 0 }

static const decimal_shape_t decimal_shapes[] = {
    { SHAPE_ADD, S(15, 2), S(15, 2), S(9, 2) },
    { SHAPE_SUB, S(15, 2), S(15, 2), S(9, 2) },
    { SHAPE_ADD, S(9, 4), S(7, 2), S(5, 3) },
    { SHAPE_SUB, U(3, 0), S(7, 2), S(5, 3) },
    { SHAPE_ADD, S(5, 0), S(7, 2), S(6, 3) },
    { SHAPE_ADD, S(8, 1), U(6, 0), S(4, 2) },
    { SHAPE_SUB, S(12, 6), S(4, 0), S(6, 5) },
    { SHAPE_ADD, U(14, 0), U(14, 0), U(14, 0) },
    { SHAPE_SUB, S(1, 0), S(1, 0), S(1, 0) },
    { SHAPE_ADD, S(15, 0), S(15, 0), S(15, 0) },
    { SHAPE_SUB, S(15, 0), S(15, 0), S(15, 0) },
    { SHAPE_SUB, S(15, 15), S(15, 15), S(1, 1) },
    { SHAPE_ADD, S(2, 0), S(15, 0), S(14, 13) },
    { SHAPE_ADD, S(16, 2), S(15, 2), S(9, 2) },
    { SHAPE_SUB, S(10, 1), S(16, 0), S(3, 1) },
    { SHAPE_COMPARE, NONE, S(9, 2), S(9, 2) },
    { SHAPE_COMPARE, NONE, S(7, 2), S(5, 3) },
    { SHAPE_COMPARE, NONE, U(4, 0), S(15, 0) },
    { SHAPE_COMPARE, NONE, S(15, 15), S(14, 14) },
    { SHAPE_COMPARE, NONE, U(8, 0), U(6, 0) },
    { SHAPE_COMPARE, NONE, S(15, 15), S(1, 0) },
    { SHAPE_MOVE, S(9, 4), S(7, 2), NONE },
    { SHAPE_MOVE, S(4, 1), S(7, 2), NONE },
    { SHAPE_MOVE, U(5, 2), S(7, 2), NONE },
    { SHAPE_MOVE, S(15, 1), S(15, 0), NONE },
    { SHAPE_MOVE, S(8, 0), S(8, 8), NONE },
    { SHAPE_MOVE, S(2, 0), U(15, 0), NONE },
    { SHAPE_MOVE, S(15, 15), S(15, 0), NONE },
    { SHAPE_MOVE, S(6, 0), S(14, 0), NONE },
};

#undef S
#undef U
#undef NONE

#define DECIMAL_SHAPES (sizeof decimal_shapes / sizeof decimal_shapes[0])

#endif
