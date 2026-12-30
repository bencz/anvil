#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "platform/threads.h"

typedef uint64_t (*atomic_function)(void *, uint64_t, uint64_t);
typedef struct {
    atomic_function function;
    unsigned size;
    unsigned operation;
    unsigned order;
    unsigned sign;      /* the old value sign-extended from its size */
} atomic_case;

#include "atomic_cases.h"

/* An aligned doubleword seen as its bytes. */
typedef union {
    uint64_t word;
    unsigned char bytes[8];
} storage_cell;

/* The `size`-byte value at `bytes`, in the target's byte order. */
static uint64_t field_read(const unsigned char *bytes, unsigned size)
{
    uint8_t byte;
    uint16_t half;
    uint32_t word;
    uint64_t doubleword;
    switch (size)
    {
        case 1:
            memcpy(&byte, bytes, 1);
            return byte;
        case 2:
            memcpy(&half, bytes, 2);
            return half;
        case 4:
            memcpy(&word, bytes, 4);
            return word;
        default:
            memcpy(&doubleword, bytes, 8);
            return doubleword;
    }
}

static void field_write(unsigned char *bytes, unsigned size, uint64_t value)
{
    uint8_t byte = (uint8_t)value;
    uint16_t half = (uint16_t)value;
    uint32_t word = (uint32_t)value;
    switch (size)
    {
        case 1:
            memcpy(bytes, &byte, 1);
            break;
        case 2:
            memcpy(bytes, &half, 2);
            break;
        case 4:
            memcpy(bytes, &word, 4);
            break;
        default:
            memcpy(bytes, &value, 8);
            break;
    }
}

typedef struct {
    uint64_t counter;
    uint64_t sums[4];
} concurrent_case;

enum { FIELD_INCREMENTS = 50000 };

/* Each thread adds to its own byte and its own halfword of shared words:
 * an update of one field through its word keeps the others. */
typedef struct {
    storage_cell bytes;
    storage_cell halves;
} field_case;

static void increment_fields(void *opaque, size_t index)
{
    field_case *state = opaque;
    for (unsigned iteration = 0; iteration < FIELD_INCREMENTS; iteration++)
    {
        atomic_case_0_3_0(state->bytes.bytes + index, 1, 0);
        atomic_case_1_3_0(state->halves.bytes + 2 * index, 1, 0);
    }
}

static void increment(void *opaque, size_t index)
{
    concurrent_case *state = opaque;
    uint64_t sum = 0;
    for (unsigned iteration = 0; iteration < 50000; iteration++)
        sum += atomic_case_3_3_0(&state->counter, 1, 0);

    state->sums[index] = sum;
}

static void increment_with_compare(void *opaque, size_t index)
{
    concurrent_case *state = opaque;
    uint64_t sum = 0;
    uint64_t expected = atomic_case_3_0_0(&state->counter, 0, 0);
    for (unsigned iteration = 0; iteration < 50000; iteration++)
    {
        for (;;)
        {
            uint64_t old = atomic_case_3_8_4(&state->counter, expected + 1, expected);
            if (old == expected)
            {
                sum += old;
                expected = old + 1;
                break;
            }

            expected = old;
        }
    }

    state->sums[index] = sum;
}

typedef struct {
    uint32_t ready;
    unsigned payload;
    bool failed;
} publication_case;

static void publish(void *opaque, size_t index)
{
    publication_case *state = opaque;
    for (unsigned iteration = 1; iteration <= 20000; iteration++)
    {
        uint64_t wanted = index == 0 ? 0 : 1;
        while (atomic_case_2_0_1(&state->ready, 0, 0) != wanted)
        {
        }

        if (index == 0)
            state->payload = iteration;
        else if (state->payload != iteration)
            state->failed = true;

        atomic_case_2_1_2(&state->ready, wanted ^ 1, 0);
    }
}

int main(void)
{
    uint64_t inputs[32];
    uint64_t sum = 0;
    for (unsigned index = 0; index < 32; index++)
    {
        inputs[index] = UINT64_C(0x13931a187f) + index * 17;
        sum += inputs[index];
    }

    for (unsigned mismatch = 0; mismatch < 2; mismatch++)
    {
        uint64_t storage = inputs[0] + mismatch;
        uint64_t expected = storage + sum;
        uint64_t observed = atomic_pressure(&storage, inputs);
        if (observed != expected || storage != (mismatch ? inputs[0] + 1 : inputs[1]))
        {
            fprintf(stderr, "atomic CAS failed under register pressure\n");
            return 1;
        }
    }

    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++)
    {
        const atomic_case *test = &cases[index];
        uint64_t mask = test->size == 8 ? UINT64_MAX : (UINT64_C(1) << (test->size * 8)) - 1;
        for (unsigned sample = 0; sample < 32; sample++)
        {
            /* The value at every aligned offset of a doubleword, in the
             * target's byte order: the bytes around it stay. */
            unsigned offset = sample % (8 / test->size) * test->size;
            storage_cell cell = { UINT64_C(0xa7b392cdfe019583) ^ (sample * UINT64_C(0x193387aba2)) };
            storage_cell wanted_cell = cell;
            uint64_t original = field_read(cell.bytes + offset, test->size);
            uint64_t operand = (UINT64_C(0xf131def71913) + sample) & mask;
            uint64_t expected = sample & 1 ? original : original ^ 1;
            uint64_t after = original;
            switch (test->operation)
            {
                case 1:
                case 2:
                    after = operand;
                    break;
                case 3:
                    after += operand;
                    break;
                case 4:
                    after -= operand;
                    break;
                case 5:
                    after &= operand;
                    break;
                case 6:
                    after |= operand;
                    break;
                case 7:
                    after ^= operand;
                    break;
                case 8:
                    if (expected == original)
                        after = operand;
                    break;
                default:
                    break;
            }

            uint64_t old = test->function(cell.bytes + offset, operand, expected);
            uint64_t wanted_old = test->operation == 1 ? 0 : original;
            uint64_t sign_bit = UINT64_C(1) << (test->size * 8 - 1);
            if (test->sign && (wanted_old & sign_bit))
                wanted_old |= ~mask;
            field_write(wanted_cell.bytes + offset, test->size, after & mask);
            if (old != wanted_old || memcmp(cell.bytes, wanted_cell.bytes, sizeof(cell.bytes)) != 0)
            {
                fprintf(stderr, "atomic case failed: size=%u op=%u order=%u sample=%u offset=%u old=%llu expected=%llu\n", test->size, test->operation,
                        test->order, sample, offset, (unsigned long long)old, (unsigned long long)wanted_old);
                return 1;
            }
        }
    }

    /* AND, OR and XOR of the constant 0x5a into each byte of a doubleword. */
    void (*const constant_updates[])(void *) = { atomic_constant_0, atomic_constant_1, atomic_constant_2 };
    for (unsigned operation = 0; operation < 3; operation++)
    {
        for (unsigned offset = 0; offset < 8; offset++)
        {
            storage_cell cell = { UINT64_C(0xa7b392cdfe019583) }, wanted = cell;
            unsigned char byte = wanted.bytes[offset];
            wanted.bytes[offset] = (unsigned char)(operation == 0 ? byte & 0x5a : operation == 1 ? byte | 0x5a : byte ^ 0x5a);
            constant_updates[operation](cell.bytes + offset);
            if (memcmp(cell.bytes, wanted.bytes, sizeof(cell.bytes)) != 0)
            {
                fprintf(stderr, "atomic constant update failed: op=%u offset=%u\n", operation, offset);
                return 1;
            }
        }
    }

    for (unsigned compare = 0; compare < 2; compare++)
    {
        concurrent_case concurrent = { 0 };
        if (!anvil_test_run_threads(4, compare ? increment_with_compare : increment, &concurrent))
            return 1;

        uint64_t total = 0;
        for (unsigned index = 0; index < 4; index++)
            total += concurrent.sums[index];

        if (concurrent.counter != 200000 || total != UINT64_C(200000) * 199999 / 2)
        {
            fprintf(stderr, "concurrent atomic increments lost updates or returned duplicate old values\n");
            return 1;
        }
    }

    field_case fields = { { 0 }, { 0 } };
    if (!anvil_test_run_threads(4, increment_fields, &fields))
        return 1;
    for (unsigned index = 0; index < 4; index++)
    {
        if (field_read(fields.bytes.bytes + index, 1) != (FIELD_INCREMENTS & UINT8_MAX) ||
            field_read(fields.halves.bytes + 2 * index, 2) != (FIELD_INCREMENTS & UINT16_MAX))
        {
            fprintf(stderr, "concurrent byte or halfword updates disturbed their neighbours\n");
            return 1;
        }
    }

    publication_case publication = { 0 };
    if (!anvil_test_run_threads(2, publish, &publication) || publication.failed)
    {
        fprintf(stderr, "release/acquire publication failed\n");
        return 1;
    }

    printf("%zu atomic cases, 400000 concurrent updates and 20000 release/acquire publications passed\n", sizeof(cases) / sizeof(cases[0]));
    return 0;
}
