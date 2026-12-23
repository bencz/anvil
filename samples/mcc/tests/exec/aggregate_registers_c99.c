/* Small aggregates by value and objects read with another type than the
 * one written: unions and copies reinterpreting a double, a float and a
 * pointer as integers of their size (and back), signalling NaN patterns
 * written as integers on one path, pairs, complex numbers and
 * homogeneous floating aggregates of one to four members passed and
 * returned by value through direct calls and calls through pointers, mixed
 * integer and floating records, records with padding and of sizes that no
 * register holds whole, results assigned on different paths, accumulated
 * in loops and passed on unchanged, records of more parts than any
 * register-returning ABI takes, parameters whose address escapes, and more
 * records than the argument registers hold (the last ones in memory). */
#include <stdio.h>
#include <string.h>

typedef struct { int a, b; } pair_t;
typedef struct { double re, im; } complex_t;
typedef struct { float x, y; } vec2_t;
typedef struct { float x, y, z; } vec3_t;
typedef struct { float x, y, z, w; } vec4_t;
typedef struct { double x, y, z; } dvec3_t;
typedef struct { double v[4]; } dvec4_t;
typedef struct { double d; } one_t;
typedef struct { char c; short s; } small_t;
typedef struct { int i; float f; } mixed_t;
typedef struct { long long l; double d; } wide_t;
typedef struct { int a, b, c; } triple_t;
typedef struct { char c; double d; } padded_t;
typedef struct { char b[3]; } bytes3_t;
typedef struct { char b[7]; } bytes7_t;
typedef struct { short s[5]; } shorts5_t;
typedef struct { void *p; long n; } span_t;
typedef struct { long long v[5]; } big_t;

static volatile int sink;

pair_t make_pair(int a, int b)
{
    pair_t p = {a, b};
    return p;
}

pair_t swap_pair(pair_t p)
{
    pair_t q = {p.b, p.a};
    return q;
}

complex_t cadd(complex_t x, complex_t y)
{
    complex_t r;
    r.re = x.re + y.re;
    r.im = x.im + y.im;
    return r;
}

complex_t cmul(complex_t x, complex_t y)
{
    complex_t r = {x.re * y.re - x.im * y.im, x.re * y.im + x.im * y.re};
    return r;
}

vec2_t vec2_scale(vec2_t v, float k)
{
    vec2_t r = {v.x * k, v.y * k};
    return r;
}

vec3_t vec3_add(vec3_t a, vec3_t b)
{
    vec3_t r = {a.x + b.x, a.y + b.y, a.z + b.z};
    return r;
}

vec4_t vec4_mix(vec4_t a, vec4_t b, float t)
{
    vec4_t r = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
    return r;
}

dvec3_t dvec3_cross(dvec3_t a, dvec3_t b)
{
    dvec3_t r = {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    return r;
}

dvec4_t dvec4_neg(dvec4_t a)
{
    dvec4_t r;
    for (int i = 0; i < 4; i++)
        r.v[i] = -a.v[i];
    return r;
}

one_t one_half(one_t a)
{
    one_t r = {a.d / 2};
    return r;
}

small_t small_next(small_t s)
{
    small_t r = {(char)(s.c + 1), (short)(s.s * 2)};
    return r;
}

mixed_t mixed_make(int i, float f)
{
    mixed_t m = {i * 3, f + 0.5f};
    return m;
}

wide_t wide_make(long long l, double d)
{
    wide_t w = {l << 3, d * 1.5};
    return w;
}

triple_t triple_rotate(triple_t t)
{
    triple_t r = {t.b, t.c, t.a};
    return r;
}

padded_t padded_make(char c, double d)
{
    padded_t p;
    memset(&p, 0, sizeof p);
    p.c = c;
    p.d = d;
    return p;
}

bytes3_t bytes3_inc(bytes3_t b)
{
    for (int i = 0; i < 3; i++)
        b.b[i]++;
    return b;
}

bytes7_t bytes7_rev(bytes7_t b)
{
    bytes7_t r;
    for (int i = 0; i < 7; i++)
        r.b[i] = b.b[6 - i];
    return r;
}

shorts5_t shorts5_sum(shorts5_t a, shorts5_t b)
{
    shorts5_t r;
    for (int i = 0; i < 5; i++)
        r.s[i] = (short)(a.s[i] + b.s[i]);
    return r;
}

span_t span_skip(span_t s, long k)
{
    span_t r = {(char *)s.p + k, s.n - k};
    return r;
}

big_t big_twice(big_t b)
{
    big_t r;
    for (int i = 0; i < 5; i++)
        r.v[i] = b.v[i] * 2;
    return r;
}

/* Results on different paths and passed on unchanged. */
pair_t pick_pair(int c, int a, int b)
{
    pair_t p;
    if (c) {
        p.a = a;
        p.b = b;
    } else {
        p.a = b;
        p.b = -a;
    }
    return p;
}

complex_t pass_on(complex_t x)
{
    return cadd(x, x);
}

complex_t power(complex_t x, int n)
{
    complex_t acc = {1, 0};
    for (int i = 0; i < n; i++)
        acc = cmul(acc, x);
    return acc;
}

static complex_t (*volatile cadd_ptr)(complex_t, complex_t) = cadd;
static pair_t (*volatile swap_ptr)(pair_t) = swap_pair;
static vec3_t (*volatile vec3_ptr)(vec3_t, vec3_t) = vec3_add;

/* Reinterpretation through unions and copies of another type. */
static unsigned long long double_bits(double d)
{
    union { double d; unsigned long long u; } v;
    v.d = d;
    return v.u;
}

static double bits_double(unsigned long long u)
{
    union { double d; unsigned long long u; } v;
    v.u = u;
    return v.d;
}

static unsigned float_bits(float f)
{
    union { float f; unsigned u; } v;
    v.f = f;
    return v.u;
}

static float bits_float(unsigned u)
{
    union { float f; unsigned u; } v;
    v.u = u;
    return v.f;
}

/* Bits written as an integer on one path and as a floating value on the
 * other, read back as an integer: a signalling NaN pattern stays exact. */
static unsigned long long merged_bits(int which, unsigned long long u, double d)
{
    union { double d; unsigned long long u; } v;
    if (which)
        v.u = u;
    else
        v.d = d;
    return v.u;
}

static unsigned merged_fbits(int which, unsigned u, float f)
{
    union { float f; unsigned u; } v;
    if (which)
        v.u = u;
    else
        v.f = f;
    return v.u;
}

static int *pointer_roundtrip(int *p)
{
    union { int *p; unsigned long n; } v;
    v.p = p;
    v.n += sizeof(int);
    return v.p;
}

static double copy_sum(double a, double b)
{
    complex_t x = {a, b}, y;
    y = x;
    return y.re - y.im;
}

static double read_complex(const complex_t *c)
{
    return c->re - c->im;
}

double escaping(complex_t x, pair_t p)
{
    complex_t *view = &x;
    view->im += p.b;
    return read_complex(view) + p.a;
}

complex_t mutate_param(complex_t x, int n)
{
    for (int i = 0; i < n; i++) {
        x.re = x.re * 2 + 1;
        x.im -= x.re;
    }
    return x;
}

double many_complex(complex_t a, complex_t b, complex_t c, complex_t d, complex_t e, complex_t f)
{
    return a.re + 2 * b.im + 3 * c.re + 4 * d.im + 5 * e.re + 6 * f.im + f.re - e.im;
}

long long many_pairs(pair_t a, pair_t b, pair_t c, pair_t d, pair_t e, pair_t f, pair_t g, pair_t h, pair_t i)
{
    return a.a + b.b * 2LL + c.a * 3LL + d.b * 4LL + e.a * 5LL + f.b * 6LL + g.a * 7LL + h.b * 8LL + i.a * 9LL + i.b * 10LL;
}

int main(void)
{
    pair_t p = make_pair(3, -7);
    printf("pair %d %d\n", p.a, p.b);
    p = swap_pair(p);
    printf("swap %d %d\n", p.a, p.b);
    p = swap_ptr(p);
    printf("swap_ptr %d %d\n", p.a, p.b);
    for (int c = 0; c < 2; c++) {
        pair_t q = pick_pair(c, 11, 4);
        printf("pick %d %d %d\n", c, q.a, q.b);
    }

    complex_t x = {1.5, -2.25}, y = {0.5, 4.0};
    complex_t s = cadd(x, y);
    printf("cadd %.4f %.4f\n", s.re, s.im);
    s = cadd_ptr(s, x);
    printf("cadd_ptr %.4f %.4f\n", s.re, s.im);
    s = pass_on(y);
    printf("pass_on %.4f %.4f\n", s.re, s.im);
    s = power(x, 5);
    printf("power %.4f %.4f\n", s.re, s.im);

    vec2_t v2 = vec2_scale((vec2_t){1.25f, -3.5f}, 2.0f);
    printf("vec2 %.3f %.3f\n", v2.x, v2.y);
    vec3_t a3 = {1, 2, 3}, b3 = {0.5f, -0.25f, 8};
    vec3_t v3 = vec3_add(a3, b3);
    printf("vec3 %.3f %.3f %.3f\n", v3.x, v3.y, v3.z);
    v3 = vec3_ptr(v3, a3);
    printf("vec3_ptr %.3f %.3f %.3f\n", v3.x, v3.y, v3.z);
    vec4_t v4 = vec4_mix((vec4_t){0, 1, 2, 3}, (vec4_t){4, 3, 2, 1}, 0.25f);
    printf("vec4 %.3f %.3f %.3f %.3f\n", v4.x, v4.y, v4.z, v4.w);
    dvec3_t d3 = dvec3_cross((dvec3_t){1, 0, 0}, (dvec3_t){0, 1, 0.5});
    printf("dvec3 %.3f %.3f %.3f\n", d3.x, d3.y, d3.z);
    dvec4_t d4 = dvec4_neg((dvec4_t){{1, -2, 3.5, -4.25}});
    printf("dvec4 %.3f %.3f %.3f %.3f\n", d4.v[0], d4.v[1], d4.v[2], d4.v[3]);
    one_t o = one_half((one_t){5});
    printf("one %.3f\n", o.d);

    small_t sm = small_next((small_t){'a', 300});
    printf("small %c %d\n", sm.c, sm.s);
    mixed_t mx = mixed_make(14, 2.25f);
    printf("mixed %d %.3f\n", mx.i, mx.f);
    wide_t wd = wide_make(-5, 3.0);
    printf("wide %lld %.3f\n", wd.l, wd.d);
    triple_t tr = triple_rotate((triple_t){1, 2, 3});
    printf("triple %d %d %d\n", tr.a, tr.b, tr.c);
    padded_t pd = padded_make('z', -0.75);
    printf("padded %c %.3f\n", pd.c, pd.d);
    bytes3_t b3b = bytes3_inc((bytes3_t){{'a', 'b', 'c'}});
    printf("bytes3 %c%c%c\n", b3b.b[0], b3b.b[1], b3b.b[2]);
    bytes7_t b7 = bytes7_rev((bytes7_t){{'1', '2', '3', '4', '5', '6', '7'}});
    printf("bytes7 %.7s\n", b7.b);
    shorts5_t s5 = shorts5_sum((shorts5_t){{1, 2, 3, 4, 5}}, (shorts5_t){{10, 20, 30, 40, -50}});
    printf("shorts5 %d %d %d %d %d\n", s5.s[0], s5.s[1], s5.s[2], s5.s[3], s5.s[4]);
    char text[16] = "abcdefghijklmno";
    span_t sp = span_skip((span_t){text, 15}, 4);
    printf("span %c %ld\n", *(char *)sp.p, sp.n);
    big_t bg = big_twice((big_t){{1, 2, 3, 4, 5}});
    printf("big %lld %lld %lld %lld %lld\n", bg.v[0], bg.v[1], bg.v[2], bg.v[3], bg.v[4]);

    printf("bits %llx %f\n", double_bits(-2.5), bits_double(0x400c000000000000ull));
    printf("fbits %x %f\n", float_bits(1.75f), bits_float(0x40490fdbu));
    for (int which = 0; which < 2; which++)
        printf("merged %llx %x\n", merged_bits(which + sink, 0x7ff0000000000001ull, 0.5), merged_fbits(which + sink, 0x7f800001u, 0.5f));
    int cells[2] = {5, 9};
    printf("ptr %d\n", *pointer_roundtrip(cells));
    printf("copy %.3f\n", copy_sum(7.5, 0.25));
    printf("escaping %.3f\n", escaping((complex_t){4.5, 1.25}, make_pair(3, -2)));
    complex_t mp = mutate_param((complex_t){0.5, 10}, 3);
    printf("mutate %.3f %.3f\n", mp.re, mp.im);
    complex_t cs[6] = {{1, 2}, {3, 4}, {5, 6}, {7, 8}, {9, 10}, {11, 12}};
    printf("many_complex %.3f\n", many_complex(cs[0], cs[1], cs[2], cs[3], cs[4], cs[5]));
    printf("many_pairs %lld\n", many_pairs(make_pair(1, 2), make_pair(3, 4), make_pair(5, 6), make_pair(7, 8), make_pair(9, 10), make_pair(11, 12),
                                         make_pair(13, 14), make_pair(15, 16), make_pair(17, -18)));
    sink = p.a;
    return 0;
}
