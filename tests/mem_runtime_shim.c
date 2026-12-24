/* Calls the block memory operations tests/mem_runtime_codegen.c generated
 * (prefix p: optimized and inline, r: optimized with the routines below
 * registered, z: unoptimized) and checks the bytes they leave, the guards
 * around them and their results against byte loops; returns the number of
 * the first check that fails (the prefix's base plus the check), 0 when all
 * pass. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifndef MEM_FREESTANDING
#include <stdio.h>
#endif

#include "mem_runtime_sizes.h"

typedef void (*transfer_t)(void *, const void *);
typedef void (*fill_t)(void *, int);
typedef void (*zero_t)(void *);
typedef int32_t (*compare_t)(const void *, const void *);
typedef void (*transfer_n_t)(void *, const void *, size_t);
typedef void (*fill_n_t)(void *, int, size_t);
typedef int32_t (*compare_n_t)(const void *, const void *, size_t);

typedef struct {
    int size;
    transfer_t copy, move, vcopy, vmove;
    fill_t fill, vfill;
    zero_t zero;
    compare_t cmp, eq, vcmp, veq;
} sized_t;

typedef struct {
    int base;
    const sized_t *sized;
    size_t count;
    transfer_n_t copy, move, vcopy, vmove;
    fill_n_t fill, zero, vfill;
    compare_n_t cmp, eq, vcmp, veq;
    void (*gcopy)(void *);
    void (*gfill)(void);
    void (*gmove)(void);
    unsigned char *area;
    void (*copy32)(void *, const void *, uint32_t);
    void (*copy_i8)(void *, const void *);
    void (*fill_i16)(void *);
    const uint32_t *inline_bytes;
    bool routines;
} prefix_t;

#define DECLARE_SIZE(P, n)                                                                                                                 \
    void P##_copy_##n(void *, const void *);                                                                                               \
    void P##_move_##n(void *, const void *);                                                                                               \
    void P##_vcopy_##n(void *, const void *);                                                                                              \
    void P##_vmove_##n(void *, const void *);                                                                                              \
    void P##_fill_##n(void *, int);                                                                                                        \
    void P##_zero_##n(void *);                                                                                                             \
    int32_t P##_cmp_##n(const void *, const void *);                                                                                       \
    int32_t P##_eq_##n(const void *, const void *);                                                                                        \
    void P##_vfill_##n(void *, int);                                                                                                       \
    int32_t P##_vcmp_##n(const void *, const void *);                                                                                      \
    int32_t P##_veq_##n(const void *, const void *);
#define ENTRY(P, n)                                                                                                                        \
    {n, P##_copy_##n, P##_move_##n, P##_vcopy_##n, P##_vmove_##n, P##_fill_##n, P##_vfill_##n, P##_zero_##n, P##_cmp_##n, P##_eq_##n,     \
     P##_vcmp_##n, P##_veq_##n},
#define DECLARE_PREFIX(P)                                                                                                                  \
    void P##_copy(void *, const void *, size_t);                                                                                           \
    void P##_move(void *, const void *, size_t);                                                                                           \
    void P##_vcopy(void *, const void *, size_t);                                                                                          \
    void P##_vmove(void *, const void *, size_t);                                                                                          \
    void P##_fill(void *, int, size_t);                                                                                                    \
    void P##_zero(void *, int, size_t);                                                                                                    \
    int32_t P##_cmp(const void *, const void *, size_t);                                                                                   \
    int32_t P##_eq(const void *, const void *, size_t);                                                                                    \
    void P##_vfill(void *, int, size_t);                                                                                                   \
    int32_t P##_vcmp(const void *, const void *, size_t);                                                                                  \
    int32_t P##_veq(const void *, const void *, size_t);                                                                                   \
    void P##_gcopy(void *);                                                                                                                \
    void P##_gfill(void);                                                                                                                  \
    void P##_gmove(void);                                                                                                                  \
    extern unsigned char P##_area[64];                                                                                                     \
    void P##_copy32(void *, const void *, uint32_t);                                                                                       \
    void P##_copy_i8(void *, const void *);                                                                                                \
    void P##_fill_i16(void *);                                                                                                             \
    extern uint32_t P##_inline_bytes;
#define PREFIX(P, base_check, with_routines)                                                                                               \
    {base_check, P##_sized, sizeof P##_sized / sizeof P##_sized[0], P##_copy, P##_move, P##_vcopy, P##_vmove, P##_fill, P##_zero,          \
     P##_vfill, P##_cmp, P##_eq, P##_vcmp, P##_veq, P##_gcopy, P##_gfill, P##_gmove, P##_area, P##_copy32, P##_copy_i8, P##_fill_i16,      \
     &P##_inline_bytes, with_routines}

#define DECLARE_p(n) DECLARE_SIZE(p, n)
#define DECLARE_r(n) DECLARE_SIZE(r, n)
#define DECLARE_z(n) DECLARE_SIZE(z, n)
#define ENTRY_p(n) ENTRY(p, n)
#define ENTRY_r(n) ENTRY(r, n)
#define ENTRY_z(n) ENTRY(z, n)
MEM_RUNTIME_SIZES(DECLARE_p)
MEM_RUNTIME_SIZES(DECLARE_r)
MEM_RUNTIME_SIZES(DECLARE_z)
DECLARE_PREFIX(p)
DECLARE_PREFIX(r)
DECLARE_PREFIX(z)
static const sized_t p_sized[] = {MEM_RUNTIME_SIZES(ENTRY_p)};
static const sized_t r_sized[] = {MEM_RUNTIME_SIZES(ENTRY_r)};
static const sized_t z_sized[] = {MEM_RUNTIME_SIZES(ENTRY_z)};

/* The routines prefix r's module registers, counting their calls. */
static unsigned routine_calls;

void *shim_copy(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    routine_calls++;
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
    return dst;
}

void *shim_move(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    routine_calls++;
    if ((uintptr_t)d - (uintptr_t)s < n)
        while (n--)
            d[n] = s[n];
    else
        for (size_t i = 0; i < n; i++)
            d[i] = s[i];
    return dst;
}

void *shim_fill(void *dst, int value, size_t n)
{
    unsigned char *d = dst;
    routine_calls++;
    for (size_t i = 0; i < n; i++)
        d[i] = (unsigned char)value;
    return dst;
}

int shim_compare(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    routine_calls++;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i])
            return x[i] < y[i] ? -1 : 1;
    return 0;
}

enum { GUARD = 32, LIMIT = 4200, AREA = LIMIT + 2 * GUARD + 64, WIDE_FILL = 40000 };

/* Aligned beyond any alignment the checks take, so that offsets alone decide which ranges agree. */
static _Alignas(16) unsigned char buffer[AREA], other[AREA], expected[AREA], wide[WIDE_FILL + 2 * GUARD];

static unsigned char pattern(size_t i, unsigned seed)
{
    return (unsigned char)(i * 37 + seed * 11 + (i >> 3) + 0x81);
}

static void prepare(unsigned char *bytes, unsigned seed)
{
    for (size_t i = 0; i < AREA; i++)
        bytes[i] = pattern(i, seed);
}

static bool same(const unsigned char *a, const unsigned char *b, size_t size)
{
    for (size_t i = 0; i < size; i++)
        if (a[i] != b[i])
            return false;
    return true;
}

static int sign(int32_t value)
{
    return value < 0 ? -1 : value > 0;
}

#ifdef MEM_RUNTIME_ALIGNMENT_CHECK
/* x86's EFLAGS.AC, which Linux honours (CR0.AM): while it is set, an access of 2, 4 or 8 bytes at an address that is
 * not a multiple of its size traps (SIGBUS).  The checks run with it set where the code was generated for accesses
 * that must be aligned to at most the largest of those sizes the target accesses (run_mem_runtime.sh). */
enum { ALIGNMENT_CHECK_FLAG = 1u << 18 };
#if defined(__x86_64__)
#define ALIGNMENT_CHECK(on)                                                                                                                \
    __builtin_ia32_writeeflags_u64(on ? __builtin_ia32_readeflags_u64() | ALIGNMENT_CHECK_FLAG : __builtin_ia32_readeflags_u64() & ~(uint64_t)ALIGNMENT_CHECK_FLAG)
#else
#define ALIGNMENT_CHECK(on)                                                                                                                \
    __builtin_ia32_writeeflags_u32(on ? __builtin_ia32_readeflags_u32() | ALIGNMENT_CHECK_FLAG : __builtin_ia32_readeflags_u32() & ~(uint32_t)ALIGNMENT_CHECK_FLAG)
#endif
#else
#define ALIGNMENT_CHECK(on) ((void)(on))
#endif

static int failed(const prefix_t *prefix, int check, size_t size, size_t detail)
{
    ALIGNMENT_CHECK(false);
#ifndef MEM_FREESTANDING
    printf("prefix check %d (base %d): size %zu, detail %zu\n", check, prefix->base, size, detail);
#else
    (void)size;
    (void)detail;
#endif
    return prefix->base + check;
}

/* Address residues the checks take, enough for every alignment up to 8 that accesses may need. */
enum { RESIDUES = 8 };

/* A copy of `size` bytes, from and to unaligned addresses and aligned ones, the source agreeing with the destination
 * in its low bits, one past it, or three times as far, and onto itself (IR.md: the ranges of a copy are the same or do
 * not overlap). */
static bool check_copy(transfer_n_t variable, transfer_t constant, size_t size)
{
    prepare(buffer, 1);
    prepare(expected, 1);
    if (variable)
        variable(buffer + GUARD + 1, buffer + GUARD + 1, size);
    else
        constant(buffer + GUARD + 1, buffer + GUARD + 1);
    if (!same(buffer, expected, AREA))
        return false;
    for (size_t shift = 0; shift < 3 * RESIDUES; shift++) {
        prepare(buffer, 1);
        prepare(other, 2);
        prepare(expected, 2);
        size_t at = shift % RESIDUES, kind = shift / RESIDUES;
        unsigned char *dst = other + GUARD + at, *src = buffer + GUARD + (kind == 0 ? at : kind == 1 ? at + 1 : 3 * at);
        for (size_t i = 0; i < size; i++)
            expected[GUARD + at + i] = src[i];
        if (variable)
            variable(dst, src, size);
        else
            constant(dst, src);
        if (!same(other, expected, AREA))
            return false;
    }
    return true;
}

/* A move of `size` bytes within one buffer, the destination before, at and after the source, the source at every
 * residue. */
static bool check_move(transfer_n_t variable, transfer_t constant, size_t size)
{
    static const int deltas[] = {-33, -17, -16, -12, -9, -8, -4, -3, -1, 0, 1, 3, 4, 8, 9, 12, 16, 17, 33};
    for (size_t at = 2 * GUARD; at < 2 * GUARD + RESIDUES; at++) {
        for (size_t d = 0; d < sizeof deltas / sizeof deltas[0]; d++) {
            prepare(buffer, 3);
            prepare(expected, 3);
            unsigned char *src = buffer + at, *dst = src + deltas[d];
            for (size_t i = 0; i < size; i++)
                expected[(ptrdiff_t)at + deltas[d] + (ptrdiff_t)i] = buffer[at + i];
            if (variable)
                variable(dst, src, size);
            else
                constant(dst, src);
            if (!same(buffer, expected, AREA))
                return false;
        }
    }
    return true;
}

/* A fill of `size` bytes from every residue. */
static bool check_fill(fill_n_t variable, fill_t constant, size_t size, int value)
{
    for (size_t at = 0; at < RESIDUES; at++) {
        prepare(buffer, 4);
        prepare(expected, 4);
        for (size_t i = 0; i < size; i++)
            expected[GUARD + at + i] = (unsigned char)value;
        if (variable)
            variable(buffer + GUARD + at, value, size);
        else
            constant(buffer + GUARD + at, value);
        if (!same(buffer, expected, AREA))
            return false;
    }
    return true;
}

static int32_t compare_call(compare_n_t variable, compare_t constant, const void *a, const void *b, size_t size)
{
    return variable ? variable(a, b, size) : constant(a, b);
}

/* A three-way compare (`equality`: the 1 or 0 of equal ranges) of equal ranges and of ranges whose first difference
 * is at the start, the middle or the end, the bytes after it ordered the other way; the ranges at `a_at` and `b_at`
 * bytes past the guard. */
static bool check_compare_at(compare_n_t variable, compare_t constant, size_t size, bool equality, size_t a_at, size_t b_at)
{
    prepare(buffer, 5);
    for (size_t i = 0; i < AREA; i++)
        other[i] = buffer[i];
    const unsigned char *a = buffer + GUARD + a_at, *b = other + GUARD + b_at;
    for (size_t i = 0; i < size + 8; i++)
        other[GUARD + b_at + i] = buffer[GUARD + a_at + i];
    int32_t result = compare_call(variable, constant, a, b, size);
    if (equality ? result != 1 : result != 0)
        return false;
    size_t positions[] = {0, size / 2, size ? size - 1 : 0};
    for (size_t p = 0; size && p < 3; p++) {
        size_t at = positions[p];
        buffer[GUARD + a_at + at] = 0x80;
        other[GUARD + b_at + at] = 0x01;
        for (size_t i = at + 1; i < size; i++) {
            buffer[GUARD + a_at + i] = 0x00;
            other[GUARD + b_at + i] = 0xFF;
        }
        int32_t above = compare_call(variable, constant, a, b, size), below = compare_call(variable, constant, b, a, size);
        if (equality ? above != 0 || below != 0 : sign(above) != 1 || sign(below) != -1)
            return false;
        for (size_t i = at; i < size; i++)
            other[GUARD + b_at + i] = buffer[GUARD + a_at + i];
    }
    return true;
}

/* The same with the ranges disagreeing in their low address bits (in the lowest, or only above 2 and 4), and agreeing
 * at every residue. */
static bool check_compare(compare_n_t variable, compare_t constant, size_t size, bool equality)
{
    static const size_t disagreeing[][2] = {{1, 2}, {1, 3}, {1, 5}};
    for (size_t d = 0; d < sizeof disagreeing / sizeof disagreeing[0]; d++)
        if (!check_compare_at(variable, constant, size, equality, disagreeing[d][0], disagreeing[d][1]))
            return false;
    for (size_t at = 0; at < RESIDUES; at++)
        if (!check_compare_at(variable, constant, size, equality, at, at))
            return false;
    return true;
}

static int check_prefix(const prefix_t *prefix)
{
    for (size_t s = 0; s < prefix->count; s++) {
        const sized_t *entry = &prefix->sized[s];
        size_t size = (size_t)entry->size;
        unsigned calls = routine_calls;
        if (!check_copy(NULL, entry->copy, size))
            return failed(prefix, 1, size, 0);
        if (!check_move(NULL, entry->move, size))
            return failed(prefix, 2, size, 0);
        if (!check_copy(NULL, entry->vcopy, size))
            return failed(prefix, 3, size, 0);
        if (!check_move(NULL, entry->vmove, size))
            return failed(prefix, 4, size, 0);
        if (!check_fill(NULL, entry->fill, size, 0xA5) || !check_fill(NULL, entry->fill, size, 0x7F) || !check_fill(NULL, entry->fill, size, 0))
            return failed(prefix, 5, size, 0);
        if (!check_fill(NULL, entry->vfill, size, 0xA5) || !check_fill(NULL, entry->vfill, size, 0))
            return failed(prefix, 10, size, 0);
        prepare(buffer, 6);
        prepare(expected, 6);
        for (size_t i = 0; i < size; i++)
            expected[GUARD + i] = 0;
        entry->zero(buffer + GUARD);
        if (!same(buffer, expected, AREA))
            return failed(prefix, 6, size, 0);
        if (!check_compare(NULL, entry->cmp, size, false))
            return failed(prefix, 7, size, 0);
        if (!check_compare(NULL, entry->eq, size, true))
            return failed(prefix, 8, size, 0);
        if (!check_compare(NULL, entry->vcmp, size, false) || !check_compare(NULL, entry->veq, size, true))
            return failed(prefix, 24, size, 0);
        /* The sizes the generator states always expand inline. */
        if (size <= *prefix->inline_bytes && routine_calls != calls)
            return failed(prefix, 9, size, routine_calls - calls);
    }
    for (size_t size = 0; size <= LIMIT; size += size < 140 ? 1 : size < 600 ? 13 : 997) {
        unsigned calls = routine_calls;
        if (!check_copy(prefix->copy, NULL, size))
            return failed(prefix, 11, size, 0);
        if (!check_move(prefix->move, NULL, size))
            return failed(prefix, 12, size, 0);
        if (!check_fill(prefix->fill, NULL, size, 0xC3) || !check_fill(prefix->fill, NULL, size, 0))
            return failed(prefix, 15, size, 0);
        if (!check_compare(prefix->cmp, NULL, size, false))
            return failed(prefix, 17, size, 0);
        if (!check_compare(prefix->eq, NULL, size, true))
            return failed(prefix, 18, size, 0);
        /* A size known only when it runs calls the routine when there is one. */
        if (prefix->routines && routine_calls == calls)
            return failed(prefix, 19, size, 0);
        if (!prefix->routines && routine_calls != calls)
            return failed(prefix, 20, size, 0);
        /* Volatile operations never call a routine. */
        calls = routine_calls;
        if (!check_copy(prefix->vcopy, NULL, size) || !check_move(prefix->vmove, NULL, size))
            return failed(prefix, 25, size, 0);
        if (!check_fill(prefix->vfill, NULL, size, 0xE1))
            return failed(prefix, 16, size, 0);
        if (!check_compare(prefix->vcmp, NULL, size, false) || !check_compare(prefix->veq, NULL, size, true))
            return failed(prefix, 26, size, 0);
        if (routine_calls != calls)
            return failed(prefix, 27, size, routine_calls - calls);
    }
    for (size_t size = 0; size < 300; size += 7) {
        prepare(buffer, 7);
        prepare(other, 8);
        prepare(expected, 8);
        for (size_t i = 0; i < size; i++)
            expected[GUARD + i] = buffer[GUARD + 5 + i];
        prefix->copy32(other + GUARD, buffer + GUARD + 5, (uint32_t)size);
        if (!same(other, expected, AREA))
            return failed(prefix, 21, size, 0);
    }
    static const char text[] = "block memory operations on globals!!";
    unsigned char copied[sizeof text + 1];
    copied[sizeof text] = 0x33;
    prefix->gcopy(copied);
    if (!same(copied, (const unsigned char *)text, sizeof text) || copied[sizeof text] != 0x33)
        return failed(prefix, 22, sizeof text, 0);
    prefix->gfill();
    for (size_t i = 0; i < 64; i++)
        if (prefix->area[i] != (i < 50 ? 0x5A : 0))
            return failed(prefix, 23, 50, i);
    for (size_t i = 0; i < 64; i++)
        prefix->area[i] = pattern(i, 9);
    prefix->gmove();
    for (size_t i = 0; i < 64; i++)
        if (prefix->area[i] != (i >= 3 && i < 23 ? pattern(i - 3, 9) : pattern(i, 9)))
            return failed(prefix, 13, 20, i);
    if (!check_copy(NULL, prefix->copy_i8, 200))
        return failed(prefix, 14, 200, 0);
    for (size_t i = 0; i < sizeof wide; i++)
        wide[i] = 0x11;
    prefix->fill_i16(wide + GUARD);
    for (size_t i = 0; i < sizeof wide; i++)
        if (wide[i] != (i >= GUARD && i < GUARD + WIDE_FILL ? 0x77 : 0x11))
            return failed(prefix, 28, WIDE_FILL, i);
    return 0;
}

static int mem_check(void)
{
    const prefix_t prefixes[] = {PREFIX(p, 0, false), PREFIX(r, 30, true), PREFIX(z, 60, false)};
    for (size_t p = 0; p < sizeof prefixes / sizeof prefixes[0]; p++) {
        ALIGNMENT_CHECK(true);
        int result = check_prefix(&prefixes[p]);
        ALIGNMENT_CHECK(false);
        if (result)
            return result;
    }
    return 0;
}

#ifdef MEM_FREESTANDING
int test_main(void)
{
    return mem_check();
}
#else
int main(void)
{
    return mem_check();
}
#endif
