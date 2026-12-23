/* Values at call boundaries on every target: integer arguments and results
 * the ABI hands over extended need no extension (the PowerPC ELF ABIs,
 * Darwin ARM64 to 32 bits; the others guarantee nothing), an argument still
 * in its register is not copied back into it for a call, a frame slot's
 * address live across calls is recomputed rather than kept in a register
 * the calls preserve (and leaves loops whose calls change no register),
 * accesses taking a frame slot as their base reach any displacement, an
 * extension a load already made shares the load's
 * register, a result an instruction leaves in a fixed register (x86
 * division) stays there, and an operand it reads from one (an x86 shift
 * count) is computed there. */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

static int failures;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "[FAIL] %s\n", (m)); failures++; } } while (0)

typedef enum { SHAPE_EXT_PARAM, SHAPE_EXT_RESULT, SHAPE_ARGS_BACK, SHAPE_LOAD_EXT, SHAPE_MOD, SHAPE_SHIFT, SHAPE_FRAME, SHAPE_FRAME_CALL_LOOP, SHAPE_FRAME_DIV_LOOP,
               SHAPE_FRAME_FAR } shape_t;

typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    const char *name;
    shape_t shape;
    /* The narrow and wide integer types of the shape (bits). */
    unsigned narrow, wide;
    const char *present[3];
    const char *absent[3];
    /* SHAPE_ARGS_BACK: the line before the first `call` does not hold
     * `copy_back`, a copy into the argument register.  SHAPE_SHIFT: no
     * register copy ends with `copy_back`. */
    const char *call;
    const char *copy_back;
    /* The loop shapes: the loop runs from the line starting with loop[0]
     * to the next one starting with loop[1]; `in_loop` is found inside it,
     * `before_loop` before it and not inside it. */
    const char *loop[2];
    const char *in_loop;
    const char *before_loop;
    /* SHAPE_FRAME_FAR: at least `at_least` lines hold `counted`, and no
     * PowerPC DS-form access (ld, std, lwa) has a displacement that is no
     * multiple of four. */
    const char *counted;
    unsigned at_least;
} boundary_case_t;

static anvil_type_t *int_type(anvil_ctx_t *ctx, unsigned bits)
{
    return bits == 8 ? anvil_type_i8(ctx) : bits == 16 ? anvil_type_i16(ctx) : bits == 32 ? anvil_type_i32(ctx) : anvil_type_i64(ctx);
}

static anvil_value_t *one_of(anvil_ctx_t *ctx, unsigned bits)
{
    return bits == 8 ? anvil_const_i8(ctx, 1) : bits == 16 ? anvil_const_i16(ctx, 1) : bits == 32 ? anvil_const_i32(ctx, 1) : anvil_const_i64(ctx, 1);
}

static anvil_module_t *build_module(anvil_ctx_t *ctx, const boundary_case_t *test)
{
    anvil_module_t *mod = anvil_module_create(ctx, "boundary");
    anvil_type_t *narrow = int_type(ctx, test->narrow), *wide = int_type(ctx, test->wide);
    anvil_type_t *one[] = { narrow };
    anvil_value_t *callee = anvil_module_add_extern(mod, "h", anvil_type_func(ctx, narrow, one, 1, false));
    anvil_func_t *fn = NULL;
    switch (test->shape) {
    case SHAPE_EXT_PARAM:
    case SHAPE_EXT_RESULT: {
        fn = anvil_func_create(mod, "f", anvil_type_func(ctx, wide, one, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *value = anvil_func_get_param(fn, 0);
        if (test->shape == SHAPE_EXT_RESULT) {
            anvil_value_t *args[] = { value };
            CHECK(anvil_build_call_checked(ctx, callee, args, 1, "r", &value), "call should build");
        }
        anvil_build_ret(ctx, anvil_build_sext(ctx, value, wide, "x"));
        break;
    }
    case SHAPE_ARGS_BACK: {
        anvil_type_t *two[] = { narrow, narrow };
        fn = anvil_func_create(mod, "f", anvil_type_func(ctx, narrow, two, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *args[] = { anvil_func_get_param(fn, 0) };
        anvil_value_t *first = NULL, *second = NULL;
        CHECK(anvil_build_call_checked(ctx, callee, args, 1, "first", &first) && anvil_build_call_checked(ctx, callee, args, 1, "second", &second),
              "calls should build");
        anvil_build_ret(ctx, anvil_build_add(ctx, second, anvil_func_get_param(fn, 1), "sum"));
        break;
    }
    case SHAPE_LOAD_EXT: {
        anvil_type_t *pointer[] = { anvil_type_ptr(ctx, narrow) };
        fn = anvil_func_create(mod, "f", anvil_type_func(ctx, wide, pointer, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *index[] = { anvil_const_i64(ctx, 3) };
        anvil_value_t *element = anvil_build_gep(ctx, narrow, anvil_func_get_param(fn, 0), index, 1, "element");
        anvil_build_ret(ctx, anvil_build_sext(ctx, anvil_build_load(ctx, narrow, element, "loaded"), wide, "x"));
        break;
    }
    case SHAPE_MOD: {
        anvil_type_t *two[] = { wide, wide };
        fn = anvil_func_create(mod, "f", anvil_type_func(ctx, wide, two, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *rem = anvil_build_smod(ctx, anvil_func_get_param(fn, 0), anvil_func_get_param(fn, 1), "rem");
        anvil_build_ret(ctx, anvil_build_add(ctx, rem, one_of(ctx, test->wide), "sum"));
        break;
    }
    case SHAPE_SHIFT: {
        anvil_type_t *two[] = { wide, wide };
        fn = anvil_func_create(mod, "f", anvil_type_func(ctx, wide, two, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *one_more = one_of(ctx, test->wide);
        anvil_value_t *count = anvil_build_add(ctx, anvil_func_get_param(fn, 1), one_more, "count");
        anvil_value_t *shifted = anvil_build_shl(ctx, anvil_func_get_param(fn, 0), count, "shifted");
        anvil_build_ret(ctx, anvil_build_xor(ctx, shifted, count, "mixed"));
        break;
    }
    case SHAPE_FRAME: {
        anvil_type_t *pointer[] = { anvil_type_ptr(ctx, narrow) };
        anvil_value_t *use = anvil_module_add_extern(mod, "use", anvil_type_func(ctx, anvil_type_void(ctx), pointer, 1, false));
        fn = anvil_func_create(mod, "f", anvil_type_func(ctx, narrow, one, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *slot = anvil_build_alloca(ctx, narrow, "slot");
        anvil_build_store(ctx, anvil_func_get_param(fn, 0), slot);
        anvil_value_t *args[] = { slot };
        CHECK(anvil_build_call_checked(ctx, use, args, 1, NULL, NULL) && anvil_build_call_checked(ctx, use, args, 1, NULL, NULL), "calls should build");
        anvil_build_ret(ctx, anvil_build_load(ctx, narrow, slot, "value"));
        break;
    }
    case SHAPE_FRAME_CALL_LOOP:
    case SHAPE_FRAME_DIV_LOOP: {
        /* A loop reading a frame slot's address with a call, or with a
         * division, in it. */
        anvil_type_t *pointer[] = { anvil_type_ptr(ctx, narrow) };
        anvil_type_t *params[] = { narrow, narrow, anvil_type_ptr(ctx, pointer[0]) };
        anvil_value_t *use = anvil_module_add_extern(mod, "use", anvil_type_func(ctx, anvil_type_void(ctx), pointer, 1, false));
        fn = anvil_func_create(mod, "f", anvil_type_func(ctx, narrow, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *entry = anvil_func_get_entry(fn), *loop = anvil_block_create(fn, "loop"), *exit = anvil_block_create(fn, "exit");
        anvil_set_insert_point(ctx, entry);
        anvil_value_t *slot = anvil_build_alloca(ctx, narrow, "slot");
        anvil_build_store(ctx, anvil_func_get_param(fn, 0), slot);
        anvil_build_br(ctx, loop);
        anvil_set_insert_point(ctx, loop);
        anvil_value_t *count = anvil_build_phi(ctx, narrow, "count"), *sum = anvil_build_phi(ctx, narrow, "sum");
        anvil_value_t *next_sum = sum;
        if (test->shape == SHAPE_FRAME_CALL_LOOP) {
            anvil_value_t *args[] = { slot };
            CHECK(anvil_build_call_checked(ctx, use, args, 1, NULL, NULL), "call should build");
        } else {
            anvil_memory_access_t observed = { .is_volatile = true };
            CHECK(anvil_build_store_ex(ctx, slot, anvil_func_get_param(fn, 2), &observed), "store should build");
            next_sum = anvil_build_add(ctx, sum, anvil_build_sdiv(ctx, count, anvil_func_get_param(fn, 1), "quotient"), "next_sum");
        }
        anvil_value_t *next = anvil_build_sub(ctx, count, one_of(ctx, test->narrow), "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, next, anvil_const_i32(ctx, 0), "more"), loop, exit);
        anvil_phi_add_incoming(count, anvil_func_get_param(fn, 0), entry);
        anvil_phi_add_incoming(count, next, loop);
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), entry);
        anvil_phi_add_incoming(sum, next_sum, loop);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, anvil_build_add(ctx, next_sum, anvil_build_load(ctx, narrow, slot, "value"), "result"));
        break;
    }
    case SHAPE_FRAME_FAR: {
        /* Accesses of every width to frame slots taken as their base: two
         * bytes into a small array (no multiple of four) and at both ends
         * of an array larger than any displacement. */
        anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx), *param[] = { i64 };
        fn = anvil_func_create(mod, "f", anvil_type_func(ctx, i64, param, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *big = anvil_build_alloca(ctx, anvil_type_array(ctx, i8, 70000), "big");
        anvil_value_t *small = anvil_build_alloca(ctx, anvil_type_array(ctx, i8, 16), "small");
        anvil_value_t *sum = anvil_const_i64(ctx, 0);
        anvil_memory_access_t observed = { .is_volatile = true };
        static const unsigned widths[] = { 8, 16, 32, 64 };
        for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); w++) {
            anvil_type_t *type = int_type(ctx, widths[w]);
            anvil_value_t *value = widths[w] == 64 ? anvil_func_get_param(fn, 0) : anvil_build_trunc(ctx, anvil_func_get_param(fn, 0), type, "part");
            anvil_value_t *bases[] = { small, big, big };
            int64_t offsets[] = { 2, 8 * (int64_t)w, 69960 + 8 * (int64_t)w };
            for (size_t b = 0; b < 3; b++) {
                anvil_value_t *index[] = { anvil_const_i64(ctx, offsets[b]) };
                anvil_value_t *start = anvil_build_bitcast(ctx, bases[b], anvil_type_ptr(ctx, i8), "start");
                anvil_value_t *byte = anvil_build_gep(ctx, i8, start, index, 1, "byte");
                anvil_value_t *address = anvil_build_bitcast(ctx, byte, anvil_type_ptr(ctx, type), "address");
                CHECK(anvil_build_store_ex(ctx, value, address, &observed), "store should build");
                anvil_value_t *loaded = anvil_build_load_ex(ctx, type, address, &observed, "loaded");
                sum = anvil_build_add(ctx, sum, widths[w] == 64 ? loaded : anvil_build_sext(ctx, loaded, i64, "wide"), "sum");
            }
        }
        anvil_build_ret(ctx, sum);
        break;
    }
    }
    return mod;
}

/* Whether the line before the first line starting with `start` holds
 * `holding`. */
static bool line_before_holds(const char *text, const char *start, const char *holding)
{
    const char *previous = NULL;
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        if (strncmp(line, start, strlen(start)) != 0) {
            previous = line;
            continue;
        }
        const char *found = previous ? strstr(previous, holding) : NULL;
        return found && found < line;
    }
    return false;
}

/* The first line starting with `start` at or after `from`, or NULL. */
static const char *line_starting(const char *from, const char *start)
{
    for (const char *line = from; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
        if (strncmp(line, start, strlen(start)) == 0)
            return line;
    return NULL;
}

/* Whether `needle` occurs inside the loop of `test`, and whether before it. */
static bool loop_holds(const char *text, const boundary_case_t *test, const char *needle, bool before)
{
    const char *head = line_starting(text, test->loop[0]);
    const char *end = head ? line_starting(strchr(head, '\n') ? strchr(head, '\n') + 1 : head, test->loop[1]) : NULL;
    const char *found = strstr(before ? text : head ? head : text, needle);
    return head && end && found && found < (before ? head : end);
}

static unsigned lines_holding(const char *text, const char *needle)
{
    unsigned count = 0;
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n') ? strchr(line, '\n') : line + strlen(line);
        const char *found = strstr(line, needle);
        count += found && found < end;
    }
    return count;
}

static bool ds_form_misaligned(const char *text)
{
    static const char *const ds_forms[] = { "\tld ", "\tstd ", "\tlwa " };
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        for (size_t form = 0; form < sizeof(ds_forms) / sizeof(ds_forms[0]); form++) {
            const char *comma = strncmp(line, ds_forms[form], strlen(ds_forms[form])) == 0 ? strchr(line, ',') : NULL;
            if (comma && strtoll(comma + 1, NULL, 10) % 4 != 0)
                return true;
        }
    }
    return false;
}

/* Whether some register-to-register move ends with `destination`. */
static bool copies_into(const char *text, const char *destination)
{
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n') ? strchr(line, '\n') : line + strlen(line);
        size_t length = strlen(destination);
        if (strncmp(line, "\tmov", 4) == 0 && strchr(line, ' ') && strchr(line, ' ')[1] == '%' && (size_t)(end - line) > length &&
            strncmp(end - length, destination, length) == 0)
            return true;
    }
    return false;
}

int main(void)
{
    static const boundary_case_t cases[] = {
        /* The PowerPC ELF ABIs extend integer arguments and results to the
         * register (ELF32 to the word), Darwin's ARM64 ABI narrow ones to 32
         * bits; the others promise nothing. */
        { ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "ppc64le param", SHAPE_EXT_PARAM, 32, 64, .present = { "blr" }, .absent = { "extsw" } },
        { ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "ppc64 param", SHAPE_EXT_PARAM, 32, 64, .present = { "blr" }, .absent = { "extsw" } },
        { ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "ppc64le result", SHAPE_EXT_RESULT, 32, 64, .present = { "\tbl h" }, .absent = { "extsw" } },
        { ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "ppc64 result", SHAPE_EXT_RESULT, 32, 64, .present = { "\tbl h" }, .absent = { "extsw" } },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "ppc32 param", SHAPE_EXT_PARAM, 16, 32, .present = { "blr" }, .absent = { "extsh" } },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "ppc32 result", SHAPE_EXT_RESULT, 16, 32, .present = { "\tbl h" }, .absent = { "extsh" } },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "arm64 param", SHAPE_EXT_PARAM, 32, 64, .present = { "sxtw x0, w0" } },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "arm64 result", SHAPE_EXT_RESULT, 32, 64, .present = { "sxtw x0, w0" } },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "arm64 narrow param", SHAPE_EXT_PARAM, 16, 32, .present = { "sxth w0, w0" } },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, "arm64 darwin param", SHAPE_EXT_PARAM, 16, 32, .present = { "ret" }, .absent = { "sxth" } },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, "arm64 darwin result", SHAPE_EXT_RESULT, 16, 32, .present = { "\tbl _h" }, .absent = { "sxth" } },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 param", SHAPE_EXT_PARAM, 32, 64, .present = { "movslq %edi, %rax" } },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 result", SHAPE_EXT_RESULT, 32, 64, .present = { "movslq %eax, %rax" } },
        { ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, "zarch param", SHAPE_EXT_PARAM, 32, 64, .present = { "LGFR" } },
        /* The argument kept for the second call is not copied back into its
         * register for the first. */
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 args", SHAPE_ARGS_BACK, 32, 32,
          .present = { "\tcall h" }, .call = "\tcall h", .copy_back = ", %edi" },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "arm64 args", SHAPE_ARGS_BACK, 32, 32,
          .present = { "\tbl h" }, .call = "\tbl h", .copy_back = "\tmov w0," },
        { ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "ppc64le args", SHAPE_ARGS_BACK, 32, 32,
          .present = { "\tbl h" }, .call = "\tbl h", .copy_back = "\tmr %r3," },
        { ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "ppc64 args", SHAPE_ARGS_BACK, 32, 32,
          .present = { "\tbl h" }, .call = "\tbl h", .copy_back = "\tmr %r3," },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "ppc32 args", SHAPE_ARGS_BACK, 32, 32,
          .present = { "\tbl h" }, .call = "\tbl h", .copy_back = "\tmr %r3," },
        /* The load extends into the result's register. */
        { ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "ppc64le load", SHAPE_LOAD_EXT, 32, 64,
          .present = { "\tlwa %r3, 12(%r3)" }, .absent = { "\tmr ", "extsw" } },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "arm64 load", SHAPE_LOAD_EXT, 32, 64,
          .present = { "\tldrsw x0, [x0, #12]" }, .absent = { "\tmov ", "sxtw" } },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 load", SHAPE_LOAD_EXT, 32, 64,
          .present = { "\tmovslq 12(%rdi), %rax" }, .absent = { "\tmovq %r" } },
        /* The remainder stays in the register the division leaves it in
         * (AH extended into EAX for x86-64's byte division, which then
         * computes at 32 bits). */
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 mod", SHAPE_MOD, 64, 64,
          .present = { "\tidivq", "(%rdx), %rax" }, .absent = { "\tmovq %rdx," } },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 byte mod", SHAPE_MOD, 8, 8, .present = { "\tidivb", "\tmovzbl %ah, %eax", "\taddl $1, %eax" },
          .absent = { "\tmovl %eax,", "\tmovb " } },
        { ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "i386 mod", SHAPE_MOD, 32, 32, .present = { "\tidivl", "(%edx), %eax" }, .absent = { "\tmovl %edx," } },
        /* The shift count is computed in CL's register. */
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 shift", SHAPE_SHIFT, 64, 64, .present = { "\tshlq %cl" }, .copy_back = ", %rcx" },
        { ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "i386 shift", SHAPE_SHIFT, 32, 32, .present = { "\tshll %cl" }, .copy_back = ", %ecx" },
        /* No register the calls preserve holds the slot's address; the
         * accesses take it in place. */
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 frame", SHAPE_FRAME, 32, 32,
          .present = { "\tleaq -", "\tmovl -" }, .absent = { "%rbx", "%r12" } },
        { ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "i386 frame", SHAPE_FRAME, 32, 32, .present = { "\tleal " }, .absent = { "%ebx", "%esi", "%edi" } },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "arm64 frame", SHAPE_FRAME, 32, 32,
          .present = { "\tsub x0, x29, #", "[x29, #-" }, .absent = { "x19", "x20" } },
        { ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "ppc64le frame", SHAPE_FRAME, 32, 32,
          .present = { "\taddi %r3, %r1, ", "\tstw %r3, " }, .absent = { "%r14", "%r31" } },
        { ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "ppc64 frame", SHAPE_FRAME, 32, 32,
          .present = { "\taddi %r3, %r1, ", "\tstw %r3, " }, .absent = { "%r14", "%r31" } },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "ppc32 frame", SHAPE_FRAME, 32, 32,
          .present = { "\taddi %r3, %r1, ", "\tlwz %r3, " }, .absent = { "%r14", "%r31" } },
        /* A slot's address in a loop with a call is recomputed in it where
         * calls change general registers, and leaves it on SystemZ, whose
         * calls change none.  A division changing registers it does not
         * define (i386's EDX:EAX) counts as a call to both passes alike;
         * x86-64's, which takes RDX:RAX as scratch, does not. */
        { ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, "zarch frame call loop", SHAPE_FRAME_CALL_LOOP, 32, 32, .loop = { "F#B1", "F#B" },
          .before_loop = ",160(,R11)" },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 frame call loop", SHAPE_FRAME_CALL_LOOP, 32, 32, .loop = { ".L.1f_loop", ".L" },
          .in_loop = "\tleaq -12(%rbp), %rdi" },
        { ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "i386 frame call loop", SHAPE_FRAME_CALL_LOOP, 32, 32, .loop = { ".L.1f_loop", ".L" }, .in_loop = "\tleal " },
        { ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "i386 frame div loop", SHAPE_FRAME_DIV_LOOP, 32, 32, .loop = { ".L.1f_loop", ".L" }, .in_loop = "\tleal " },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 frame div loop", SHAPE_FRAME_DIV_LOOP, 32, 32, .loop = { ".L.1f_loop", ".L" },
          .before_loop = "\tleaq " },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "arm64 frame call loop", SHAPE_FRAME_CALL_LOOP, 32, 32, .loop = { ".L.1f_loop", ".L" },
          .in_loop = "\tsub x0, x29, #" },
        { ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "ppc64le frame call loop", SHAPE_FRAME_CALL_LOOP, 32, 32, .loop = { ".L.1f_loop", ".L" },
          .in_loop = "\taddi %r3, %r1, " },
        { ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "ppc64 frame call loop", SHAPE_FRAME_CALL_LOOP, 32, 32, .loop = { ".L.1f_loop", ".L" },
          .in_loop = "\taddi %r3, %r1, " },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "ppc32 frame call loop", SHAPE_FRAME_CALL_LOOP, 32, 32, .loop = { ".L.1f_loop", ".L" },
          .in_loop = "\taddi %r3, %r1, " },
        /* Frame accesses beyond the displacement range go through x16 or
         * r0; a PowerPC DS-form one at no multiple of four through r0. */
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "arm64 frame far", SHAPE_FRAME_FAR, 64, 64,
          .present = { "\tstrb w0, [x16]", "\tstrh w0, [x16]", "\tstr x0, [x16]" }, .counted = ", [x16]", .at_least = 16 },
        { ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "ppc64 frame far", SHAPE_FRAME_FAR, 64, 64,
          .present = { "\tstbx %r3, %r1, %r0", "\tlwax ", "\tstdx %r3, %r1, %r0" }, .counted = ", %r1, %r0", .at_least = 11 },
        { ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "ppc64le frame far", SHAPE_FRAME_FAR, 64, 64,
          .present = { "\tstbx %r3, %r1, %r0", "\tlwax ", "\tstdx %r3, %r1, %r0" }, .counted = ", %r1, %r0", .at_least = 11 },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "ppc32 frame far", SHAPE_FRAME_FAR, 64, 64,
          .present = { "\tstbx %r4, %r1, %r0", "\tsthx %r4, %r1, %r0", "\tstwx %r3, %r1, %r0" }, .counted = ", %r1, %r0", .at_least = 10 },
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const boundary_case_t *test = &cases[c];
        anvil_ctx_t *ctx = anvil_ctx_create();
        CHECK(ctx && anvil_ctx_set_target(ctx, test->arch) == ANVIL_OK, "target should be available");
        if (!ctx)
            continue;
        if (test->abi != ANVIL_ABI_DEFAULT)
            CHECK(anvil_ctx_set_abi(ctx, test->abi) == ANVIL_OK, "ABI should be available");
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *mod = build_module(ctx, test);
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "boundary module should emit");
        bool ok = text != NULL;
        for (size_t p = 0; ok && p < 3 && test->present[p]; p++)
            ok = strstr(text, test->present[p]) != NULL;
        for (size_t a = 0; ok && a < 3 && test->absent[a]; a++)
            ok = strstr(text, test->absent[a]) == NULL;
        if (ok && test->call)
            ok = !line_before_holds(text, test->call, test->copy_back);
        if (ok && test->shape == SHAPE_SHIFT)
            ok = !copies_into(text, test->copy_back);
        if (ok && test->counted)
            ok = lines_holding(text, test->counted) >= test->at_least && !ds_form_misaligned(text);
        if (ok && test->in_loop)
            ok = loop_holds(text, test, test->in_loop, false) && !loop_holds(text, test, test->in_loop, true);
        if (ok && test->before_loop)
            ok = loop_holds(text, test, test->before_loop, true) && !loop_holds(text, test, test->before_loop, false);
        if (!ok) {
            fprintf(stderr, "[FAIL] %s:\n%s\n", test->name, text ? text : "(no output)");
            failures++;
        }
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
    if (failures) {
        fprintf(stderr, "%d call boundary check(s) failed\n", failures);
        return 1;
    }
    printf("call boundary regression checks passed (x86-64, i386, ARM64, PowerPC 32/64/64LE, z/Architecture)\n");
    return 0;
}
