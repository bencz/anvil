/* Sign extensions from 8 to 16 bits kept as 16-bit values: of a register
 * and of a loaded byte. */
#include <stdint.h>
#include <stdio.h>

uint32_t from_register(uint32_t v)
{
    int x3 = (int8_t)v;
    return (uint32_t)(uint16_t)(int32_t)(int8_t)(x3 + 5) << 30;
}

uint32_t from_register_wide(uint32_t v)
{
    return (uint32_t)(uint16_t)(int16_t)(int8_t)(v * 7u + 3u) * 3u;
}

uint32_t from_memory(const int8_t *p)
{
    int16_t h = (int16_t)p[1];
    return (uint32_t)(uint16_t)h + 1u;
}

static uint32_t (*volatile register_call)(uint32_t) = from_register;
static uint32_t (*volatile wide_call)(uint32_t) = from_register_wide;
static uint32_t (*volatile memory_call)(const int8_t *) = from_memory;

int main(void)
{
    static const uint32_t inputs[] = {0u, 1u, 0x7au, 0x7bu, 0x7fu, 0x80u, 0xfbu, 0xffu, 0x12345680u, 0xfffffff0u};
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        int8_t bytes[2] = {0, (int8_t)inputs[i]};
        hash = (hash ^ register_call(inputs[i])) * 16777619u;
        hash = (hash ^ wide_call(inputs[i])) * 16777619u;
        hash = (hash ^ memory_call(bytes)) * 16777619u;
    }
    printf("%08x\n", hash);
    return 0;
}
