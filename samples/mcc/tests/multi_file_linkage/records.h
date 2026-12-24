/* Record types first.c and second.c both declare (C11 6.2.7p1: one tag and
 * the same members make them compatible across the units). */
struct record {
    int a;
    int b;
};

struct chain {
    int value;
    struct chain *next;
};

int record_sum(struct record *r);
struct chain *chain_head(void);
