/* The kernels anvil-bench-gen can build (one file each in this directory,
 * with ref/<name>.c the same algorithm in C and driver/<name>.c the
 * workload that runs either). */
#include "../kit.h"

bool bench_build_fib(bench_t *b);
bool bench_build_crc32(bench_t *b);
bool bench_build_sieve(bench_t *b);
bool bench_build_matmul(bench_t *b);
bool bench_build_strings(bench_t *b);
bool bench_build_qsort(bench_t *b);
bool bench_build_lexer(bench_t *b);
bool bench_build_hex(bench_t *b);
bool bench_build_bigprime(bench_t *b);
bool bench_build_cells(bench_t *b);
bool bench_build_rare(bench_t *b);
bool bench_build_decimal(bench_t *b);
bool bench_build_clamp(bench_t *b);
bool bench_build_saxpy(bench_t *b);
bool bench_build_dot8(bench_t *b);
bool bench_build_dot16(bench_t *b);
bool bench_build_tails(bench_t *b);
bool bench_build_lanes64(bench_t *b);
bool bench_build_blocks(bench_t *b);
bool bench_build_blocks_inline(bench_t *b);
bool bench_build_fpmix(bench_t *b);
bool bench_build_fpconst(bench_t *b);
bool bench_build_bits(bench_t *b);
bool bench_build_edges(bench_t *b);
bool bench_build_states(bench_t *b);
bool bench_build_threshold(bench_t *b);
bool bench_build_conditions(bench_t *b);
bool bench_build_widesum(bench_t *b);
bool bench_build_poly(bench_t *b);
bool bench_build_bytesum(bench_t *b);
bool bench_build_find(bench_t *b);
bool bench_build_forward(bench_t *b);
bool bench_build_product(bench_t *b);
bool bench_build_hinted(bench_t *b);
bool bench_build_convert(bench_t *b);
bool bench_build_widen(bench_t *b);
bool bench_build_narrow(bench_t *b);
bool bench_build_minmax(bench_t *b);
bool bench_build_stride2(bench_t *b);
bool bench_build_adjacent(bench_t *b);
bool bench_build_factors(bench_t *b);
bool bench_build_transpose(bench_t *b);
bool bench_build_countdown(bench_t *b);
bool bench_build_complex(bench_t *b);
bool bench_build_variadic(bench_t *b);
bool bench_build_byval(bench_t *b);
bool bench_build_structs(bench_t *b);
bool bench_build_idioms(bench_t *b);
bool bench_build_sort3(bench_t *b);
bool bench_build_scaled(bench_t *b);
bool bench_build_tables(bench_t *b);
bool bench_build_sides(bench_t *b);
bool bench_build_ranges(bench_t *b);
bool bench_build_words(bench_t *b);
bool bench_build_fpselect(bench_t *b);
bool bench_build_bitfield(bench_t *b);
bool bench_build_bytes(bench_t *b);
bool bench_build_pack(bench_t *b);
bool bench_build_sums(bench_t *b);

const bench_kernel_t bench_kernels[] = {
    {"fib", bench_build_fib},       {"crc32", bench_build_crc32},     {"sieve", bench_build_sieve},
    {"matmul", bench_build_matmul}, {"strings", bench_build_strings}, {"qsort", bench_build_qsort},
    {"lexer", bench_build_lexer},     {"hex", bench_build_hex},
    {"bigprime", bench_build_bigprime},     {"cells", bench_build_cells},     {"rare", bench_build_rare},
    {"decimal", bench_build_decimal},     {"clamp", bench_build_clamp},     {"saxpy", bench_build_saxpy},
    {"dot8", bench_build_dot8},           {"dot16", bench_build_dot16},     {"tails", bench_build_tails},
    {"fpmix", bench_build_fpmix},         {"fpconst", bench_build_fpconst}, {"bits", bench_build_bits},
    {"edges", bench_build_edges},         {"states", bench_build_states},   {"threshold", bench_build_threshold},
    {"conditions", bench_build_conditions}, {"blocks", bench_build_blocks}, {"complex", bench_build_complex},
    {"widesum", bench_build_widesum}, {"poly", bench_build_poly}, {"bytesum", bench_build_bytesum},
    {"find", bench_build_find}, {"forward", bench_build_forward}, {"product", bench_build_product},
    {"hinted", bench_build_hinted}, {"convert", bench_build_convert}, {"widen", bench_build_widen},
    {"narrow", bench_build_narrow}, {"minmax", bench_build_minmax}, {"stride2", bench_build_stride2},
    {"adjacent", bench_build_adjacent}, {"factors", bench_build_factors}, {"lanes64", bench_build_lanes64},
    {"transpose", bench_build_transpose}, {"countdown", bench_build_countdown}, {"variadic", bench_build_variadic},
    {"byval", bench_build_byval}, {"blocks_inline", bench_build_blocks_inline}, {"structs", bench_build_structs},
    {"idioms", bench_build_idioms}, {"sort3", bench_build_sort3}, {"ranges", bench_build_ranges},
    {"scaled", bench_build_scaled}, {"tables", bench_build_tables}, {"sides", bench_build_sides},
    {"words", bench_build_words}, {"fpselect", bench_build_fpselect},
    {"bitfield", bench_build_bitfield},   {"bytes", bench_build_bytes},     {"pack", bench_build_pack},
    {"sums", bench_build_sums},
};

const size_t bench_num_kernels = sizeof(bench_kernels) / sizeof(bench_kernels[0]);
