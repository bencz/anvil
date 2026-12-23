/* Branches whose PC-relative displacement reaches less than a function can
 * span.  A printer records where it prints each block label and each such
 * branch; once the function is printed, anvil_branch_reach_apply measures
 * every recorded distance and prints each branch that may miss its target
 * in its far form, until every recorded branch reaches.  On targets with
 * fixed-width instructions the distances are measured over the text (an
 * instruction line is `width` bytes, or what the printer's
 * `instruction_bytes` says, an alignment directive its largest padding, any
 * other line nothing) and the far form is the opposite test over an
 * unconditional branch; a printer of instructions of several lengths counts
 * the bytes itself and supplies each far form (the _counted calls, all of a
 * function's records alike). */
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
    bool counted, measured;  /* records of each kind seen */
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

/* The label of `block` starts at offset `at` of the text, `bytes` bytes
 * into the function. */
void anvil_branch_reach_add_counted_label(anvil_branch_reach_t *reach, anvil_mir_block_t block, size_t at, size_t bytes);

/* The lines from `at` to the end of `code`, `bytes` bytes into the
 * function, branch to `target`'s label, which they reach `range` bytes
 * either way from `bytes`.  `far` (whole lines) replaces them where the
 * label may lie farther, `growth` bytes longer. */
void anvil_branch_reach_add_counted_site(anvil_branch_reach_t *reach, const anvil_strbuf_t *code, size_t at, size_t bytes, anvil_mir_block_t target,
                                         size_t range, const char *far, size_t growth);

/* Rewrites `code` so that every recorded branch reaches its target (every
 * recorded offset is in `code`): `width` is the instruction width, 0 when
 * the records are counted.  Fails on an allocation failure, when a branch
 * to an unrecorded label is recorded or when the records mix both kinds.
 * A measured site is replaced when its distance comes within one
 * instruction of its reach, a counted one when it passes it. */
bool anvil_branch_reach_apply(anvil_branch_reach_t *reach, anvil_strbuf_t *code, unsigned width);

/* After anvil_branch_reach_apply: whether the site recorded `index`-th was
 * replaced by its far form, and its target. */
bool anvil_branch_reach_replaced(const anvil_branch_reach_t *reach, size_t index, anvil_mir_block_t *target);

#endif
