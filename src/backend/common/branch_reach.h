/* Conditional branches whose PC-relative displacement reaches less than a
 * function can span, on targets with fixed-width instructions.  A printer
 * records where it prints each block label and each such branch; once the
 * function is printed, anvil_branch_reach_apply measures every recorded
 * distance over the text (an instruction line is `width` bytes, or what
 * the printer's `instruction_bytes` says, an alignment directive its
 * largest padding, any other line nothing) and
 * prints each branch that may miss its target as the opposite test over an
 * unconditional branch to it, until every recorded branch reaches. */
#ifndef ANVIL_BACKEND_BRANCH_REACH_H
#define ANVIL_BACKEND_BRANCH_REACH_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"

typedef struct anvil_branch_reach_site anvil_branch_reach_site_t;
typedef struct anvil_branch_reach_label anvil_branch_reach_label_t;

typedef struct {
    anvil_branch_reach_site_t *sites;
    size_t num_sites, sites_cap;
    anvil_branch_reach_label_t *labels;
    size_t num_labels, labels_cap;
    anvil_strbuf_t far;  /* the replacement text of every site */
    size_t *label_shift;  /* per label: the bytes replaced sites before it add */
    /* The most bytes the instruction line `line` (`length` characters,
     * from its tab) assembles to, padding the assembler may insert before
     * it included, for a target whose instructions are not all `width`
     * bytes; NULL: every one is. */
    size_t (*instruction_bytes)(const char *line, size_t length, unsigned width);
    bool failed;
} anvil_branch_reach_t;

void anvil_branch_reach_init(anvil_branch_reach_t *reach);
void anvil_branch_reach_destroy(anvil_branch_reach_t *reach);

/* The label of `block` starts at offset `at` of the printed text. */
void anvil_branch_reach_add_label(anvil_branch_reach_t *reach, anvil_mir_block_t block, size_t at);

/* The line from `at` to the end of `code` is a conditional branch to
 * `target`'s label: a tab, the test (`test_length` characters, operands
 * included), the label, a newline.  It reaches `range` bytes either way.
 * `opposite` is the opposite test, written like the printed one, and
 * `jump` the unconditional branch (with its separator); the replacement
 * places its own label after that branch: `label_prefix`, the function's
 * name, "_reach_" and `index`, unique for each index in the function. */
void anvil_branch_reach_add_site(anvil_branch_reach_t *reach, const anvil_strbuf_t *code, size_t at, size_t test_length, anvil_mir_block_t target,
                                 size_t range, const char *opposite, const char *jump, const char *label_prefix, const char *function, size_t index);

/* Rewrites `code` so that every recorded branch reaches its target (every
 * recorded offset is in `code`).  Fails on an allocation failure or when a
 * branch to an unrecorded label is recorded. */
bool anvil_branch_reach_apply(anvil_branch_reach_t *reach, anvil_strbuf_t *code, unsigned width);

#endif
