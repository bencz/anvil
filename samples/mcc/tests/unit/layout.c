#include "mcc.h"

#include <limits.h>
#include <stdint.h>

/* Internal lowering entry point: this unit specifically verifies the opaque
 * identified-record lifecycle that the public wrapper delegates to. */
anvil_type_t *codegen_type(mcc_codegen_t *cg, mcc_type_t *type);

static size_t align_up(size_t value, size_t align)
{
    return (value + align - 1) & ~(align - 1);
}

static int check_arch(mcc_arch_t mcc_arch, anvil_arch_t anvil_arch)
{
    int rc = 0;
    mcc_context_t *ctx = mcc_context_create();
    anvil_ctx_t *anvil = NULL;
#define CHECK(condition, code) do { if (!(condition)) { rc = (code); goto out; } } while (0)

    CHECK(ctx != NULL, 1);
    ctx->options.arch = mcc_arch;
    mcc_type_context_t *types = mcc_type_context_create(ctx);
    anvil = anvil_ctx_create_for_target(anvil_arch, NULL);
    CHECK(types && anvil, 2);
    const anvil_data_layout_t *layout = anvil_ctx_get_data_layout(anvil);
    CHECK(layout != NULL, 3);
    CHECK(types->arch == anvil_arch &&
          types->layout.pointer.size == layout->pointer.size &&
          types->layout.pointer.abi_align == layout->pointer.abi_align &&
          types->layout.i64.size == layout->i64.size &&
          types->layout.i64.abi_align == layout->i64.abi_align &&
          types->layout.f64.size == layout->f64.size &&
          types->layout.f64.abi_align == layout->f64.abi_align &&
          types->layout.aggregate_abi_align == layout->aggregate_abi_align,
          4);

    /* Probe { char, long long, double }: catches i386's four-byte i64/f64
     * ABI alignment versus PPC32/x86-64's natural eight-byte alignment. */
    mcc_type_t *probe_types[] = {
        mcc_type_char(types), mcc_type_llong(types), mcc_type_double(types)
    };
    anvil_type_t *anvil_fields[] = {
        anvil_type_i8(anvil), anvil_type_i64(anvil), anvil_type_f64(anvil)
    };
    anvil_type_t *anvil_probe = anvil_type_struct(
        anvil, NULL, anvil_fields, 3);
    CHECK(anvil_probe != NULL, 5);

    mcc_struct_field_t fields[3] = {0};
    for (size_t i = 0; i < 3; i++) {
        fields[i].type = probe_types[i];
        fields[i].next = i + 1 < 3 ? &fields[i + 1] : NULL;
        CHECK(probe_types[i]->size == anvil_type_size(anvil_fields[i]) &&
              probe_types[i]->align == anvil_type_align(anvil_fields[i]), 6);
    }
    mcc_type_t probe = {0};
    probe.kind = TYPE_STRUCT;
    CHECK(mcc_type_complete_struct(types, &probe, fields, 3, 0), 7);
    CHECK(probe.size == anvil_type_size(anvil_probe) &&
          probe.align == anvil_type_align(anvil_probe), 8);
    for (size_t i = 0; i < 3; i++) {
        CHECK(fields[i].offset ==
              anvil_type_struct_field_offset(anvil_probe, i), 9);
    }

    /* Arrays and nested offsets must compose without a host-size heuristic. */
    mcc_type_t *shorts = mcc_type_array(types, mcc_type_short(types), 3);
    anvil_type_t *anvil_shorts = anvil_type_array(
        anvil, anvil_type_i16(anvil), 3);
    CHECK(shorts && anvil_shorts &&
          shorts->size == anvil_type_size(anvil_shorts) &&
          shorts->align == anvil_type_align(anvil_shorts), 10);
    mcc_type_t *ptr = mcc_type_pointer(types, mcc_type_int(types));
    anvil_type_t *anvil_ptr = anvil_type_ptr(anvil, anvil_type_i32(anvil));
    CHECK(ptr && ptr->size == anvil_type_size(anvil_ptr) &&
          ptr->align == anvil_type_align(anvil_ptr), 11);

    mcc_struct_field_t nested_fields[3] = {0};
    nested_fields[0].type = mcc_type_char(types);
    nested_fields[1].type = shorts;
    nested_fields[2].type = ptr;
    nested_fields[0].next = &nested_fields[1];
    nested_fields[1].next = &nested_fields[2];
    anvil_type_t *anvil_nested_fields[] = {
        anvil_type_i8(anvil), anvil_shorts, anvil_ptr
    };
    anvil_type_t *anvil_nested = anvil_type_struct(
        anvil, NULL, anvil_nested_fields, 3);
    mcc_type_t nested = {0};
    nested.kind = TYPE_STRUCT;
    CHECK(anvil_nested &&
          mcc_type_complete_struct(types, &nested, nested_fields, 3, 0), 12);
    CHECK(nested.size == anvil_type_size(anvil_nested) &&
          nested.align == anvil_type_align(anvil_nested), 13);
    for (size_t i = 0; i < 3; i++) {
        CHECK(nested_fields[i].offset ==
              anvil_type_struct_field_offset(anvil_nested, i), 14);
    }

    /* Union { char bytes[9]; int word; }: max member size rounded to the
     * maximum member/aggregate ABI alignment, with all offsets exactly zero. */
    mcc_type_t *bytes = mcc_type_array(types, mcc_type_char(types), 9);
    mcc_struct_field_t union_fields[2] = {0};
    union_fields[0].type = bytes;
    union_fields[0].next = &union_fields[1];
    union_fields[1].type = mcc_type_int(types);
    mcc_type_t uni = {0};
    uni.kind = TYPE_UNION;
    CHECK(bytes && mcc_type_complete_union(types, &uni, union_fields, 2, 0), 15);
    size_t union_align = layout->aggregate_abi_align;
    if (layout->i8.abi_align > union_align) union_align = layout->i8.abi_align;
    if (layout->i32.abi_align > union_align) union_align = layout->i32.abi_align;
    CHECK(uni.align == union_align && uni.size == align_up(9, union_align) &&
          union_fields[0].offset == 0 && union_fields[1].offset == 0, 16);

    mcc_type_t *enumeration = mcc_type_enum(types, "E");
    CHECK(enumeration && enumeration->size == layout->i32.size &&
          enumeration->align == layout->i32.abi_align, 17);

    /* Lowering an incomplete recursive tag must cache only its identity, then
     * define the exact body when the same tag is completed later. */
    mcc_codegen_t cg = {0};
    cg.mcc_ctx = ctx;
    cg.types = types;
    cg.anvil_ctx = anvil;
    mcc_type_t *node = mcc_type_struct(types, "Node");
    CHECK(node != NULL, 18);
    anvil_type_t *opaque_node = codegen_type(&cg, node);
    CHECK(opaque_node && !node->anvil_body_lowered &&
          !node->anvil_lower_failed, 19);
    mcc_type_t *node_ptr = mcc_type_pointer(types, node);
    mcc_struct_field_t node_fields[2] = {0};
    node_fields[0].name = "next";
    node_fields[0].type = node_ptr;
    node_fields[0].next = &node_fields[1];
    node_fields[1].name = "value";
    node_fields[1].type = mcc_type_int(types);
    CHECK(node_ptr && mcc_type_complete_struct(types, node, node_fields, 2, 0), 20);
    anvil_type_t *complete_node = codegen_type(&cg, node);
    CHECK(complete_node == opaque_node && node->anvil_body_lowered &&
          !node->anvil_lowering && !node->anvil_lower_failed &&
          anvil_type_size(complete_node) == node->size &&
          anvil_type_align(complete_node) == node->align, 21);

    /* Overflow and unsupported-layout paths are fail-closed. */
    CHECK(mcc_type_array(types, mcc_type_llong(types), SIZE_MAX) == NULL &&
          mcc_has_errors(ctx), 22);
    mcc_type_t huge = {0};
    huge.kind = TYPE_ARRAY;
    huge.size = SIZE_MAX;
    huge.align = layout->i64.abi_align;
    mcc_struct_field_t huge_field = {0};
    huge_field.type = &huge;
    mcc_type_t overflowing = {0};
    overflowing.kind = TYPE_STRUCT;
    CHECK(!mcc_type_complete_struct(types, &overflowing, &huge_field, 1, 0) &&
          !overflowing.data.record.is_complete, 23);
    /* { char c; unsigned a : 4, b : 30; }: b does not fit after a in the
     * unsigned unit at byte 0 and starts at the next one (byte 4); under
     * #pragma pack(1) it starts right after a, at bit 12.  In Microsoft's
     * rules a starts a unit of its own after c (byte 4, or 1 under pack 1)
     * and b the next one.  Where the declared type is ignored (m68k), b
     * starts right after a, as under pack(1), and the record is aligned by
     * its char alone. */
    mcc_struct_field_t bits[3] = {0};
    bits[0].name = "c";
    bits[0].type = mcc_type_char(types);
    bits[0].next = &bits[1];
    bits[1].name = "a";
    bits[1].is_bitfield = true;
    bits[1].bitfield_width = 4;
    bits[1].type = mcc_type_bitfield(types, mcc_type_uint(types), 4);
    bits[1].next = &bits[2];
    bits[2].name = "b";
    bits[2].is_bitfield = true;
    bits[2].bitfield_width = 30;
    bits[2].type = mcc_type_bitfield(types, mcc_type_uint(types), 30);
    mcc_type_t bit_record = {0};
    bit_record.kind = TYPE_STRUCT;
    bool ms = types->ms_bitfields, ignored = types->bitfield_type_ignored;
    CHECK(mcc_type_complete_struct(types, &bit_record, bits, 3, 0) && bits[1].bit_offset == (ms ? 32u : 8u) &&
          bits[2].bit_offset == (ms ? 64u : ignored ? 12u : 32u) && bit_record.size == (ms ? 12u : ignored ? 6u : 8u) &&
          bit_record.align == (ignored ? 1u : 4u), 24);
    mcc_type_t packed_record = {0};
    packed_record.kind = TYPE_STRUCT;
    CHECK(mcc_type_complete_struct(types, &packed_record, bits, 3, 1) && bits[1].bit_offset == 8 && bits[2].bit_offset == (ms ? 40u : 12u) &&
          packed_record.size == (ms ? 9u : 6u) && packed_record.align == 1 && mcc_type_promote(types, bits[1].type) == mcc_type_int(types) &&
          mcc_type_promote(types, mcc_type_bitfield(types, mcc_type_uint(types), 32)) == mcc_type_uint(types), 27);
    /* { char a : 3; int : 0; char c; }: the zero-width field moves c to
     * the next boundary of an int (byte 4, byte 2 on m68k); it aligns the
     * record only where an unnamed bit-field does (Microsoft's rules,
     * AAPCS64) or where the declared type is ignored but for it. */
    mcc_struct_field_t zero[3] = {0};
    zero[0].name = "a";
    zero[0].is_bitfield = true;
    zero[0].bitfield_width = 3;
    zero[0].type = mcc_type_bitfield(types, mcc_type_char(types), 3);
    zero[0].next = &zero[1];
    zero[1].is_bitfield = true;
    zero[1].type = mcc_type_bitfield(types, mcc_type_int(types), 0);
    zero[1].next = &zero[2];
    zero[2].name = "c";
    zero[2].type = mcc_type_char(types);
    mcc_type_t zero_record = {0};
    zero_record.kind = TYPE_STRUCT;
    bool unnamed_aligns = types->ms_bitfields || types->unnamed_bitfields_align || ignored;
    size_t int_align = mcc_type_alignof(mcc_type_int(types)), llong_align = mcc_type_alignof(mcc_type_llong(types));
    CHECK(mcc_type_complete_struct(types, &zero_record, zero, 3, 0) && zero[2].offset == int_align &&
          zero_record.size == (unnamed_aligns ? align_up(int_align + 1, int_align) : int_align + 1) && zero_record.align == (unnamed_aligns ? int_align : 1u),
          28);
    /* union { int a : 3; long long : 0; char c; }: in Microsoft's rules
     * the zero-width field after a bit-field takes its type's size, in
     * AAPCS64 and on m68k it aligns the union. */
    mcc_type_t zero_union = {0};
    zero_union.kind = TYPE_UNION;
    zero[0].type = mcc_type_bitfield(types, mcc_type_int(types), 3);
    zero[1].type = mcc_type_bitfield(types, mcc_type_llong(types), 0);
    CHECK(mcc_type_complete_union(types, &zero_union, zero, 3, 0) &&
          zero_union.size == (types->ms_bitfields || types->unnamed_bitfields_align ? 8u : ignored ? llong_align : 4u), 29);
    if (ignored) {
        /* GCC's m68k: { char c; char : 0; char d; } is 4 bytes aligned to 2
         * (a zero-width field moves to EMPTY_FIELD_BOUNDARY whatever its type
         * and aligns the record); { short a : 16; char b; } is 4 aligned to
         * 2 (a whole short at a short's alignment is laid out as one). */
        mcc_struct_field_t empty[3] = {0};
        empty[0].name = "c";
        empty[0].type = mcc_type_char(types);
        empty[0].next = &empty[1];
        empty[1].is_bitfield = true;
        empty[1].type = mcc_type_bitfield(types, mcc_type_char(types), 0);
        empty[1].next = &empty[2];
        empty[2].name = "d";
        empty[2].type = mcc_type_char(types);
        mcc_type_t empty_record = {0};
        empty_record.kind = TYPE_STRUCT;
        CHECK(mcc_type_complete_struct(types, &empty_record, empty, 3, 0) && empty[2].offset == 2 && empty_record.size == 4 && empty_record.align == 2, 30);
        mcc_struct_field_t whole[2] = {0};
        whole[0].name = "a";
        whole[0].is_bitfield = true;
        whole[0].bitfield_width = 16;
        whole[0].type = mcc_type_bitfield(types, mcc_type_short(types), 16);
        whole[0].next = &whole[1];
        whole[1].name = "b";
        whole[1].type = mcc_type_char(types);
        mcc_type_t whole_record = {0};
        whole_record.kind = TYPE_STRUCT;
        CHECK(mcc_type_complete_struct(types, &whole_record, whole, 2, 0) && whole[1].offset == 2 && whole_record.size == 4 && whole_record.align == 2, 31);
    }
    CHECK(mcc_type_array(types, mcc_type_void(types), 4) == NULL, 25);
    mcc_struct_field_t void_field = {0};
    void_field.type = mcc_type_void(types);
    mcc_type_t void_record = {0};
    void_record.kind = TYPE_STRUCT;
    CHECK(!mcc_type_complete_struct(types, &void_record, &void_field, 1, 0), 26);

out:
    anvil_ctx_destroy(anvil);
    mcc_context_destroy(ctx);
    return rc;
#undef CHECK
}

int main(void)
{
    int rc = check_arch(MCC_ARCH_X86, ANVIL_ARCH_X86);
    if (rc) return 100 + rc;
    rc = check_arch(MCC_ARCH_PPC32, ANVIL_ARCH_PPC32);
    if (rc) return 200 + rc;
    rc = check_arch(MCC_ARCH_X86_64, ANVIL_ARCH_X86_64);
    if (rc) return 300 + rc;
    rc = check_arch(MCC_ARCH_X86_64_WINDOWS, ANVIL_ARCH_X86_64);
    if (rc) return 500 + rc;
    rc = check_arch(MCC_ARCH_ARM64, ANVIL_ARCH_ARM64);
    if (rc) return 600 + rc;
    rc = check_arch(MCC_ARCH_M68K, ANVIL_ARCH_M68K);
    if (rc) return 700 + rc;

    mcc_context_t *unset = mcc_context_create();
    if (!unset) return 401;
    if (mcc_type_context_create(unset) != NULL || !mcc_has_errors(unset)) {
        mcc_context_destroy(unset);
        return 402;
    }
    mcc_context_destroy(unset);
    puts("MCC target DataLayout tests passed");
    return 0;
}
