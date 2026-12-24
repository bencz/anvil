/* Linkage across the units of one compilation (tests/run_multi_file_linkage.sh,
 * run by test-codegen-multifile): static functions and objects share names
 * with external ones, before and after them (the static one hides the
 * external one only in its unit), a block-scope declaration names its unit's
 * static function, functions without a prototype are called across the
 * units, a function pointer declared here without a prototype is defined
 * with one in second.c, and the record types of records.h, declared in
 * first.c and second.c, name objects and functions of the other unit, as
 * does a record known here only by its tag (struct opaque). */
#include <stdio.h>
#include "records.h"

extern struct record shared;
struct opaque *opaque_value(void);
int opaque_read(struct opaque *o);
struct record *address_of_shared(void);

static int helper(int x)
{
    return x + 1;
}

int from_second(void);
int from_third(void);

static int count_of_second(void)
{
    extern int count;
    return count;
}
double blend();
extern int (*hook)();

int main(void)
{
    float weight = 0.25f;
    char step = 3;
    printf("helper %d\n", helper(10));
    printf("second %d\n", from_second());
    printf("third %d\n", from_third());
    printf("count %d\n", count_of_second());
    printf("blend %.4f\n", blend(weight, step));
    printf("hook %d\n", hook(4));
    int links = 0;
    for (struct chain *c = chain_head(); c; c = c->next)
        links += c->value;
    printf("records %d %d %d %d %d\n", record_sum(&shared), shared.b, links, opaque_read(opaque_value()), address_of_shared() == &shared);
    return 0;
}
