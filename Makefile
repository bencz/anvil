# ANVIL - Makefile
#
# Build the ANVIL library and examples

CC = gcc
AR = ar
CFLAGS = -Wall -Wextra -std=c11 -D_GNU_SOURCE -I./include -g -O2
DEPFLAGS = -MMD -MP
LDFLAGS = -L./lib
ARFLAGS = rcs

# Directories
SRC_DIR = src
BUILD_DIR = build
LIB_DIR = lib
INCLUDE_DIR = include
EXAMPLES_DIR = examples

# Library name
LIB_NAME = libanvil.a
LIB_PATH = $(LIB_DIR)/$(LIB_NAME)

# Host platform implementation (independent of the generated target).
HOST_PLATFORM ?= posix
ifeq ($(OS),Windows_NT)
HOST_PLATFORM = windows
endif

# Source files
CORE_SRCS = \
	$(SRC_DIR)/core/atomic.c \
	$(SRC_DIR)/core/context.c \
	$(SRC_DIR)/core/cpu_table.c \
	$(SRC_DIR)/core/types.c \
	$(SRC_DIR)/core/module.c \
	$(SRC_DIR)/core/function.c \
	$(SRC_DIR)/core/value.c \
	$(SRC_DIR)/core/builder.c \
	$(SRC_DIR)/core/strbuf.c \
	$(SRC_DIR)/core/backend.c \
	$(SRC_DIR)/core/ir_dump.c \
	$(SRC_DIR)/core/debug_info.c \
	$(SRC_DIR)/core/op_info.c \
	$(SRC_DIR)/core/verify.c

BACKEND_SRCS = \
	$(SRC_DIR)/backend/common/gnu_data.c \
	$(SRC_DIR)/backend/common/dwarf.c \
	$(SRC_DIR)/backend/common/asm_addend.c \
	$(SRC_DIR)/backend/common/abi_layout.c \
	$(SRC_DIR)/backend/common/aggregate_mir.c \
	$(SRC_DIR)/backend/common/decimal_mir.c \
	$(SRC_DIR)/backend/common/wide_mir.c \
	$(SRC_DIR)/backend/common/runtime_helpers.c \
	$(SRC_DIR)/backend/common/mir_cond.c \
	$(SRC_DIR)/backend/common/ir_lower_soft_float.c \
	$(SRC_DIR)/backend/common/mir_isel.c \
	$(SRC_DIR)/backend/common/branch_reach.c \
	$(SRC_DIR)/backend/common/switch_lower.c \
	$(SRC_DIR)/backend/common/narrow_mir.c \
	$(SRC_DIR)/backend/common/parallel_move.c \
	$(SRC_DIR)/backend/common/va_cursor.c \
	$(SRC_DIR)/backend/common/ir_lower.c \
	$(SRC_DIR)/backend/common/ir_lower_pair.c \
	$(SRC_DIR)/backend/common/ir_lower_bits.c \
	$(SRC_DIR)/backend/common/ir_lower_instr.c \
	$(SRC_DIR)/backend/common/mir_legal.c \
	$(SRC_DIR)/backend/common/lower_map.c \
	$(SRC_DIR)/backend/common/vector_isa.c \
	$(SRC_DIR)/backend/common/print_flags.c \
	$(SRC_DIR)/backend/common/rotate_mask.c \
	$(SRC_DIR)/backend/x86/x86_sse_isa.c \
	$(SRC_DIR)/backend/x86/x86_32_scalar.c \
	$(SRC_DIR)/backend/x86/x86_tuning.c \
	$(SRC_DIR)/backend/arm64/arm64_vector.c \
	$(SRC_DIR)/backend/ppc/ppc_vector.c \
	$(SRC_DIR)/backend/common/obj_format.c \
	$(SRC_DIR)/backend/x86/targets/x86_32.c \
	$(SRC_DIR)/backend/x86/targets/x86_64.c \
	$(SRC_DIR)/backend/x86/x86_32_helpers.c \
	$(SRC_DIR)/backend/x86/x86_32_lower.c \
	$(SRC_DIR)/backend/x86/x86_64_lower.c \
	$(SRC_DIR)/backend/x86/x86_32_legal.c \
	$(SRC_DIR)/backend/x86/x86_64_legal.c \
	$(SRC_DIR)/backend/x86/x86_32_codegen.c \
	$(SRC_DIR)/backend/x86/x86_64_codegen.c \
	$(SRC_DIR)/backend/x86/abi/x86_32_abi.c \
	$(SRC_DIR)/backend/x86/abi/x86_32_varargs.c \
	$(SRC_DIR)/backend/x86/abi/x86_64_abi.c \
	$(SRC_DIR)/backend/x86/abi/x86_64_varargs.c \
	$(SRC_DIR)/backend/x86/asm/gas32.c \
	$(SRC_DIR)/backend/x86/asm/gas32_sse2.c \
	$(SRC_DIR)/backend/x86/asm/gas32_x87.c \
	$(SRC_DIR)/backend/x86/asm/gas64.c \
	$(SRC_DIR)/backend/x86/asm/x86_gas.c \
	$(SRC_DIR)/backend/x86/asm/x86_sse_vector.c \
	$(SRC_DIR)/backend/systemz/systemz_target.c \
	$(SRC_DIR)/backend/systemz/systemz_lower.c \
	$(SRC_DIR)/backend/systemz/systemz_legal.c \
	$(SRC_DIR)/backend/systemz/systemz_isa.c \
	$(SRC_DIR)/backend/systemz/systemz_codegen.c \
	$(SRC_DIR)/backend/systemz/abi/mvs_arena_31.c \
	$(SRC_DIR)/backend/systemz/abi/mvs_arena_64.c \
	$(SRC_DIR)/backend/systemz/abi/mvs_os.c \
	$(SRC_DIR)/backend/systemz/abi/elf64.c \
	$(SRC_DIR)/backend/systemz/asm/atomic.c \
	$(SRC_DIR)/backend/systemz/asm/hlasm.c \
	$(SRC_DIR)/backend/systemz/asm/hlasm_data.c \
	$(SRC_DIR)/backend/systemz/asm/hlasm_decimal.c \
	$(SRC_DIR)/backend/systemz/asm/hlasm_names.c \
	$(SRC_DIR)/backend/systemz/asm/hlasm_dispatch.c \
	$(SRC_DIR)/backend/systemz/asm/gas.c \
	$(SRC_DIR)/backend/systemz/asm/statement.c \
	$(SRC_DIR)/backend/systemz/asm/vector.c \
	$(SRC_DIR)/backend/systemz/targets/s370.c \
	$(SRC_DIR)/backend/systemz/targets/s370_xa.c \
	$(SRC_DIR)/backend/systemz/targets/s390.c \
	$(SRC_DIR)/backend/systemz/targets/zarch.c \
	$(SRC_DIR)/backend/ppc/ppc_target.c \
	$(SRC_DIR)/backend/ppc/ppc_lower.c \
	$(SRC_DIR)/backend/ppc/ppc_decimal.c \
	$(SRC_DIR)/backend/ppc/ppc_legal.c \
	$(SRC_DIR)/backend/ppc/ppc_emit.c \
	$(SRC_DIR)/backend/ppc/ppc_codegen.c \
	$(SRC_DIR)/backend/ppc/abi/elf32.c \
	$(SRC_DIR)/backend/ppc/abi/elfv1.c \
	$(SRC_DIR)/backend/ppc/abi/elfv2.c \
	$(SRC_DIR)/backend/ppc/abi/elf64_args.c \
	$(SRC_DIR)/backend/ppc/abi/varargs.c \
	$(SRC_DIR)/backend/ppc/targets/ppc32.c \
	$(SRC_DIR)/backend/ppc/targets/ppc64.c \
	$(SRC_DIR)/backend/ppc/targets/ppc64le.c \
	$(SRC_DIR)/backend/arm64/arm64.c \
	$(SRC_DIR)/backend/arm64/arm64_helpers.c \
	$(SRC_DIR)/backend/arm64/abi/aapcs64.c \
	$(SRC_DIR)/backend/arm64/abi/linux.c \
	$(SRC_DIR)/backend/arm64/abi/darwin.c \
	$(SRC_DIR)/backend/arm64/arm64_mir.c \
	$(SRC_DIR)/backend/m68k/m68k_lower.c \
	$(SRC_DIR)/backend/m68k/m68k_legal.c \
	$(SRC_DIR)/backend/m68k/m68k_codegen.c \
	$(SRC_DIR)/backend/m68k/m68k_scalar.c \
	$(SRC_DIR)/backend/m68k/abi/sysv.c \
	$(SRC_DIR)/backend/m68k/asm/gas.c

ANALYSIS_SRCS = \
	$(SRC_DIR)/analysis/loops.c \
	$(SRC_DIR)/analysis/branch_prob.c \
	$(SRC_DIR)/analysis/dominance_frontier.c \
	$(SRC_DIR)/analysis/alias.c \
	$(SRC_DIR)/analysis/cfg.c \
	$(SRC_DIR)/analysis/def_use.c

OPT_SRCS = \
	$(SRC_DIR)/opt/call_order.c \
	$(SRC_DIR)/opt/call_effects.c \
	$(SRC_DIR)/opt/inline.c \
	$(SRC_DIR)/opt/unroll.c \
	$(SRC_DIR)/opt/vectorize.c \
	$(SRC_DIR)/opt/loop_vectorize.c \
	$(SRC_DIR)/opt/loop_strength.c \
	$(SRC_DIR)/opt/tail_recursion.c \
	$(SRC_DIR)/opt/runtime_unroll.c \
	$(SRC_DIR)/opt/closed_form.c \
	$(SRC_DIR)/opt/loop_idiom.c \
	$(SRC_DIR)/opt/loop_table.c \
	$(SRC_DIR)/opt/switch_table.c \
	$(SRC_DIR)/opt/codegen_prepare.c \
	$(SRC_DIR)/opt/mem_lower.c \
	$(SRC_DIR)/opt/decimal_lower.c \
	$(SRC_DIR)/opt/aggregate_registers.c \
	$(SRC_DIR)/opt/mem2reg.c \
	$(SRC_DIR)/opt/sroa.c \
	$(SRC_DIR)/opt/licm.c \
	$(SRC_DIR)/opt/loop_utils.c \
	$(SRC_DIR)/opt/sccp.c \
	$(SRC_DIR)/opt/value_facts.c \
	$(SRC_DIR)/opt/demanded_bits.c \
	$(SRC_DIR)/opt/known_bits.c \
	$(SRC_DIR)/opt/opt.c \
	$(SRC_DIR)/opt/const_fold.c \
	$(SRC_DIR)/opt/dce.c \
	$(SRC_DIR)/opt/simplify_cfg.c \
	$(SRC_DIR)/opt/strength_reduce.c \
	$(SRC_DIR)/opt/copy_prop.c \
	$(SRC_DIR)/opt/dead_store.c \
	$(SRC_DIR)/opt/load_elim.c \
	$(SRC_DIR)/opt/cse.c \
	$(SRC_DIR)/opt/ctx_opt.c \
	$(SRC_DIR)/opt/store_load_prop.c \
	$(SRC_DIR)/opt/use_index.c

MACHINE_SRCS = \
	$(SRC_DIR)/machine/parallel_copy.c \
	$(SRC_DIR)/machine/liveness.c \
	$(SRC_DIR)/machine/verify_alloc.c \
	$(SRC_DIR)/machine/machine_ir.c \
	$(SRC_DIR)/machine/mir_dump.c \
	$(SRC_DIR)/machine/regalloc.c \
	$(SRC_DIR)/machine/schedule.c

PLATFORM_SRCS = \
	$(SRC_DIR)/platform/$(HOST_PLATFORM)/registry.c \
	$(SRC_DIR)/platform/$(HOST_PLATFORM)/stream.c

ALL_SRCS = $(PLATFORM_SRCS) $(CORE_SRCS) $(BACKEND_SRCS) $(ANALYSIS_SRCS) $(OPT_SRCS) $(MACHINE_SRCS)

# SANITIZE=address,undefined (or another -fsanitize list) builds the library
# and the tests with Clang's sanitizers in a tree of their own (build/sanitize,
# lib/sanitize), so sanitizer objects never mix with the normal archive.
SANITIZE ?=
ifneq ($(SANITIZE),)
CC = clang
BUILD_DIR = build/sanitize
LIB_DIR = lib/sanitize
CFLAGS := $(filter-out -O2,$(CFLAGS)) -O1 -fno-omit-frame-pointer -fsanitize=$(SANITIZE)
LDFLAGS := -L./$(LIB_DIR) -fsanitize=$(SANITIZE)
endif

# LeakSanitizer is disabled because it cannot operate under the ptrace
# sandbox; leak conformance has its own Valgrind gate.
SANITIZER_ENV = ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

# Object files
OBJS = $(ALL_SRCS:$(SRC_DIR)/%.c=$(BUILD_DIR)/%.o)
DEPS = $(OBJS:.o=.d)

# Examples (all .c files in examples directory)
EXAMPLES = \
	$(BUILD_DIR)/examples/simple \
	$(BUILD_DIR)/examples/multiarch \
	$(BUILD_DIR)/examples/floating_point \
	$(BUILD_DIR)/examples/control_flow \
	$(BUILD_DIR)/examples/hello_world \
	$(BUILD_DIR)/examples/string_test \
	$(BUILD_DIR)/examples/array_test \
	$(BUILD_DIR)/examples/struct_test \
	$(BUILD_DIR)/examples/optimization_test \
	$(BUILD_DIR)/examples/memory_opt_test \
	$(BUILD_DIR)/examples/cse_test \
	$(BUILD_DIR)/examples/global_test \
	$(BUILD_DIR)/examples/cpu_model_test \
	$(BUILD_DIR)/examples/ir_dump_test

TESTS = \
	$(BUILD_DIR)/tests/global_memory_regression \
	$(BUILD_DIR)/tests/load_merge_regression \
	$(BUILD_DIR)/tests/dead_store_regression \
	$(BUILD_DIR)/tests/merge_sides_regression \
	$(BUILD_DIR)/tests/select_branchless_regression \
	$(BUILD_DIR)/tests/alias_class_regression \
	$(BUILD_DIR)/tests/memory_object_regression \
	$(BUILD_DIR)/tests/alignment_regression \
	$(BUILD_DIR)/tests/frame_realign_regression \
	$(BUILD_DIR)/tests/irreducible_loop_regression \
	$(BUILD_DIR)/tests/arithmetic_optimization_regression \
	$(BUILD_DIR)/tests/division_threshold_regression \
	$(BUILD_DIR)/tests/analysis_regression \
	$(BUILD_DIR)/tests/atomic_regression \
	$(BUILD_DIR)/tests/sibling_call_regression \
	$(BUILD_DIR)/tests/edge_redirect_regression \
	$(BUILD_DIR)/tests/tail_recursion_regression \
	$(BUILD_DIR)/tests/inline_regression \
	$(BUILD_DIR)/tests/debug_loc_regression \
	$(BUILD_DIR)/tests/debug_info_regression \
	$(BUILD_DIR)/tests/unroll_regression \
	$(BUILD_DIR)/tests/interval_split_regression \
	$(BUILD_DIR)/tests/vector_regression \
	$(BUILD_DIR)/tests/loop_vectorize_regression \
	$(BUILD_DIR)/tests/lane_ops_regression \
	$(BUILD_DIR)/tests/dot_product_regression \
	$(BUILD_DIR)/tests/masked_access_regression \
	$(BUILD_DIR)/tests/vector_width_regression \
	$(BUILD_DIR)/tests/x86_vex_regression \
	$(BUILD_DIR)/tests/x86_evex_regression \
	$(BUILD_DIR)/tests/partial_preservation_regression \
	$(BUILD_DIR)/tests/scalar_operation_regression \
	$(BUILD_DIR)/tests/bit_count_regression \
	$(BUILD_DIR)/tests/loop_preheader_regression \
	$(BUILD_DIR)/tests/no_wrap_regression \
	$(BUILD_DIR)/tests/value_range_regression \
	$(BUILD_DIR)/tests/count_loop_regression \
	$(BUILD_DIR)/tests/operand_fold_regression \
	$(BUILD_DIR)/tests/memory_update_regression \
	$(BUILD_DIR)/tests/partial_register_regression \
	$(BUILD_DIR)/tests/length_changing_prefix_regression \
	$(BUILD_DIR)/tests/branch_reach_regression \
	$(BUILD_DIR)/tests/condition_flags_regression \
	$(BUILD_DIR)/tests/schedule_regression \
	$(BUILD_DIR)/tests/fp_select_regression \
	$(BUILD_DIR)/tests/bit_idiom_regression \
	$(BUILD_DIR)/tests/abs_lowering_regression \
	$(BUILD_DIR)/tests/switch_lowering_regression \
	$(BUILD_DIR)/tests/branch_layout_regression \
	$(BUILD_DIR)/tests/frame_object_regression \
	$(BUILD_DIR)/tests/pair_lowering_regression \
	$(BUILD_DIR)/tests/mir_legal_regression \
	$(BUILD_DIR)/tests/printer_data_regression \
	$(BUILD_DIR)/tests/symbol_spelling_regression \
	$(BUILD_DIR)/tests/m68k_codegen_regression \
	$(BUILD_DIR)/tests/decimal_regression \
	$(BUILD_DIR)/tests/decimal_lower_regression \
	$(BUILD_DIR)/tests/mem_ops_regression \
	$(BUILD_DIR)/tests/loop_idiom_regression \
	$(BUILD_DIR)/tests/decimal_routine_regression \
	$(BUILD_DIR)/tests/arch_info_regression \
	$(BUILD_DIR)/tests/context_error_regression \
	$(BUILD_DIR)/tests/cpu_model_regression \
	$(BUILD_DIR)/tests/jump_threading_regression \
	$(BUILD_DIR)/tests/abi_plan_regression \
	$(BUILD_DIR)/tests/optimization_pipeline_regression \
	$(BUILD_DIR)/tests/call_effects_regression \
	$(BUILD_DIR)/tests/cse_table_regression \
	$(BUILD_DIR)/tests/core_arm64_regression \
	$(BUILD_DIR)/tests/ir_verifier_regression \
	$(BUILD_DIR)/tests/optimizer_regression \
	$(BUILD_DIR)/tests/machine_regalloc_regression \
	$(BUILD_DIR)/tests/arm64_mir_lowering_regression \
	$(BUILD_DIR)/tests/arm64_abi_regression \
	$(BUILD_DIR)/tests/x86_64_mir_lowering_regression \
	$(BUILD_DIR)/tests/x86_mir_lowering_regression \
	$(BUILD_DIR)/tests/ppc_mir_lowering_regression \
	$(BUILD_DIR)/tests/ppc_isa_forms_regression \
	$(BUILD_DIR)/tests/backend_dispatch_regression \
	$(BUILD_DIR)/tests/mainframe_mir_lowering_regression \
	$(BUILD_DIR)/tests/systemz_elf_regression \
	$(BUILD_DIR)/tests/mvs_os_linkage_regression \
	$(BUILD_DIR)/tests/systemz_xf_regression \
	$(BUILD_DIR)/tests/systemz_length_regression \
	$(BUILD_DIR)/tests/systemz_vector_regression \
	$(BUILD_DIR)/tests/fcmp_backend_regression \
	$(BUILD_DIR)/tests/isel_immediates_regression \
	$(BUILD_DIR)/tests/call_boundary_regression \
	$(BUILD_DIR)/tests/constant_materialization_regression \
	$(BUILD_DIR)/tests/narrow_int_regression \
	$(BUILD_DIR)/tests/csmith_regression \
	$(BUILD_DIR)/tests/reloc_model_regression \
	$(BUILD_DIR)/tests/variadic_aggregate_regression \
	$(BUILD_DIR)/tests/typed_gep_backend_regression \
	$(BUILD_DIR)/tests/struct_gep_global_regression \
	$(BUILD_DIR)/tests/block_name_regression \
	$(BUILD_DIR)/tests/call_reloc_core_regression \
	$(BUILD_DIR)/tests/smalltalk_lexer_regression \
	$(BUILD_DIR)/tests/smalltalk_ast_regression \
	$(BUILD_DIR)/tests/smalltalk_parser_regression \
	$(BUILD_DIR)/tests/smalltalk_value_regression \
	$(BUILD_DIR)/tests/smalltalk_selector_regression \
	$(BUILD_DIR)/tests/smalltalk_sema_regression \
	$(BUILD_DIR)/tests/smalltalk_source_bundle_regression \
	$(BUILD_DIR)/tests/smalltalk_class_graph_regression \
	$(BUILD_DIR)/tests/smalltalk_image_layout_regression \
	$(BUILD_DIR)/tests/smalltalk_image_regression \
	$(BUILD_DIR)/tests/smalltalk_examples_regression \
	$(BUILD_DIR)/tests/smalltalk_primitive_regression \
	$(BUILD_DIR)/tests/smalltalk_runtime_regression \
	$(BUILD_DIR)/tests/smalltalk_core_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_lookup_regression \
	$(BUILD_DIR)/tests/smalltalk_send_bridge_regression \
	$(BUILD_DIR)/tests/smalltalk_image_runtime_regression \
	$(BUILD_DIR)/tests/smalltalk_primitive_bridge_regression \
	$(BUILD_DIR)/tests/smalltalk_heap_regression \
	$(BUILD_DIR)/tests/smalltalk_heap_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_float_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_integer_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_integer_primitive_bridge_regression \
	$(BUILD_DIR)/tests/smalltalk_stream_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_stream_primitive_bridge_regression \
	$(BUILD_DIR)/tests/smalltalk_string_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_string_primitive_bridge_regression \
	$(BUILD_DIR)/tests/smalltalk_symbol_intern_regression \
	$(BUILD_DIR)/tests/smalltalk_control_regression \
	$(BUILD_DIR)/tests/smalltalk_control_bridge_regression \
	$(BUILD_DIR)/tests/smalltalk_control_gc_regression \
	$(BUILD_DIR)/tests/smalltalk_closure_bridge_regression \
	$(BUILD_DIR)/tests/smalltalk_block_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_exception_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_reflection_primitives_regression \
	$(BUILD_DIR)/tests/smalltalk_reflection_lower_regression \
	$(BUILD_DIR)/tests/smalltalk_exception_lower_regression \
	$(BUILD_DIR)/tests/smalltalk_dnu_lower_regression \
	$(BUILD_DIR)/tests/smalltalk_lower_regression \
	$(BUILD_DIR)/tests/smalltalk_image_emit_regression \
	$(BUILD_DIR)/tests/smalltalk_aot_compile_regression \
	$(BUILD_DIR)/tests/smalltalk_artifact_bundle_regression \
	$(BUILD_DIR)/tests/smalltalk_artifact_materialize_regression \
	$(BUILD_DIR)/tests/smalltalk_application_materialize_regression \
	$(BUILD_DIR)/tests/smalltalk_application_aot_regression \
	$(BUILD_DIR)/tests/smalltalk_aot_toolchain_regression \
	$(BUILD_DIR)/tests/smalltalk_application_samples_regression \
	$(BUILD_DIR)/tests/smalltalk_dispatch_regression

.PHONY: all clean lib examples tests bench-ir smalltalk-aotc smalltalk-aot-link \
	smalltalk-runtime smalltalk-app test-win64-abi test-fcmp-i1-runtime test-aggregate-abi test-mem-runtime \
	sanitize test-sanitize test-sanitize-mcc test-valgrind install examples-runtime test-examples \
	clean-examples-runtime examples-advanced test-examples-advanced \
	clean-examples-advanced cobcy test-cobcy test-cobcy-cross test-gdb

all: lib examples

# Benchmark kernels built with the ANVIL API (bench/ir/run.sh compares them
# with clang compiling the same algorithms in C).
BENCH_IR_SRCS = $(wildcard bench/ir/*.c bench/ir/kernels/*.c)
BENCH_IR_GEN = $(BUILD_DIR)/bench_ir/anvil-bench-gen

bench-ir: $(BENCH_IR_GEN)

$(BENCH_IR_GEN): $(BENCH_IR_SRCS) bench/ir/kit.h $(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(BENCH_IR_SRCS) -o $@ $(LDFLAGS) -lanvil -lm

lib: $(LIB_PATH)

$(LIB_PATH): $(OBJS) Makefile
	@mkdir -p $(LIB_DIR)
	$(RM) $@.tmp
	$(AR) $(ARFLAGS) $@.tmp $(OBJS)
	mv -f $@.tmp $@
	@echo "Built $(LIB_PATH)"

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

-include $(DEPS)

examples: lib $(EXAMPLES)

$(BUILD_DIR)/examples/%: $(EXAMPLES_DIR)/%.c $(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS) -lanvil
	@echo "Built $@"

tests: lib $(TESTS) $(BUILD_DIR)/tests/win64_abi_codegen $(BUILD_DIR)/tests/fcmp_i1_runtime_codegen \
		$(BUILD_DIR)/tests/aggregate_abi_codegen $(BUILD_DIR)/tests/decimal_runtime_codegen $(BUILD_DIR)/tests/mem_runtime_codegen \
		$(BENCH_IR_GEN)
	@for test in $(TESTS); do \
		echo "Running $$test"; \
		$$test || exit 1; \
	done
	@BUILD_DIR=$(BUILD_DIR) bash tests/run_win64_abi.sh
	@BUILD_DIR=$(BUILD_DIR) bash tests/run_fcmp_i1_runtime.sh
	@bash tests/run_aggregate_abi.sh $(BUILD_DIR)
	@bash tests/run_decimal_runtime.sh $(BUILD_DIR)
	@bash tests/run_mem_runtime.sh $(BUILD_DIR)
	@python3 tests/check_host_conditions.py
	@bash tests/run_bench_reloc.sh $(BENCH_IR_GEN)
	@rm -rf $(BUILD_DIR)/tests/dwarf && mkdir -p $(BUILD_DIR)/tests/dwarf && \
		$(BUILD_DIR)/tests/debug_info_regression --emit $(BUILD_DIR)/tests/dwarf && \
		sh tests/run_dwarf_verify.sh $(BUILD_DIR)/tests/dwarf debug_info_regression && rm -rf $(BUILD_DIR)/tests/dwarf

# The library and MCC under ASan and UBSan (lib/sanitize/libanvil.a and
# samples/mcc/mcc-sanitize); the regressions, and the MCC execution corpus at
# every level compiled by that MCC.
sanitize:
	$(MAKE) SANITIZE=address,undefined lib
	$(MAKE) -C samples/mcc SANITIZE=address,undefined

test-sanitize:
	$(SANITIZER_ENV) $(MAKE) SANITIZE=address,undefined tests

# The execution harness also links MCC's normal objects and archive (its unit checks).
test-sanitize-mcc: sanitize lib
	$(MAKE) -C samples/mcc
	$(SANITIZER_ENV) samples/mcc/tests/exec/run_exec_tests.sh --all-opts --mcc=samples/mcc/mcc-sanitize

test-valgrind: lib $(TESTS)
	@for test in $(TESTS); do \
		echo "Valgrind $$test"; \
		valgrind --quiet --leak-check=full --show-leak-kinds=definite,indirect \
			--errors-for-leak-kinds=definite,indirect --error-exitcode=1 \
			$$test || exit 1; \
	done

test-win64-abi: $(BUILD_DIR)/tests/win64_abi_codegen
	BUILD_DIR=$(BUILD_DIR) bash tests/run_win64_abi.sh

test-fcmp-i1-runtime: $(BUILD_DIR)/tests/fcmp_i1_runtime_codegen
	BUILD_DIR=$(BUILD_DIR) bash tests/run_fcmp_i1_runtime.sh

test-aggregate-abi: $(BUILD_DIR)/tests/aggregate_abi_codegen
	bash tests/run_aggregate_abi.sh $(BUILD_DIR)

# Source-level debugging of MCC -g code in gdb (tests/run_gdb.py): the host's
# target on the host, and i386 too on an x86-64 host; with SYSROOTS=DIR also
# the others of ARM64, PowerPC and Linux s390x under qemu-user, linked with the
# C library of DIR/<dir>/usr/<triple> (each entry arch:dir:triple).
GDB_QEMU_TARGETS = arm64:arm64:aarch64-linux-gnu ppc32:ppc32:powerpc-linux-gnu ppc64:ppc64:powerpc64-linux-gnu ppc64le:ppc64le:powerpc64le-linux-gnu \
                   s390x:zarch:s390x-linux-gnu

test-gdb: lib
	$(MAKE) -C samples/mcc
	python3 tests/run_gdb.py --mcc samples/mcc/mcc
	if bash -c '. tests/host_arch.sh && [ "$$host_arch" != x86 ] && host_runs x86' > /dev/null; then python3 tests/run_gdb.py --arch=x86 --mcc samples/mcc/mcc; fi
	$(if $(SYSROOTS),for target in $(GDB_QEMU_TARGETS); do \
		arch=$${target%%:*}; triple=$${target##*:}; dir=$${target#*:}; dir=$${dir%%:*}; \
		bash -c '. tests/host_arch.sh && host_runs "$$0"' $$arch > /dev/null && continue; \
		python3 tests/run_gdb.py --arch=$$arch --mcc samples/mcc/mcc --sysroot $(abspath $(SYSROOTS))/$$dir/usr/$$triple || exit 1; \
	done)

test-mem-runtime: $(BUILD_DIR)/tests/mem_runtime_codegen
	bash tests/run_mem_runtime.sh $(BUILD_DIR)

$(BUILD_DIR)/tests/mem_runtime_codegen: tests/mem_runtime_sizes.h

# The decimal run-time routines (runtime/anvil_decimal.c) against a reference.
$(BUILD_DIR)/tests/decimal_routine_regression: tests/decimal_routine_regression.c runtime/anvil_decimal.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tests/decimal_routine_regression.c runtime/anvil_decimal.c -o $@
	@echo "Built $@"

$(BUILD_DIR)/tests/%: tests/%.c tests/platform/$(HOST_PLATFORM)/host.c tests/platform/host.h tests/platform/host_target.h tests/asm_text.h tests/target_name.h $(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $< tests/platform/$(HOST_PLATFORM)/host.c -o $@ $(LDFLAGS) -lanvil
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_lexer_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/tests/lexer_test.c \
		samples/smalltalk/include/st_lexer.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/tests/lexer_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_ast_regression: \
		samples/smalltalk/src/frontend/ast.c samples/smalltalk/tests/ast_test.c \
		samples/smalltalk/include/st_ast.h samples/smalltalk/include/st_lexer.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/ast.c samples/smalltalk/tests/ast_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_parser_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/tests/parser_test.c \
		samples/smalltalk/include/st_lexer.h \
		samples/smalltalk/include/st_ast.h \
		samples/smalltalk/include/st_parser.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/tests/parser_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_value_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/tests/value_test.c \
		samples/smalltalk/include/st_value.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/tests/value_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_selector_regression: \
		samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/tests/selector_test.c \
		samples/smalltalk/include/st_selector.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/tests/selector_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_sema_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/tests/sema_test.c \
		samples/smalltalk/include/st_lexer.h \
		samples/smalltalk/include/st_ast.h \
		samples/smalltalk/include/st_parser.h \
		samples/smalltalk/include/st_sema.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/tests/sema_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_source_bundle_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/tests/source_bundle_test.c \
		samples/smalltalk/include/st_lexer.h \
		samples/smalltalk/include/st_ast.h \
		samples/smalltalk/include/st_parser.h \
		samples/smalltalk/include/st_source_bundle.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/tests/source_bundle_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_class_graph_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/tests/class_graph_test.c \
		samples/smalltalk/include/st_lexer.h \
		samples/smalltalk/include/st_ast.h \
		samples/smalltalk/include/st_parser.h \
		samples/smalltalk/include/st_sema.h \
		samples/smalltalk/include/st_class_graph.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/tests/class_graph_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_image_layout_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/tests/image_layout_test.c \
		samples/smalltalk/include/st_image_layout.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/tests/image_layout_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_image_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/tests/image_test.c \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_class_graph.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/tests/image_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_examples_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/tests/examples_test.c \
		samples/smalltalk/examples/hello/application.manifest \
		samples/smalltalk/examples/hello/HelloApplication.st \
		samples/smalltalk/examples/closures/application.manifest \
		samples/smalltalk/examples/closures/ClosuresApplication.st \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_class_graph.h \
		samples/smalltalk/include/st_sema.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/tests/examples_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_primitive_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/tests/primitive_test.c \
		samples/smalltalk/include/st_lexer.h \
		samples/smalltalk/include/st_ast.h \
		samples/smalltalk/include/st_parser.h \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_primitive.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/tests/primitive_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_runtime_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/tests/runtime_test.c \
		samples/smalltalk/include/st_value.h \
		samples/smalltalk/include/st_dispatch.h \
		samples/smalltalk/include/st_runtime.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/tests/runtime_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_core_primitives_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/tests/core_primitives_test.c \
		samples/smalltalk/include/st_value.h \
		samples/smalltalk/include/st_primitive.h \
		samples/smalltalk/include/st_core_primitives.h \
		samples/smalltalk/include/st_source_bundle.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/tests/core_primitives_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_lookup_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/tests/lookup_test.c \
		samples/smalltalk/include/st_value.h \
		samples/smalltalk/include/st_runtime.h \
		samples/smalltalk/include/st_lookup.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/tests/lookup_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_send_bridge_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/tests/send_bridge_test.c \
		samples/smalltalk/include/st_value.h \
		samples/smalltalk/include/st_runtime.h \
		samples/smalltalk/include/st_lookup.h \
		samples/smalltalk/include/st_send_bridge.h \
		samples/smalltalk/include/st_control.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/tests/send_bridge_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_image_runtime_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/tests/image_runtime_test.c \
		samples/smalltalk/include/st_image_runtime.h \
		samples/smalltalk/include/st_send_bridge.h \
		samples/smalltalk/include/st_heap.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/tests/image_runtime_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_primitive_bridge_regression: \
		samples/smalltalk/src/runtime/primitives/primitive_bridge.c \
		samples/smalltalk/tests/primitive_bridge_test.c \
		samples/smalltalk/include/st_primitive_bridge.h \
		samples/smalltalk/include/st_core_primitives.h \
		samples/smalltalk/include/st_dispatch.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/primitives/primitive_bridge.c \
		samples/smalltalk/tests/primitive_bridge_test.c \
		-o $@ $(LDFLAGS)
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_heap_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/tests/heap_test.c \
		samples/smalltalk/include/st_value.h \
		samples/smalltalk/include/st_runtime.h \
		samples/smalltalk/include/st_heap.h \
		samples/smalltalk/include/st_send_bridge.h \
		samples/smalltalk/include/st_control.h \
		samples/smalltalk/include/st_control_roots.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/tests/heap_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_heap_primitives_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/tests/heap_primitives_test.c \
		samples/smalltalk/include/st_heap_primitives.h \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_control_roots.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/tests/heap_primitives_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_float_primitives_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/tests/float_primitives_test.c \
		samples/smalltalk/include/st_float_primitives.h \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_control_roots.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/tests/float_primitives_test.c \
		-o $@ $(LDFLAGS) -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_integer_primitives_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/tests/integer_primitives_test.c \
		samples/smalltalk/tests/integer_differential_oracle.py \
		samples/smalltalk/src/runtime/primitives/float_primitives_internal.h \
		samples/smalltalk/include/st_integer_primitives.h \
		samples/smalltalk/include/st_float_primitives.h \
		samples/smalltalk/include/st_source_bundle.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/tests/integer_primitives_test.c \
		-o $@ $(LDFLAGS) -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_integer_primitive_bridge_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitive_bridge.c \
		samples/smalltalk/tests/integer_primitive_bridge_test.c \
		samples/smalltalk/src/runtime/primitives/float_primitives_internal.h \
		samples/smalltalk/include/st_integer_primitives.h \
		samples/smalltalk/include/st_send_bridge.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitive_bridge.c \
		samples/smalltalk/tests/integer_primitive_bridge_test.c \
		-o $@ $(LDFLAGS) -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_stream_primitives_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/tests/stream_primitives_test.c \
		samples/smalltalk/include/st_stream_primitives.h \
		samples/smalltalk/include/st_float_primitives.h \
		samples/smalltalk/include/st_heap_primitives.h \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_control_roots.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/tests/stream_primitives_test.c \
		-o $@ $(LDFLAGS) -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_stream_primitive_bridge_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitive_bridge.c \
		samples/smalltalk/tests/stream_primitive_bridge_test.c \
		samples/smalltalk/include/st_stream_primitive_bridge.h \
		samples/smalltalk/include/st_stream_primitives.h \
		samples/smalltalk/include/st_send_bridge.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitive_bridge.c \
		samples/smalltalk/tests/stream_primitive_bridge_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_string_primitives_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/tests/string_primitives_test.c \
		samples/smalltalk/include/st_string_primitives.h \
		samples/smalltalk/include/st_stream_primitives.h \
		samples/smalltalk/include/st_float_primitives.h \
		samples/smalltalk/include/st_heap_primitives.h \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_control_roots.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/tests/string_primitives_test.c \
		-o $@ $(LDFLAGS) -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_string_primitive_bridge_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitive_bridge.c \
		samples/smalltalk/tests/string_primitive_bridge_test.c \
		samples/smalltalk/include/st_string_primitive_bridge.h \
		samples/smalltalk/include/st_string_primitives.h \
		samples/smalltalk/include/st_send_bridge.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitive_bridge.c \
		samples/smalltalk/tests/string_primitive_bridge_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_symbol_intern_regression: \
		samples/smalltalk/src/frontend/lexer.c \
		samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/symbol_intern.c \
		samples/smalltalk/tests/symbol_intern_test.c \
		samples/smalltalk/include/st_symbol_intern.h \
		samples/smalltalk/include/st_image_runtime.h \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_string_primitives.h \
		samples/smalltalk/include/st_heap.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c \
		samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/symbol_intern.c \
		samples/smalltalk/tests/symbol_intern_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_control_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/tests/control_test.c \
		samples/smalltalk/include/st_control.h \
		samples/smalltalk/include/st_runtime.h \
		samples/smalltalk/include/st_dispatch.h \
		samples/smalltalk/include/st_value.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/tests/control_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_control_bridge_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/tests/control_bridge_test.c \
		samples/smalltalk/include/st_value.h \
		samples/smalltalk/include/st_runtime.h \
		samples/smalltalk/include/st_lookup.h \
		samples/smalltalk/include/st_send_bridge.h \
		samples/smalltalk/include/st_control.h \
		samples/smalltalk/include/st_control_bridge.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/tests/control_bridge_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_control_gc_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/tests/control_gc_test.c \
		samples/smalltalk/include/st_value.h \
		samples/smalltalk/include/st_runtime.h \
		samples/smalltalk/include/st_lookup.h \
		samples/smalltalk/include/st_send_bridge.h \
		samples/smalltalk/include/st_control.h \
		samples/smalltalk/include/st_control_roots.h \
		samples/smalltalk/include/st_heap.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/tests/control_gc_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_closure_bridge_regression: \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/tests/closure_bridge_test.c \
		samples/smalltalk/include/st_closure_bridge.h \
		samples/smalltalk/include/st_send_bridge.h \
		samples/smalltalk/include/st_heap.h \
		samples/smalltalk/include/st_control.h \
		samples/smalltalk/include/st_control_bridge.h \
		samples/smalltalk/include/st_control_roots.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/tests/closure_bridge_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_block_primitives_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/block_primitives.c \
		samples/smalltalk/src/runtime/primitives/block_primitive_bridge.c \
		samples/smalltalk/tests/block_primitives_test.c \
		samples/smalltalk/include/st_block_primitives.h \
		samples/smalltalk/include/st_block_primitive_bridge.h \
		samples/smalltalk/include/st_closure_bridge.h \
		samples/smalltalk/include/st_source_bundle.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/block_primitives.c \
		samples/smalltalk/src/runtime/primitives/block_primitive_bridge.c \
		samples/smalltalk/tests/block_primitives_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_exception_primitives_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/exception_primitives.c \
		samples/smalltalk/src/runtime/primitives/exception_primitive_bridge.c \
		samples/smalltalk/tests/exception_primitives_test.c \
		samples/smalltalk/include/st_exception_primitives.h \
		samples/smalltalk/include/st_exception_primitive_bridge.h \
		samples/smalltalk/include/st_closure_bridge.h \
		samples/smalltalk/include/st_control.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/exception_primitives.c \
		samples/smalltalk/src/runtime/primitives/exception_primitive_bridge.c \
		samples/smalltalk/tests/exception_primitives_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_reflection_primitives_regression: \
		samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitive_bridge.c \
		samples/smalltalk/tests/reflection_primitives_test.c \
		samples/smalltalk/include/st_heap_primitives.h \
		samples/smalltalk/include/st_reflection_primitives.h \
		samples/smalltalk/include/st_reflection_primitive_bridge.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitive_bridge.c \
		samples/smalltalk/tests/reflection_primitives_test.c \
		-o $@ $(LDFLAGS) -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_reflection_lower_regression: \
		samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h tests/platform/$(HOST_PLATFORM)/host.c \
		samples/smalltalk/src/frontend/lexer.c \
		samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c \
		samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/compiler/lower.c \
		samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
		samples/smalltalk/tests/reflection_lower_test.c \
		samples/smalltalk/tests/reflection_primitives_aot_harness.c \
		samples/smalltalk/include/st_reflection_primitives.h \
		samples/smalltalk/include/st_lower.h $(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c \
		samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c \
		samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c \
		samples/smalltalk/src/compiler/lower.c \
		samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
		samples/smalltalk/tests/reflection_lower_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LIB_PATH) $(LDFLAGS) -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_exception_lower_regression: \
		samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h tests/platform/$(HOST_PLATFORM)/host.c \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/compiler/lower.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/exception_primitives.c \
		samples/smalltalk/tests/exception_lower_test.c \
		samples/smalltalk/tests/exception_primitives_aot_harness.c \
		samples/smalltalk/include/st_exception_primitives.h \
		samples/smalltalk/include/st_lower.h $(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/compiler/lower.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/exception_primitives.c \
		samples/smalltalk/tests/exception_lower_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LDFLAGS) -lanvil -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_dnu_lower_regression: \
		samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h tests/platform/$(HOST_PLATFORM)/host.c \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/lower.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/tests/dnu_lower_test.c \
		samples/smalltalk/tests/dnu_test.c samples/smalltalk/src/runtime/dnu.c \
		samples/smalltalk/include/st_dnu.h samples/smalltalk/include/st_lower.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/lower.c \
		samples/smalltalk/src/runtime/value.c samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/heap.c samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/tests/dnu_lower_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LDFLAGS) -lanvil -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_lower_regression: tests/asm_text.h samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h \
		tests/platform/$(HOST_PLATFORM)/host.c \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/block_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitive_bridge.c \
		samples/smalltalk/src/runtime/primitives/float_primitives_internal.h \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/compiler/lower.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/primitives/primitive_bridge.c \
		samples/smalltalk/src/runtime/primitives/heap_primitive_bridge.c \
		samples/smalltalk/tests/lower_test.c \
		samples/smalltalk/include/st_lower.h \
		samples/smalltalk/include/st_class_graph.h \
		samples/smalltalk/include/st_selector.h \
		samples/smalltalk/include/st_primitive.h \
		samples/smalltalk/include/st_core_primitives.h \
		samples/smalltalk/include/st_heap_primitives.h \
		samples/smalltalk/include/st_stream_primitives.h \
		samples/smalltalk/include/st_string_primitives.h \
		samples/smalltalk/include/st_float_primitives.h \
		samples/smalltalk/include/st_float_primitive_bridge.h \
		samples/smalltalk/include/st_integer_primitives.h \
		samples/smalltalk/include/st_primitive_bridge.h \
		samples/smalltalk/include/st_heap_primitive_bridge.h \
		samples/smalltalk/include/st_send_bridge.h \
		samples/smalltalk/include/st_control.h \
		samples/smalltalk/include/st_control_roots.h \
		samples/smalltalk/include/st_control_bridge.h \
		samples/smalltalk/include/st_closure_bridge.h \
		samples/smalltalk/include/st_dispatch.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/block_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/compiler/lower.c \
		samples/smalltalk/tests/lower_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LDFLAGS) -lanvil -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_image_emit_regression: \
		samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h tests/platform/$(HOST_PLATFORM)/host.c \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/src/compiler/image_emit.c \
		samples/smalltalk/tests/image_emit_test.c \
		samples/smalltalk/include/st_source_bundle.h \
		samples/smalltalk/include/st_class_graph.h \
		samples/smalltalk/include/st_selector.h \
		samples/smalltalk/include/st_image_emit.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c \
		samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/src/compiler/image_emit.c \
		samples/smalltalk/tests/image_emit_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LDFLAGS) -lanvil
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_aot_compile_regression: \
		samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h tests/platform/$(HOST_PLATFORM)/host.c \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/block_primitives.c \
		samples/smalltalk/src/runtime/primitives/exception_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
		samples/smalltalk/src/runtime/primitives/fiber_catalog.c \
		samples/smalltalk/src/runtime/primitives/socket_catalog.c \
		samples/smalltalk/src/runtime/primitives/product_primitives.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/runtime/control/control_bridge.c \
		samples/smalltalk/src/runtime/primitives/primitive_bridge.c \
		samples/smalltalk/src/compiler/lower.c samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/src/compiler/image_emit.c \
		samples/smalltalk/src/compiler/aot_compile.c \
		samples/smalltalk/tests/aot_compile_test.c \
		samples/smalltalk/include/st_aot_compile.h \
		samples/smalltalk/include/st_lower.h \
		samples/smalltalk/include/st_image_emit.h \
		samples/smalltalk/include/st_control_roots.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/block_primitives.c \
		samples/smalltalk/src/runtime/primitives/exception_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
		samples/smalltalk/src/runtime/primitives/fiber_catalog.c \
		samples/smalltalk/src/runtime/primitives/socket_catalog.c \
		samples/smalltalk/src/runtime/primitives/product_primitives.c \
		samples/smalltalk/src/runtime/lookup.c \
		samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/compiler/lower.c samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/src/compiler/image_emit.c \
		samples/smalltalk/src/compiler/aot_compile.c \
		samples/smalltalk/tests/aot_compile_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LDFLAGS) -lanvil -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_artifact_bundle_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/compiler/lower.c samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/src/compiler/image_emit.c \
		samples/smalltalk/src/compiler/aot_compile.c \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/tests/artifact_bundle_test.c \
		samples/smalltalk/include/st_artifact_bundle.h \
		samples/smalltalk/include/st_aot_compile.h \
		samples/smalltalk/include/st_lower.h \
		samples/smalltalk/include/st_image_emit.h \
		samples/smalltalk/include/st_control_roots.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/compiler/lower.c samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/src/compiler/image_emit.c \
		samples/smalltalk/src/compiler/aot_compile.c \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/tests/artifact_bundle_test.c \
		-o $@ $(LDFLAGS) -lanvil -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_artifact_materialize_regression: \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/compiler/artifact_materialize.c \
		samples/smalltalk/tests/artifact_materialize_test.c \
		samples/smalltalk/include/st_artifact_bundle.h \
		samples/smalltalk/include/st_artifact_materialize.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/compiler/artifact_materialize.c \
		samples/smalltalk/tests/artifact_materialize_test.c \
		-o $@ $(LDFLAGS) -lanvil -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_application_materialize_regression: \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/compiler/artifact_materialize.c \
		samples/smalltalk/src/compiler/artifact_materialize_internal.h \
		samples/smalltalk/src/compiler/application_materialize.c \
		samples/smalltalk/tests/application_materialize_test.c \
		samples/smalltalk/include/st_artifact_bundle.h \
		samples/smalltalk/include/st_artifact_materialize.h \
		samples/smalltalk/include/st_application_aot.h \
		samples/smalltalk/include/st_application_materialize.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/compiler/artifact_materialize.c \
		samples/smalltalk/src/compiler/application_materialize.c \
		samples/smalltalk/tests/application_materialize_test.c \
		-o $@ $(LDFLAGS) -lanvil -pthread
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_application_aot_regression: \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/block_primitives.c \
		samples/smalltalk/src/runtime/primitives/exception_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
		samples/smalltalk/src/runtime/primitives/product_primitives.c samples/smalltalk/src/runtime/primitives/fiber_catalog.c samples/smalltalk/src/runtime/primitives/socket_catalog.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/compiler/lower.c samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/src/compiler/image_emit.c \
		samples/smalltalk/src/compiler/aot_compile.c \
		samples/smalltalk/src/compiler/application_launch.c \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/product/application_aot.c \
		samples/smalltalk/tests/application_aot_test.c \
		samples/smalltalk/include/st_application_aot.h \
		samples/smalltalk/include/st_application_launch.h \
		samples/smalltalk/include/st_product_primitives.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/frontend/lexer.c samples/smalltalk/src/frontend/ast.c \
		samples/smalltalk/src/frontend/parser.c samples/smalltalk/src/frontend/sema.c \
		samples/smalltalk/src/frontend/source_bundle.c \
		samples/smalltalk/src/frontend/class_graph.c samples/smalltalk/src/frontend/selector.c \
		samples/smalltalk/src/compiler/primitive.c samples/smalltalk/src/runtime/value.c \
		samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c samples/smalltalk/src/runtime/heap.c \
		samples/smalltalk/src/runtime/control/control.c \
		samples/smalltalk/src/runtime/control/control_roots.c \
		samples/smalltalk/src/runtime/primitives/core_primitives.c \
		samples/smalltalk/src/runtime/primitives/heap_primitives.c \
		samples/smalltalk/src/runtime/primitives/float_primitives.c \
		samples/smalltalk/src/runtime/primitives/integer_primitives.c \
		samples/smalltalk/src/runtime/primitives/stream_primitives.c \
		samples/smalltalk/src/runtime/primitives/string_primitives.c \
		samples/smalltalk/src/runtime/primitives/block_primitives.c \
		samples/smalltalk/src/runtime/primitives/exception_primitives.c \
		samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
		samples/smalltalk/src/runtime/primitives/product_primitives.c samples/smalltalk/src/runtime/primitives/fiber_catalog.c samples/smalltalk/src/runtime/primitives/socket_catalog.c \
		samples/smalltalk/src/runtime/lookup.c samples/smalltalk/src/runtime/send_bridge.c \
		samples/smalltalk/src/runtime/image_runtime.c \
		samples/smalltalk/src/runtime/closure_bridge.c \
		samples/smalltalk/src/compiler/lower.c samples/smalltalk/src/compiler/image_layout.c \
		samples/smalltalk/src/compiler/image_emit.c \
		samples/smalltalk/src/compiler/aot_compile.c \
		samples/smalltalk/src/compiler/application_launch.c \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/product/application_aot.c \
		samples/smalltalk/tests/application_aot_test.c \
		-o $@ $(LDFLAGS) -lanvil -pthread -lm
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_aot_toolchain_regression: \
		samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h tests/platform/$(HOST_PLATFORM)/host.c \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/product/aot_toolchain.c \
		samples/smalltalk/tests/aot_toolchain_test.c \
		samples/smalltalk/include/st_aot_toolchain.h \
		samples/smalltalk/include/st_artifact_bundle.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/product/aot_toolchain.c \
		samples/smalltalk/tests/aot_toolchain_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LDFLAGS) -lanvil
	@echo "Built $@"

$(BUILD_DIR)/tests/smalltalk_application_samples_regression: \
		samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h tests/platform/$(HOST_PLATFORM)/host.c \
		$(BUILD_DIR)/samples/smalltalk/st-aotc \
		$(BUILD_DIR)/samples/smalltalk/st-aot-link \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/product/aot_toolchain.c \
		samples/smalltalk/src/product/application_startup.c \
		samples/smalltalk/tests/hello_application_test.c \
		samples/smalltalk/examples/support/native_main.c \
		samples/smalltalk/examples/hello/HelloApplication.st \
		samples/smalltalk/examples/hello/application.manifest \
		samples/smalltalk/examples/closures/ClosuresApplication.st \
		samples/smalltalk/examples/closures/application.manifest \
		samples/smalltalk/examples/integers/IntegersApplication.st \
		samples/smalltalk/examples/integers/application.manifest \
		samples/smalltalk/include/st_aot_toolchain.h \
		samples/smalltalk/include/st_application_startup.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		-DST_AOTC_PATH=\"$(abspath $(BUILD_DIR)/samples/smalltalk/st-aotc)\" \
		-DST_AOT_LINK_PATH=\"$(abspath $(BUILD_DIR)/samples/smalltalk/st-aot-link)\" \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/product/aot_toolchain.c \
		samples/smalltalk/tests/hello_application_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LDFLAGS) -lanvil
	@echo "Built $@"

SMALLTALK_APPLICATION_COMPILER_SRCS = \
	samples/smalltalk/src/frontend/lexer.c \
	samples/smalltalk/src/frontend/ast.c \
	samples/smalltalk/src/frontend/parser.c \
	samples/smalltalk/src/frontend/sema.c \
	samples/smalltalk/src/frontend/source_bundle.c \
	samples/smalltalk/src/frontend/class_graph.c \
	samples/smalltalk/src/frontend/selector.c \
	samples/smalltalk/src/compiler/primitive.c \
	samples/smalltalk/src/runtime/value.c \
	samples/smalltalk/src/runtime/runtime.c samples/smalltalk/src/platform/$(HOST_PLATFORM)/runtime.c \
	samples/smalltalk/src/runtime/heap.c \
	samples/smalltalk/src/runtime/control/control.c \
	samples/smalltalk/src/runtime/control/control_roots.c \
	samples/smalltalk/src/runtime/primitives/core_primitives.c \
	samples/smalltalk/src/runtime/primitives/heap_primitives.c \
	samples/smalltalk/src/runtime/primitives/float_primitives.c \
	samples/smalltalk/src/runtime/primitives/integer_primitives.c \
	samples/smalltalk/src/runtime/primitives/stream_primitives.c \
	samples/smalltalk/src/runtime/primitives/string_primitives.c \
	samples/smalltalk/src/runtime/primitives/block_primitives.c \
	samples/smalltalk/src/runtime/primitives/exception_primitives.c \
	samples/smalltalk/src/runtime/primitives/reflection_primitives.c \
	samples/smalltalk/src/runtime/primitives/product_primitives.c samples/smalltalk/src/runtime/primitives/fiber_catalog.c samples/smalltalk/src/runtime/primitives/socket_catalog.c \
	samples/smalltalk/src/runtime/lookup.c \
	samples/smalltalk/src/runtime/send_bridge.c \
	samples/smalltalk/src/runtime/image_runtime.c \
	samples/smalltalk/src/runtime/closure_bridge.c \
	samples/smalltalk/src/compiler/lower.c \
	samples/smalltalk/src/compiler/image_layout.c \
	samples/smalltalk/src/compiler/image_emit.c \
	samples/smalltalk/src/compiler/aot_compile.c \
	samples/smalltalk/src/compiler/application_launch.c \
	samples/smalltalk/src/compiler/artifact_bundle.c \
	samples/smalltalk/src/compiler/artifact_materialize.c \
	samples/smalltalk/src/compiler/application_materialize.c \
	samples/smalltalk/src/product/application_aot.c

smalltalk-aotc: $(BUILD_DIR)/samples/smalltalk/st-aotc

$(BUILD_DIR)/samples/smalltalk/st-aotc: \
		$(SMALLTALK_APPLICATION_COMPILER_SRCS) \
		samples/smalltalk/tools/st_aotc.c \
		samples/smalltalk/include/st_application_aot.h \
		samples/smalltalk/include/st_application_materialize.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	CCACHE_DISABLE=1 $(CC) $(CFLAGS) -Isamples/smalltalk/include \
		$(SMALLTALK_APPLICATION_COMPILER_SRCS) \
		samples/smalltalk/tools/st_aotc.c \
		-o $@ $(LDFLAGS) -lanvil -pthread -lm
	@echo "Built $@"

SMALLTALK_PRODUCT_RUNTIME_SRCS = \
	$(wildcard samples/smalltalk/src/platform/$(HOST_PLATFORM)/*.c) \
	samples/smalltalk/src/compiler/primitive.c \
	$(wildcard samples/smalltalk/src/runtime/*.c) \
	$(wildcard samples/smalltalk/src/runtime/control/*.c) \
	$(wildcard samples/smalltalk/src/runtime/primitives/*.c) \
	samples/smalltalk/src/product/application_startup.c

SMALLTALK_PRODUCT_RUNTIME = \
	$(BUILD_DIR)/samples/smalltalk/smalltalk-runtime.o

smalltalk-runtime: $(SMALLTALK_PRODUCT_RUNTIME)

$(SMALLTALK_PRODUCT_RUNTIME): \
		$(SMALLTALK_PRODUCT_RUNTIME_SRCS) \
		$(wildcard samples/smalltalk/include/*.h)
	@mkdir -p $(dir $@)
	CCACHE_DISABLE=1 $(CC) $(CFLAGS) -Isamples/smalltalk/include -r \
		$(SMALLTALK_PRODUCT_RUNTIME_SRCS) -o $@
	@echo "Built $@"

smalltalk-aot-link: $(BUILD_DIR)/samples/smalltalk/st-aot-link

$(BUILD_DIR)/samples/smalltalk/st-aot-link: \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/product/aot_toolchain.c \
		samples/smalltalk/tools/st_aot_link.c \
		samples/smalltalk/include/st_aot_toolchain.h \
		samples/smalltalk/include/st_artifact_bundle.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	CCACHE_DISABLE=1 $(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/compiler/artifact_bundle.c \
		samples/smalltalk/src/product/aot_toolchain.c \
		samples/smalltalk/tools/st_aot_link.c \
		-o $@ $(LDFLAGS) -lanvil
	@echo "Built $@"

ST_IMAGE_DIR ?= samples/smalltalk/st-image
ST_APP_OUTPUT_DIR ?= $(BUILD_DIR)/smalltalk
ST_ENTRY_SELECTOR ?= run

smalltalk-app: smalltalk-aotc smalltalk-aot-link smalltalk-runtime
	@test -n "$(ST_APP_DIR)" || \
		{ echo "ST_APP_DIR is required" >&2; exit 64; }
	@test -n "$(ST_APP_NAME)" || \
		{ echo "ST_APP_NAME is required" >&2; exit 64; }
	@test -n "$(ST_ENTRY_CLASS)" || \
		{ echo "ST_ENTRY_CLASS is required" >&2; exit 64; }
	@mkdir -p "$(abspath $(ST_APP_OUTPUT_DIR))"
	$(BUILD_DIR)/samples/smalltalk/st-aotc \
		"$(abspath $(ST_IMAGE_DIR))" "$(abspath $(ST_APP_DIR))" \
		"$(ST_APP_NAME)" "$(ST_ENTRY_CLASS)" "$(ST_ENTRY_SELECTOR)" \
		"$(abspath $(ST_APP_OUTPUT_DIR))"
	@mkdir -p \
		"$(abspath $(ST_APP_OUTPUT_DIR))/$(ST_APP_NAME)/native" \
		"$(BUILD_DIR)/samples/smalltalk/apps/$(ST_APP_NAME)"
	CCACHE_DISABLE=1 $(CC) $(CFLAGS) -Isamples/smalltalk/include \
		'-DST_APPLICATION_LAUNCH_SYMBOL=st_app_$(ST_APP_NAME)_launch_descriptor' \
		-c samples/smalltalk/examples/support/native_main.c \
		-o "$(BUILD_DIR)/samples/smalltalk/apps/$(ST_APP_NAME)/native_main.o"
	$(BUILD_DIR)/samples/smalltalk/st-aot-link \
		"$(abspath $(ST_APP_OUTPUT_DIR))/$(ST_APP_NAME)/x86_64-sysv-gas-O2" \
		"$(abspath $(ST_APP_OUTPUT_DIR))/$(ST_APP_NAME)/native" \
		host "$(ST_APP_NAME)" \
		"$(abspath $(SMALLTALK_PRODUCT_RUNTIME))" \
		"$(abspath $(BUILD_DIR)/samples/smalltalk/apps/$(ST_APP_NAME)/native_main.o)"
	@echo "Executable: $(abspath $(ST_APP_OUTPUT_DIR))/$(ST_APP_NAME)/native/host/$(ST_APP_NAME)"

$(BUILD_DIR)/tests/smalltalk_dispatch_regression: \
		samples/smalltalk/tests/host_target.h tests/platform/host.h tests/platform/host_target.h tests/platform/$(HOST_PLATFORM)/host.c \
		samples/smalltalk/src/compiler/dispatch.c \
		samples/smalltalk/tests/dispatch_test.c \
		samples/smalltalk/include/st_dispatch.h \
		$(INCLUDE_DIR)/anvil/anvil.h \
		$(INCLUDE_DIR)/anvil/anvil_internal.h \
		$(LIB_PATH)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isamples/smalltalk/include \
		samples/smalltalk/src/compiler/dispatch.c \
		samples/smalltalk/tests/dispatch_test.c \
		tests/platform/$(HOST_PLATFORM)/host.c \
		-o $@ $(LDFLAGS) -lanvil
	@echo "Built $@"

# Runtime examples that generate assembly, assemble/link it, and execute it.
examples-runtime: lib
	$(MAKE) -C $(EXAMPLES_DIR)/basic_runtime

test-examples: examples-runtime
	$(MAKE) -C $(EXAMPLES_DIR)/basic_runtime test

clean-examples-runtime:
	$(MAKE) -C $(EXAMPLES_DIR)/basic_runtime clean

# Advanced examples (in subdirectories with their own Makefiles)
examples-advanced: lib
	@echo "Building fp_math_lib example..."
	$(MAKE) -C $(EXAMPLES_DIR)/fp_math_lib
	@echo "Building dynamic_array example..."
	$(MAKE) -C $(EXAMPLES_DIR)/dynamic_array
	@echo "Building base64_lib example..."
	$(MAKE) -C $(EXAMPLES_DIR)/base64_lib

test-examples-advanced: examples-advanced
	@echo "Testing fp_math_lib..."
	$(MAKE) -C $(EXAMPLES_DIR)/fp_math_lib test
	@echo "Testing dynamic_array..."
	$(MAKE) -C $(EXAMPLES_DIR)/dynamic_array test
	@echo "Testing base64_lib..."
	$(MAKE) -C $(EXAMPLES_DIR)/base64_lib test

clean-examples-advanced:
	$(MAKE) -C $(EXAMPLES_DIR)/fp_math_lib clean
	$(MAKE) -C $(EXAMPLES_DIR)/dynamic_array clean
	$(MAKE) -C $(EXAMPLES_DIR)/base64_lib clean

# The COBOL sample (samples/cobcy): the compiler and its run-time library,
# the execution corpus on the host, and on every other target.
cobcy: lib
	$(MAKE) -C samples/cobcy

test-cobcy: lib
	$(MAKE) -C samples/cobcy test

test-cobcy-cross: lib
	$(MAKE) -C samples/cobcy test-cross

clean:
	rm -rf $(BUILD_DIR) $(LIB_DIR)

install: lib
	@echo "Installing to /usr/local..."
	install -d /usr/local/include/anvil
	install -m 644 $(INCLUDE_DIR)/anvil/*.h /usr/local/include/anvil/
	install -d /usr/local/lib
	install -m 644 $(LIB_PATH) /usr/local/lib/

# Dependencies
$(BUILD_DIR)/core/context.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h
$(BUILD_DIR)/core/types.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h
$(BUILD_DIR)/core/module.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h $(INCLUDE_DIR)/anvil/anvil_opt.h
$(BUILD_DIR)/core/function.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h
$(BUILD_DIR)/core/value.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h
$(BUILD_DIR)/core/builder.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h
$(BUILD_DIR)/core/strbuf.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h
$(BUILD_DIR)/core/backend.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h
$(BUILD_DIR)/core/verify.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h
$(BUILD_DIR)/machine/machine_ir.o: $(INCLUDE_DIR)/anvil/anvil_machine.h src/machine/machine_internal.h
$(BUILD_DIR)/machine/regalloc.o: $(INCLUDE_DIR)/anvil/anvil_machine.h src/machine/machine_internal.h
$(BUILD_DIR)/backend/arm64/arm64_mir.o: $(INCLUDE_DIR)/anvil/anvil.h $(INCLUDE_DIR)/anvil/anvil_internal.h $(INCLUDE_DIR)/anvil/anvil_machine.h $(INCLUDE_DIR)/anvil/anvil_arm64_mir.h
