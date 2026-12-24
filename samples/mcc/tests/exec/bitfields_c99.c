/* Bit-fields: the target's layout (sizes, alignments and the bytes of
 * static and automatic objects), reads with the field's signedness, writes
 * that keep the neighbouring bits, the value of an assignment, compound
 * assignments, increments, the promotions by width, _Bool and enum fields,
 * fields wider than int, unions, anonymous members, volatile records and
 * arrays of records. */
#include <stdio.h>
#include <string.h>

struct basic {
    char c;
    int x : 3;
    unsigned y : 5;
    int z : 24;
    long long w : 40;
    unsigned char last;
};

struct runs {
    unsigned a : 1, b : 2, : 0, c : 7;
    _Bool t : 1;
    unsigned : 5;
    short s : 9;
};

struct straddle {
    unsigned char a : 7;
    unsigned char b : 3;
    unsigned short c : 12;
    unsigned long long d : 60;
    signed char e : 1;
};

enum color { RED, GREEN, BLUE, WHITE };
enum level { LOW = -2, MID, HIGH };

struct enums {
    enum color c : 2;
    enum level l : 2;
    unsigned long long big : 64;
    long long neg : 64;
};

union mixed {
    unsigned u : 12;
    int i;
    unsigned char bytes[4];
};

struct outer {
    int tag : 4;
    struct {
        unsigned in1 : 6;
        unsigned in2 : 6;
    };
    union {
        int whole;
        unsigned part : 3;
    };
};

struct wide { char c; unsigned u : 32; int i : 32; long long l : 32; };

/* Unnamed bit-fields: padding, which in Microsoft's rules sizes a union and
 * aligns a structure. */
union padded { float f; int i; unsigned long long : 20; };
struct unnamed { char a; long long : 3; char b; };

static struct basic g_basic = { 'q', -3, 17, -100000, -5000000000LL, 200 };
static struct runs g_runs = { 1, 3, 100, 1, -200 };
static struct straddle g_straddle = { 100, 5, 4000, 0x0123456789abcdefULL, -1 };
static struct enums g_enums = { WHITE, LOW, ~0ULL, -2 };
static union mixed g_mixed = { 0xabc };
static struct outer g_outer = { -5, { 33, 44 }, { .part = 6 } };
static struct runs g_runs_array[2][3] = { { { 1 }, { .c = 5 } }, { [2] = { .s = -1, .t = 1 } } };
static struct wide g_wide = { 1, 0xfffffffeu, -7, -9 };

static void dump(const char *name, const void *p, size_t n)
{
    const unsigned char *b = p;
    printf("%s:", name);
    for (size_t i = 0; i < n; i++)
        printf(" %02x", b[i]);
    printf("\n");
}

static int read_x(const struct basic *b) { return b->x; }
static unsigned read_y(struct basic b) { return b.y; }

static void layouts(void)
{
    printf("sizes %u %u %u %u %u %u %u\n", (unsigned)sizeof(struct basic), (unsigned)sizeof(struct runs), (unsigned)sizeof(struct straddle),
           (unsigned)sizeof(struct enums), (unsigned)sizeof(union mixed), (unsigned)sizeof(struct outer), (unsigned)sizeof(struct wide));
    printf("aligns %u %u %u %u %u\n", (unsigned)_Alignof(struct basic), (unsigned)_Alignof(struct runs), (unsigned)_Alignof(struct straddle),
           (unsigned)_Alignof(union mixed), (unsigned)_Alignof(struct outer));
    dump("basic", &g_basic, sizeof g_basic);
    dump("runs", &g_runs, sizeof g_runs);
    dump("straddle", &g_straddle, sizeof g_straddle);
    dump("enums", &g_enums, sizeof g_enums);
    dump("mixed", &g_mixed, sizeof g_mixed);
    dump("outer", &g_outer, sizeof g_outer);
    dump("array", g_runs_array, sizeof g_runs_array);
    dump("wide", &g_wide, sizeof g_wide);
    union padded p = { .i = 3 };
    struct unnamed n = { 1, 2 };
    printf("unnamed %u %u %u %u %d %d %d\n", (unsigned)sizeof p, (unsigned)_Alignof(union padded), (unsigned)sizeof n,
           (unsigned)_Alignof(struct unnamed), p.i, n.a, n.b);
}

static void reads(void)
{
    printf("basic %d %d %u %d %lld %d\n", g_basic.c, g_basic.x, g_basic.y, g_basic.z, g_basic.w, g_basic.last);
    printf("runs %u %u %u %d %d\n", g_runs.a, g_runs.b, g_runs.c, g_runs.t, g_runs.s);
    printf("straddle %u %u %u %llx %d\n", g_straddle.a, g_straddle.b, g_straddle.c, g_straddle.d, g_straddle.e);
    printf("enums %d %d %d %d %llu %lld\n", g_enums.c == WHITE, g_enums.l == LOW, (int)g_enums.c, (int)g_enums.l, g_enums.big, g_enums.neg);
    printf("outer %d %u %u %u\n", g_outer.tag, g_outer.in1, g_outer.in2, g_outer.part);
    printf("array %u %u %d %d\n", g_runs_array[0][0].a, g_runs_array[0][1].c, g_runs_array[1][2].s, g_runs_array[1][2].t);
    printf("wide %u %d %lld\n", g_wide.u, g_wide.i, (long long)g_wide.l);
    printf("calls %d %u\n", read_x(&g_basic), read_y(g_basic));
}

static void writes(void)
{
    struct basic b;
    memset(&b, 0xff, sizeof b);
    b.x = 5;
    b.y = 40;
    b.z = 0x7fffff + 3;
    b.w = 1LL << 39;
    dump("written", &b, sizeof b);
    printf("written %d %u %d %lld %d\n", b.x, b.y, b.z, b.w, b.last);
    int assigned = (b.x = 7) - 8;
    unsigned uassigned = (b.y = 33) + 0u;
    printf("assign %d %u\n", assigned, uassigned);
    b.y += 30;
    b.x++;
    ++b.x;
    printf("compound %u %d\n", b.y, b.x);
    printf("post %d\n", b.x++);
    printf("pre %d\n", ++b.x);
    printf("postdec %d\n", b.x--);
    printf("predec %d\n", --b.x);
    b.z <<= 4;
    b.z ^= 0x5555;
    b.z *= 3;
    b.w -= 7;
    b.w /= 2;
    printf("ops %d %lld\n", b.z, b.w);
    dump("ops", &b, sizeof b);

    struct straddle s = g_straddle;
    s.d += 0x1000;
    s.c = s.d;
    s.a = s.b + 120;
    s.e = 1;
    dump("straddle", &s, sizeof s);
    printf("straddle %u %u %u %llx %d\n", s.a, s.b, s.c, s.d, s.e);

    struct wide w = g_wide;
    w.l -= 0x7ffffff0;
    w.i = w.l;
    printf("wide %u %d %lld\n", w.u, w.i, (long long)w.l);
    dump("wide", &w, sizeof w);

    struct runs r = { 0 };
    r.t = 7;
    r.s = -256;
    r.t++;
    printf("bool %d %d\n", r.t, r.s);
    r.t--;
    printf("bool %d\n", r.t);
    r.t = 0;
    r.t--;
    printf("bool %d\n", r.t);

    struct enums e = { RED, HIGH, 0, 0 };
    e.c = BLUE;
    e.l = MID;
    e.big = ~0ULL;
    e.big >>= 3;
    e.neg = -1;
    e.neg >>= 1;
    printf("enums %d %d %llu %lld\n", (int)e.c, (int)e.l, e.big, e.neg);

    union mixed m = { 0xfff };
    m.u = 5;
    dump("union", &m, sizeof m);
    m.i = -1;
    m.u = 0;
    dump("union", &m, sizeof m);

    struct outer o = g_outer;
    o.in2 = 63;
    o.in1 += 40;
    o.part = 1;
    o.tag = 7;
    dump("outer", &o, sizeof o);

    volatile struct basic v = { 0 };
    v.y = 31;
    v.x = -1;
    printf("volatile %u %d\n", v.y, v.x);

    struct runs a[4];
    memset(a, 0, sizeof a);
    for (int i = 0; i < 4; i++) {
        a[i].c = (unsigned)(i * 40);
        a[i].b = (unsigned)i;
        a[i].s = -i * 100;
    }
    int sum = 0;
    for (int i = 0; i < 4; i++)
        sum += a[i].c + a[i].b + a[i].s;
    printf("loop %d\n", sum);
    dump("loop", a, sizeof a);
}

static void promotions(void)
{
    struct basic b = { 0, 1, 1, 1, 1, 0 };
    struct wide w = { 0, 1, 1, 1 };
    struct straddle s = { 0, 0, 1, 1, 0 };
    /* Below int's width a bit-field promotes to int, at it to its own
     * signedness, wider it keeps its type. */
    printf("promote %d %d %d %d %d\n", b.y - 2 < 0, w.u - 2 < 0, w.l - 2 < 0, s.c - 2 < 0, s.d - 2 < 0);
    printf("sizes %u %u\n", (unsigned)sizeof(b.y + 0), (unsigned)sizeof(s.d + 0));
    printf("assign %d\n", (b.y = 2) - 3 < 0);
    printf("post %d\n", b.y++ - 5 < 0);
    printf("cond %d\n", (b.x ? b.y : b.y) - 9 < 0);
}

enum shade { S0, S1, S2, S3 };

/* An enumeration tag defined in a block names its own type there only:
 * after it, enum shade is the file's again, with no negative enumerator. */
static void scopes(void)
{
    {
        enum shade { DARK = -1, LIGHT = 1 } inner = LIGHT;
        printf("inner %d\n", (int)inner);
    }
    struct shaded { enum shade e : 2; } s = { S3 };
    printf("shade %d %d\n", (int)s.e, s.e + 0 > 2);
}

/* _Bool increments to true and decrements by toggling (C11 6.5.2.4). */
static void booleans(void)
{
    _Bool t = 1, f = 0;
    t++;
    f--;
    printf("bool %d %d", t, f);
    t--;
    ++f;
    printf(" %d %d\n", t, f);
}

int main(void)
{
    scopes();
    booleans();
    layouts();
    reads();
    writes();
    promotions();
    return 0;
}
