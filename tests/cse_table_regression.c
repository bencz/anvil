/* CSE's expression table: removing an entry keeps every other entry
 * reachable when the probe run crosses the end of the table.  Keys of
 * constants hash by value, so their slots are the same on every run. */
#include <anvil/anvil_internal.h>
#include "../src/opt/cse_table.h"

#include <stdio.h>

static int failures;

static void check(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        failures++;
    }
}

/* k - 0 at i32: SUB does not commute, so the key keeps its operand order. */
static anvil_cse_key_t key_of(anvil_ctx_t *ctx, int32_t k)
{
    anvil_cse_key_t key = {.op = ANVIL_OP_SUB, .count = 2, .type = anvil_type_i32(ctx)};
    key.operands[0] = anvil_const_i32(ctx, k);
    key.operands[1] = anvil_const_i32(ctx, 0);
    return key;
}

static size_t home_of(const anvil_cse_table_t *table, const anvil_cse_key_t *key)
{
    return (size_t)anvil_cse_key_hash(key) & (table->cap - 1);
}

/* The first constant from `*next` on whose key's home slot is `home`. */
static anvil_cse_key_t key_at_home(anvil_ctx_t *ctx, const anvil_cse_table_t *table, int32_t *next, size_t home)
{
    for (;; (*next)++) {
        anvil_cse_key_t key = key_of(ctx, *next);
        if (home_of(table, &key) == home) {
            (*next)++;
            return key;
        }
    }
}

static bool holds(const anvil_cse_table_t *table, size_t slot, const anvil_value_t *result)
{
    return table->entries[slot].result == result;
}

int main(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    if (!ctx) {
        fprintf(stderr, "FAIL: context\n");
        return 1;
    }
    anvil_cse_table_t table;
    anvil_cse_table_init(&table, ctx);
    if (table.cap != ANVIL_CSE_INITIAL_CAP) {
        fprintf(stderr, "FAIL: the table starts with %zu slots, not %d\n", table.cap, ANVIL_CSE_INITIAL_CAP);
        anvil_cse_table_free(&table);
        anvil_ctx_destroy(ctx);
        return 1;
    }
    size_t last = table.cap - 1;
    int32_t next = 1;
    /* A, B and C start at the last slot and wrap; X starts at slot 1. */
    anvil_cse_key_t a = key_at_home(ctx, &table, &next, last);
    anvil_cse_key_t b = key_at_home(ctx, &table, &next, last);
    anvil_cse_key_t x = key_at_home(ctx, &table, &next, 1);
    anvil_cse_key_t c = key_at_home(ctx, &table, &next, last);
    anvil_value_t *ra = anvil_const_i32(ctx, -1), *rb = anvil_const_i32(ctx, -2), *rx = anvil_const_i32(ctx, -3), *rc = anvil_const_i32(ctx, -4);
    anvil_cse_table_add(&table, a, ra);
    anvil_cse_table_add(&table, b, rb);
    anvil_cse_table_add(&table, x, rx);
    anvil_cse_table_add(&table, c, rc);
    check(holds(&table, last, ra) && holds(&table, 0, rb) && holds(&table, 1, rx) && holds(&table, 2, rc), "the run crosses the end of the table");

    /* Removing A moves B back over the end and C into B's slot; X stays at
     * its home slot. */
    anvil_cse_table_remove(&table, last);
    check(table.size == 3, "one entry removed");
    check(holds(&table, last, rb) && holds(&table, 0, rc) && holds(&table, 1, rx) && !table.entries[2].result, "the entries after it shift back");
    check(!anvil_cse_table_lookup(&table, a), "the removed key is gone");
    check(anvil_cse_table_lookup(&table, b) == rb, "B found after the removal");
    check(anvil_cse_table_lookup(&table, x) == rx, "X found after the removal");
    check(anvil_cse_table_lookup(&table, c) == rc, "C found after the removal");

    /* Removing B, now in the last slot, moves C back over the end again. */
    anvil_cse_table_remove(&table, last);
    check(table.size == 2 && holds(&table, last, rc) && !table.entries[0].result && holds(&table, 1, rx), "the run wraps again");
    check(anvil_cse_table_lookup(&table, c) == rc && anvil_cse_table_lookup(&table, x) == rx, "C and X found");

    anvil_cse_table_free(&table);
    anvil_ctx_destroy(ctx);
    if (failures) {
        fprintf(stderr, "cse table regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("cse table regression tests passed\n");
    return 0;
}
