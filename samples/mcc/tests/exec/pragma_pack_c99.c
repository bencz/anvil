/* #pragma pack: pack(n), pack(), push and pop with and without a label and
 * a value; the layouts it makes (members below their alignment, nested
 * records, bit-fields), their bytes, accesses through pointers to such
 * members, copies, and records passed to and returned from functions by
 * value, which the target ABIs pass as the C compilers do. */
#include <stdio.h>
#include <string.h>

#pragma pack(1)
struct p1 { char c; int i; short s; double d; };
#pragma pack()
struct natural { char c; int i; short s; double d; };
#pragma pack(push, 2)
struct p2 { char c; int i; long long q; };
#pragma pack(push, outer_label_long_enough_to_need_more_than_the_hundred_and_sixty_characters_a_fixed_buffer_would_have_held_for_the_whole_directive_text_x, 4)
struct p4 { char c; double d; short s; };
#pragma pack(push, 1)
struct small { char c; short s; };
#pragma pack(pop, outer_label_long_enough_to_need_more_than_the_hundred_and_sixty_characters_a_fixed_buffer_would_have_held_for_the_whole_directive_text_x)
struct after_outer { char c; int i; long long q; };
#pragma pack(pop)
struct restored { char c; long long q; };

#pragma pack(push, 1)
struct holder { char c; struct natural n; struct p2 p; unsigned bits : 13; int tail : 19; };
struct floats { char c; float f; double d; };
union packed_union { char c; int i; double d; };
#pragma pack(pop)

struct contains { char c; struct p1 p; short s; };

static struct p1 g_p1 = { 1, 0x12345678, -2, 2.5 };
static struct p2 g_p2 = { 3, -4, 0x0102030405060708LL };
static struct p4 g_p4 = { 5, -1.25, 7 };
static struct holder g_holder = { 9, { 10, 11, 12, 13.5 }, { 14, 15, 16 }, 0x1abc, -1000 };
static struct contains g_contains = { 20, { 21, 22, 23, 24.0 }, 25 };
static struct small g_small_array[3] = { { 1, 2 }, { 3, 4 }, { 5, 6 } };
static int *const g_member_pointer = &g_p1.i;

static void dump(const char *name, const void *p, size_t n)
{
    const unsigned char *b = p;
    printf("%s:", name);
    for (size_t i = 0; i < n; i++)
        printf(" %02x", b[i]);
    printf("\n");
}

static struct p1 make_p1(int i)
{
    struct p1 r = { (char)i, i * 1000, (short)-i, i / 4.0 };
    return r;
}

static int sum_p1(struct p1 p) { return p.c + p.i + p.s + (int)p.d; }
static struct small make_small(short s) { struct small r = { 'x', s }; return r; }
static int sum_small(struct small a, struct small b) { return a.c + a.s + b.c + b.s; }
static double sum_floats(struct floats f) { return f.c + f.f + f.d; }
static struct floats make_floats(float f) { struct floats r = { 2, f, f * 2 }; return r; }
static long long sum_p2(struct p2 a, int k, struct p2 b) { return a.c + a.i + a.q + k + b.c + b.i + b.q; }
static int read_through(const int *p) { return *p; }

int main(void)
{
    printf("sizes %u %u %u %u %u %u %u %u %u %u %u\n", (unsigned)sizeof(struct p1), (unsigned)sizeof(struct natural), (unsigned)sizeof(struct p2),
           (unsigned)sizeof(struct p4), (unsigned)sizeof(struct small), (unsigned)sizeof(struct after_outer), (unsigned)sizeof(struct restored),
           (unsigned)sizeof(struct holder), (unsigned)sizeof(struct floats), (unsigned)sizeof(union packed_union), (unsigned)sizeof(struct contains));
    printf("aligns %u %u %u %u %u %u %u %u\n", (unsigned)_Alignof(struct p1), (unsigned)_Alignof(struct p2), (unsigned)_Alignof(struct p4),
           (unsigned)_Alignof(struct small), (unsigned)_Alignof(struct after_outer), (unsigned)_Alignof(struct restored),
           (unsigned)_Alignof(struct holder), (unsigned)_Alignof(struct contains));
    dump("p1", &g_p1, sizeof g_p1);
    dump("p2", &g_p2, sizeof g_p2);
    dump("p4", &g_p4, sizeof g_p4);
    dump("holder", &g_holder, sizeof g_holder);
    dump("contains", &g_contains, sizeof g_contains);
    dump("smalls", g_small_array, sizeof g_small_array);

    printf("reads %d %d %g %lld %g %d %g %u %d\n", g_p1.i, g_p1.s, g_p1.d, g_p2.q, g_p4.d, g_holder.n.i, g_holder.n.d, g_holder.bits, g_holder.tail);
    printf("pointer %d %d\n", *g_member_pointer, read_through(&g_p1.i));

    struct holder h = g_holder;
    h.n.i += 100;
    h.p.q -= 1;
    h.bits = 77;
    h.tail = 12345;
    dump("holder", &h, sizeof h);
    struct contains c;
    memset(&c, 0, sizeof c);
    c.p = make_p1(9);
    c.s = -9;
    dump("contains", &c, sizeof c);

    struct p1 a = make_p1(7);
    printf("p1 %d %d %d %g sum %d %d\n", a.c, a.i, a.s, a.d, sum_p1(a), sum_p1(g_p1));
    struct small s1 = make_small(300), s2 = g_small_array[2];
    printf("small %d %d sum %d\n", s1.c, s1.s, sum_small(s1, s2));
    struct floats f = make_floats(1.5f);
    printf("floats %d %g %g sum %g\n", f.c, f.f, f.d, sum_floats(f));
    printf("p2 sum %lld\n", sum_p2(g_p2, 5, g_p2));

    union packed_union u;
    u.d = 1.0;
    u.i = 0x41;
    printf("union %d\n", u.c);

    struct p1 arr[4];
    for (int i = 0; i < 4; i++)
        arr[i] = make_p1(i + 1);
    long long total = 0;
    for (int i = 0; i < 4; i++)
        total += arr[i].i + arr[i].s + (long long)arr[i].d;
    printf("array %lld\n", total);
    dump("array", arr, sizeof arr);
    return 0;
}
