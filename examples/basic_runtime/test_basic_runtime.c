#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern int64_t anvil_rt_memory_select(int64_t idx,
                                      int64_t a,
                                      int64_t b,
                                      int8_t tiny,
                                      double fp);
extern int64_t anvil_rt_dynamic_alloca(int64_t count);
extern int64_t anvil_rt_global_plus(int64_t x);
extern const char *anvil_rt_string(void);
extern int8_t anvil_rt_signed_byte(void);
extern uint8_t anvil_rt_unsigned_byte(void);
extern int64_t anvil_rt_switch_pick(int64_t value);
extern int8_t anvil_rt_sdiv8(int8_t a, int8_t c, int8_t b);
extern uint8_t anvil_rt_udiv8(uint8_t a, uint8_t c, uint8_t b);
extern int8_t anvil_rt_smod8(int8_t a, int8_t c, int8_t b);
extern uint8_t anvil_rt_umod8(uint8_t a, uint8_t c, uint8_t b);
extern int16_t anvil_rt_sdiv16(int16_t a, int16_t c, int16_t b);
extern uint16_t anvil_rt_udiv16(uint16_t a, uint16_t c, uint16_t b);
extern int16_t anvil_rt_smod16(int16_t a, int16_t c, int16_t b);
extern uint16_t anvil_rt_umod16(uint16_t a, uint16_t c, uint16_t b);
#define NARROW_ATOMICS(bits, type) \
    extern int32_t anvil_rt_atomic_load##bits(type *p, type v, type desired); \
    extern int32_t anvil_rt_atomic_exchange##bits(type *p, type v, type desired); \
    extern int32_t anvil_rt_atomic_add##bits(type *p, type v, type desired); \
    extern int32_t anvil_rt_atomic_sub##bits(type *p, type v, type desired); \
    extern int32_t anvil_rt_atomic_and##bits(type *p, type v, type desired); \
    extern int32_t anvil_rt_atomic_or##bits(type *p, type v, type desired); \
    extern int32_t anvil_rt_atomic_xor##bits(type *p, type v, type desired); \
    extern int32_t anvil_rt_atomic_cmpxchg##bits(type *p, type v, type desired);
NARROW_ATOMICS(8, int8_t)
NARROW_ATOMICS(16, uint16_t)
extern int64_t anvil_rt_stack_sum10(int64_t a0,
                                    int64_t a1,
                                    int64_t a2,
                                    int64_t a3,
                                    int64_t a4,
                                    int64_t a5,
                                    int64_t a6,
                                    int64_t a7,
                                    int64_t a8,
                                    int64_t a9);
extern double anvil_rt_fp_stack_arg(double a0,
                                    double a1,
                                    double a2,
                                    double a3,
                                    double a4,
                                    double a5,
                                    double a6,
                                    double a7,
                                    double a8);
extern const char *anvil_rt_ptr_stack_arg(const char *p0,
                                          const char *p1,
                                          const char *p2,
                                          const char *p3,
                                          const char *p4,
                                          const char *p5,
                                          const char *p6,
                                          const char *p7,
                                          const char *p8);

static int failures = 0;

static void check_i64(const char *name, int64_t got, int64_t expected)
{
    if (got != expected) {
        printf("[FAIL] %s: got %lld, expected %lld\n",
               name, (long long)got, (long long)expected);
        failures++;
        return;
    }

    printf("[PASS] %s: %lld\n", name, (long long)got);
}

static void check_str(const char *name, const char *got, const char *expected)
{
    if (!got || strcmp(got, expected) != 0) {
        printf("[FAIL] %s: got %s, expected %s\n",
               name, got ? got : "(null)", expected);
        failures++;
        return;
    }

    printf("[PASS] %s: %s\n", name, got);
}

static void check_f64(const char *name, double got, double expected)
{
    if (got != expected) {
        printf("[FAIL] %s: got %.17g, expected %.17g\n",
               name, got, expected);
        failures++;
        return;
    }

    printf("[PASS] %s: %.17g\n", name, got);
}

/* The narrow divisions against C's, over a grid of operands (signed
 * MIN / -1 left out: undefined in the IR); the count that differ. */
static int narrow_division_mismatches(void)
{
    static const int16_t wide[] = {-32768, -32767, -1000, -255, -128, -7, -1, 0, 1, 2, 7, 127, 128, 255, 256, 1000, 32767};
    int mismatches = 0;
    for (int a = -128; a < 128; a += 5) {
        for (int c = -128; c < 128; c += 9) {
            for (int b = -128; b < 128; b += 3) {
                int8_t sum = (int8_t)(a + c), divisor = (int8_t)b;
                uint8_t usum = (uint8_t)(a + c), udivisor = (uint8_t)b;
                if (divisor != 0 && !(sum == INT8_MIN && divisor == -1)) {
                    mismatches += anvil_rt_sdiv8((int8_t)a, (int8_t)c, divisor) != (int8_t)(sum / divisor);
                    mismatches += anvil_rt_smod8((int8_t)a, (int8_t)c, divisor) != (int8_t)(sum % divisor);
                }
                if (udivisor != 0) {
                    mismatches += anvil_rt_udiv8((uint8_t)a, (uint8_t)c, udivisor) != (uint8_t)(usum / udivisor);
                    mismatches += anvil_rt_umod8((uint8_t)a, (uint8_t)c, udivisor) != (uint8_t)(usum % udivisor);
                }
            }
        }
    }
    size_t count = sizeof(wide) / sizeof(wide[0]);
    for (size_t i = 0; i < count; i++) {
        for (size_t j = 0; j < count; j++) {
            for (size_t k = 0; k < count; k++) {
                int16_t sum = (int16_t)(wide[i] + wide[j]), divisor = wide[k];
                uint16_t usum = (uint16_t)(wide[i] + wide[j]), udivisor = (uint16_t)wide[k];
                if (divisor != 0 && !(sum == INT16_MIN && divisor == -1)) {
                    mismatches += anvil_rt_sdiv16(wide[i], wide[j], divisor) != (int16_t)(sum / divisor);
                    mismatches += anvil_rt_smod16(wide[i], wide[j], divisor) != (int16_t)(sum % divisor);
                }
                if (udivisor != 0) {
                    mismatches += anvil_rt_udiv16((uint16_t)wide[i], (uint16_t)wide[j], udivisor) != (uint16_t)(usum / udivisor);
                    mismatches += anvil_rt_umod16((uint16_t)wide[i], (uint16_t)wide[j], udivisor) != (uint16_t)(usum % udivisor);
                }
            }
        }
    }
    return mismatches;
}

/* Each narrow atomic over a grid of values: the previous value it returns
 * (extended to 32 bits) and what it leaves in memory, against C's; the
 * count that differ. */
#define CHECK_ATOMIC(bits, type, operation, value, operand, desired, after)   \
    do {                                                                    \
        type cell = (type)(value);                                          \
        int32_t old = anvil_rt_atomic_##operation##bits(&cell, (type)(operand), (type)(desired)); \
        mismatches += old != (int32_t)(type)(value) || cell != (type)(after); \
    } while (0)

static int narrow_atomic_mismatches(void)
{
    static const int values[] = {-32768, -129, -128, -1, 0, 1, 2, 126, 127, 128, 255, 256, 32767, 65535};
    size_t count = sizeof(values) / sizeof(values[0]);
    int mismatches = 0;
    for (size_t i = 0; i < count; i++) {
        for (size_t j = 0; j < count; j++) {
            int value = values[i], operand = values[j];
            int8_t b = (int8_t)value, bo = (int8_t)operand;
            uint16_t h = (uint16_t)value, ho = (uint16_t)operand;
            CHECK_ATOMIC(8, int8_t, load, value, operand, 0, b);
            CHECK_ATOMIC(8, int8_t, exchange, value, operand, 0, bo);
            CHECK_ATOMIC(8, int8_t, add, value, operand, 0, b + bo);
            CHECK_ATOMIC(8, int8_t, sub, value, operand, 0, b - bo);
            CHECK_ATOMIC(8, int8_t, and, value, operand, 0, b & bo);
            CHECK_ATOMIC(8, int8_t, or, value, operand, 0, b | bo);
            CHECK_ATOMIC(8, int8_t, xor, value, operand, 0, b ^ bo);
            CHECK_ATOMIC(8, int8_t, cmpxchg, value, operand, 77, b == bo ? 77 : b);
            CHECK_ATOMIC(16, uint16_t, load, value, operand, 0, h);
            CHECK_ATOMIC(16, uint16_t, exchange, value, operand, 0, ho);
            CHECK_ATOMIC(16, uint16_t, add, value, operand, 0, h + ho);
            CHECK_ATOMIC(16, uint16_t, sub, value, operand, 0, h - ho);
            CHECK_ATOMIC(16, uint16_t, and, value, operand, 0, h & ho);
            CHECK_ATOMIC(16, uint16_t, or, value, operand, 0, h | ho);
            CHECK_ATOMIC(16, uint16_t, xor, value, operand, 0, h ^ ho);
            CHECK_ATOMIC(16, uint16_t, cmpxchg, value, operand, 4321, h == ho ? 4321 : h);
            CHECK_ATOMIC(16, uint16_t, cmpxchg, h ^ 1, operand, 4321, (uint16_t)(h ^ 1) == ho ? 4321 : (uint16_t)(h ^ 1));
        }
    }
    return mismatches;
}

int main(void)
{
    const char *stack_ptr = "stack-pointer";

    check_i64("memory/select/casts/fp",
              anvil_rt_memory_select(2, 40, 12, (int8_t)-3, -4.9),
              294);
    check_i64("dynamic alloca",
              anvil_rt_dynamic_alloca(3),
              77);
    check_i64("global load",
              anvil_rt_global_plus(9),
              50);
    check_str("string literal",
              anvil_rt_string(),
              "anvil-mir");
    check_i64("signed byte global",
              anvil_rt_signed_byte(),
              -5);
    check_i64("unsigned byte global",
              anvil_rt_unsigned_byte(),
              250);
    check_i64("switch case zero",
              anvil_rt_switch_pick(0),
              10);
    check_i64("switch case positive",
              anvil_rt_switch_pick(7),
              70);
    check_i64("switch case negative",
              anvil_rt_switch_pick(-3),
              33);
    check_i64("switch default",
              anvil_rt_switch_pick(99),
              -1);
    check_i64("incoming stack int args",
              anvil_rt_stack_sum10(1, 2, 3, 4, 5, 6, 7, 8, 9, 10),
              55);
    check_f64("incoming stack fp arg",
              anvil_rt_fp_stack_arg(1.25, 2.0, 3.0, 4.0, 5.0,
                                    6.0, 7.0, 8.0, 8.75),
              10.0);
    check_str("incoming stack pointer arg",
              anvil_rt_ptr_stack_arg("p0", "p1", "p2", "p3", "p4",
                                     "p5", "p6", "p7", stack_ptr),
              stack_ptr);

    check_i64("narrow division mismatches", narrow_division_mismatches(), 0);
    check_i64("narrow atomic mismatches", narrow_atomic_mismatches(), 0);

    if (failures) {
        printf("%d basic runtime test(s) failed\n", failures);
        return 1;
    }

    printf("basic runtime tests passed\n");
    return 0;
}
