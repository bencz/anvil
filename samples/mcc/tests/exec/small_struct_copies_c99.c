/* Copies and zeroing of small structs and unions, which MCC sends through
 * ANVIL's block copies and fills and SROA splits into their fields: through
 * locals, from and to globals and pointers, with padding, floating and
 * pointer fields, booleans, partial initializers, a struct
 * assigned to itself, memcpy into a scalar, unions read as another member,
 * and a volatile struct. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

struct mixed {
    char tag;
    int count;
    double weight;
    short small;
    const char *name;
};

struct flags {
    bool on;
    unsigned char level;
    bool off;
    unsigned char bits;
    unsigned short more;
};

union view {
    double real;
    unsigned long long bits;
    unsigned char bytes[8];
};

struct words {
    int values[12];
};

static struct mixed global_mixed = {'g', 7, 2.5, -3, "global"};
static struct words global_words;

static struct mixed bump(struct mixed value)
{
    struct mixed copy = value;
    copy.count += 1;
    copy.weight *= 2.0;
    copy.small = (short)(copy.small - 1);
    return copy;
}

static int through_pointer(struct mixed *to, const struct mixed *from)
{
    struct mixed local = *from;
    local.tag = (char)(local.tag + 1);
    *to = local;
    return local.count + to->count;
}

static int swap_words(struct words *a, struct words *b)
{
    struct words t = *a;
    *a = *b;
    *b = t;
    return a->values[0] - b->values[11];
}

static unsigned flags_value(struct flags f)
{
    struct flags g = f;
    g.bits = (unsigned char)((g.bits + 1) & 31u);
    return (unsigned)g.on + 2u * g.level + 512u * g.off + 1024u * g.bits + 65536u * g.more;
}

static int partial(int seed)
{
    struct mixed m = {.count = seed};
    struct words w = {{seed, seed + 1}};
    return m.tag + m.count + (int)m.weight + m.small + (m.name == NULL) + w.values[0] + w.values[1] + w.values[11];
}

static int self_assign(int seed)
{
    struct mixed m = {'s', seed, 1.5, 4, "self"};
    struct mixed *alias = &m;
    m = *alias;
    return m.count + m.small + m.tag;
}

static unsigned long long scalar_copy(const unsigned char *bytes)
{
    unsigned long long value;
    unsigned short half;
    memcpy(&value, bytes, sizeof value);
    memcpy(&half, bytes + 3, sizeof half);
    return value ^ half;
}

static unsigned long long union_bits(double real)
{
    union view v;
    v.real = real;
    union view w = v;
    return w.bits ^ w.bytes[1];
}

static int zeroed(int seed)
{
    struct mixed m;
    memset(&m, 0, sizeof m);
    m.count = seed;
    struct mixed n = m;
    unsigned char pattern[sizeof(struct words)];
    memset(pattern, 0x11, sizeof pattern);
    struct words w;
    memcpy(&w, pattern, sizeof w);
    return n.count + n.tag + (n.name == NULL) + (int)n.weight + w.values[3] - 0x11111111;
}

static int volatile_copy(int seed)
{
    volatile struct mixed v = {'v', seed, 0.5, 9, "volatile"};
    struct mixed copy = v;
    return copy.count + copy.small + copy.tag;
}

int main(void)
{
    struct mixed a = {'a', 1, 0.25, 10, "first"};
    struct mixed b = bump(a);
    printf("bump %c %d %.3f %d %s\n", b.tag, b.count, b.weight, b.small, b.name);
    struct mixed c;
    int sum = through_pointer(&c, &b);
    printf("pointer %c %d %.3f %d %s %d\n", c.tag, c.count, c.weight, c.small, c.name, sum);
    sum = through_pointer(&global_mixed, &global_mixed);
    printf("global %c %d %.3f %d %s %d\n", global_mixed.tag, global_mixed.count, global_mixed.weight, global_mixed.small, global_mixed.name, sum);

    struct words w;
    for (int i = 0; i < 12; i++) {
        w.values[i] = i * 3 + 1;
        global_words.values[i] = 100 - i;
    }
    int swapped = swap_words(&w, &global_words);
    printf("swap %d %d %d\n", swapped, w.values[5], global_words.values[5]);

    struct flags f = {true, 200, false, 30, 1234};
    printf("flags %u %u\n", flags_value(f), flags_value((struct flags){false, 3, true, 31, 2047}));
    printf("partial %d %d\n", partial(5), partial(-40));
    printf("self %d\n", self_assign(12));
    unsigned char bytes[16];
    for (int i = 0; i < 16; i++)
        bytes[i] = (unsigned char)(i * 37 + 5);
    printf("scalar %llx\n", scalar_copy(bytes));
    printf("union %llx %llx\n", union_bits(1.0), union_bits(-3.75));
    printf("zeroed %d\n", zeroed(77));
    printf("volatile %d\n", volatile_copy(3));
    return 0;
}
