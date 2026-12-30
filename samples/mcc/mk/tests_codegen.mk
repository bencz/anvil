# MCC - Micro C Compiler
# Test Rules - Code Generation Tests
#
# This file contains targets for running code generation tests.
# Tests are organized to run through ALL test directories.

# The C compiler's flags that link MCC's code for its default target
# (tests/host_arch.sh, mcc_link_flags); expanded when a recipe runs, after
# MCC is built.
MCC_HOST_LINK_FLAGS = $(shell bash -c '. ../../tests/host_arch.sh && mcc_link_flags ./$(TARGET) ""')

# Output directory for generated assembly
TEST_OUTPUT_DIR = tests/output

# ============================================================
# Helper function to run codegen tests on a directory
# Usage: $(call run_codegen_tests,directory,standard,label)
# ============================================================

define run_codegen_tests
	@echo "=== $(3) Code Generation Tests ($(1)) ==="
	@passed=0; failed=0; \
	for f in $(1)/*.c; do \
		if [ -f "$$f" ]; then \
			base=$$(basename "$$f" .c); \
			printf "  %-50s " "$$f"; \
			if ./$(TARGET) -std=$(2) -I includes -o $(TEST_OUTPUT_DIR)/$$base.s "$$f" 2>/dev/null; then \
				echo "OK"; passed=$$((passed+1)); \
			else \
				echo "FAILED"; failed=$$((failed+1)); \
			fi; \
		fi; \
	done; \
	echo "  $(3): $$passed passed, $$failed failed"; \
	echo ""; \
	test "$$failed" -eq 0
endef

# ============================================================
# Setup
# ============================================================

# Create output directory
$(TEST_OUTPUT_DIR):
	mkdir -p $(TEST_OUTPUT_DIR)

# ============================================================
# Individual Code Generation Test Targets
# ============================================================

# C89 codegen tests
test-codegen-c89: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_codegen_tests,$(TESTDIR)/c89,c89,C89)

# C99 codegen tests
test-codegen-c99: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_codegen_tests,$(TESTDIR)/c99,c99,C99)

# C11 codegen tests
test-codegen-c11: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_codegen_tests,$(TESTDIR)/c11,c11,C11)

# C23 codegen tests
test-codegen-c23: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_codegen_tests,$(TESTDIR)/c23,c23,C23)

# GNU extension codegen tests
test-codegen-gnu: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_codegen_tests,$(TESTDIR)/gnu,gnu99,GNU)

# Legacy codegen tests (tests/*.c)
test-codegen-legacy: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_codegen_tests,$(TESTDIR),c99,Legacy)

# ============================================================
# Combined Code Generation Test Targets
# ============================================================

# Run all codegen tests (all directories)
test-codegen: $(TARGET) | $(TEST_OUTPUT_DIR)
	@echo "=========================================="
	@echo "Running ALL Code Generation Tests"
	@echo "=========================================="
	@echo ""
	$(call run_codegen_tests,$(TESTDIR)/c89,c89,C89)
	$(call run_codegen_tests,$(TESTDIR)/c99,c99,C99)
	$(call run_codegen_tests,$(TESTDIR)/c11,c11,C11)
	$(call run_codegen_tests,$(TESTDIR)/c23,c23,C23)
	$(call run_codegen_tests,$(TESTDIR)/gnu,gnu99,GNU)
	$(call run_codegen_tests,$(TESTDIR),c99,Legacy)
	@./$(TARGET) -O2 -std=c11 -I includes -dump-ir -o $(TEST_OUTPUT_DIR)/alias_classes.s $(TESTDIR)/exec/alias_classes_c11.c > /dev/null
	@grep -q 'class(int32)' $(TEST_OUTPUT_DIR)/alias_classes.s.ir
	@./$(TARGET) -O2 -std=c11 -fno-strict-aliasing -I includes -dump-ir -o $(TEST_OUTPUT_DIR)/alias_classes.s \
		$(TESTDIR)/exec/alias_classes_c11.c > /dev/null
	@! grep -q 'class(' $(TEST_OUTPUT_DIR)/alias_classes.s.ir
	@./$(TARGET) -O2 -std=c11 -fno-strict-aliasing -I includes -o $(TEST_OUTPUT_DIR)/no_strict_aliasing.s $(TESTDIR)/aliasing/no_strict_aliasing.c
	@$(CC) $(MCC_HOST_LINK_FLAGS) -o $(TEST_OUTPUT_DIR)/no_strict_aliasing $(TEST_OUTPUT_DIR)/no_strict_aliasing.s
	@test "$$($(TEST_OUTPUT_DIR)/no_strict_aliasing)" = 0
	@echo "Alias classes: C's effective types, none under -fno-strict-aliasing"
	@printf "  %-50s " "FP environment flags"
	@for flags in "0" "1 -frounding-math" "1 -ffp-model=strict" "0 -frounding-math -fno-rounding-math" "0 -ffp-model=strict -ffp-model=precise"; do \
		set -- $$flags; kept=$$1; shift; \
		./$(TARGET) -arch=x86_64 -std=c99 -O2 "$$@" -o $(TEST_OUTPUT_DIR)/fp_environment_flags.s $(TESTDIR)/fp_environment_flags.c || exit 1; \
		if grep -q mulsd $(TEST_OUTPUT_DIR)/fp_environment_flags.s; then found=1; else found=0; fi; \
		if [ "$$found" != "$$kept" ]; then echo "FAILED ($$*)"; exit 1; fi; \
	done; echo "OK"
	@printf "  %-50s " "FENV_ACCESS pragma reach"
	@./$(TARGET) -arch=x86_64 -std=c99 -O2 -o $(TEST_OUTPUT_DIR)/fenv_access_pragma.s $(TESTDIR)/fenv_access_pragma.c || exit 1; \
	count=$$(grep -c mulsd $(TEST_OUTPUT_DIR)/fenv_access_pragma.s); \
	if [ "$$count" != 2 ]; then echo "FAILED ($$count products kept, 2 expected)"; exit 1; fi; echo "OK"
	@echo "=========================================="
	@echo "Code generation tests complete."
	@echo "=========================================="

# -g changes no instruction, and llvm-dwarfdump verifies its debug information (tests/run_debug_info_tests.sh)
test-debug-info: $(TARGET) | $(TEST_OUTPUT_DIR)
	@echo "=== Debug Information Tests ==="
	@sh $(TESTDIR)/run_debug_info_tests.sh ./$(TARGET) $(TEST_OUTPUT_DIR)/debug_info

# The memory routines under -fno-builtin (tests/run_builtin_tests.sh)
test-builtins: $(TARGET) | $(TEST_OUTPUT_DIR)
	@echo "=== Memory Builtin Tests ==="
	@sh $(TESTDIR)/run_builtin_tests.sh ./$(TARGET) $(TEST_OUTPUT_DIR)/builtins

# Basic codegen tests (alias for backward compatibility)
test-codegen-basic: test-codegen-c89

# ============================================================
# Multi-File Compilation Tests
# ============================================================

test-codegen-multifile: $(TARGET) | $(TEST_OUTPUT_DIR)
	@echo "=== Multi-File Compilation Tests ==="
	@printf "  %-50s " "tests/multi_file/"
	@if ./$(TARGET) -std=c99 -I includes -o $(TEST_OUTPUT_DIR)/multi_file.s \
		$(TESTDIR)/multi_file/main_test.c \
		$(TESTDIR)/multi_file/math_funcs.c \
		$(TESTDIR)/multi_file/utils.c 2>/dev/null; then \
		echo "OK"; \
	else \
		echo "FAILED"; exit 1; \
	fi
	@# One translation unit per file, linked and run: main_test.c's
	@# `extern int weights[];` stays incomplete in its own unit.
	@printf "  %-50s " "tests/multi_file/ (separately, linked, run)"
	@for f in main_test math_funcs utils; do \
		./$(TARGET) -std=c99 -I includes -o $(TEST_OUTPUT_DIR)/multi_file_$$f.s $(TESTDIR)/multi_file/$$f.c 2>/dev/null || { echo "FAILED ($$f)"; exit 1; }; \
	done; \
	gcc $(MCC_HOST_LINK_FLAGS) $(TEST_OUTPUT_DIR)/multi_file_main_test.s $(TEST_OUTPUT_DIR)/multi_file_math_funcs.s $(TEST_OUTPUT_DIR)/multi_file_utils.s \
		-o $(TEST_OUTPUT_DIR)/multi_file 2>/dev/null || { echo "LINK FAILED"; exit 1; }; \
	$(TEST_OUTPUT_DIR)/multi_file; status=$$?; \
	if [ $$status -eq 170 ]; then echo "OK"; else echo "WRONG EXIT STATUS: $$status"; exit 1; fi
	@sh $(TESTDIR)/run_multi_file_linkage.sh ./$(TARGET) $(TEST_OUTPUT_DIR)/multi_file_linkage
	@echo ""

# ============================================================
# Architecture-Specific Code Generation Tests
# ============================================================

# Helper for architecture-specific tests
define run_arch_codegen_tests
	@echo "=== $(2) Code Generation Tests ==="
	@passed=0; failed=0; \
	for f in $(TESTDIR)/c89/*.c $(TESTDIR)/c99/*.c $(TESTDIR)/*.c; do \
		if [ -f "$$f" ]; then \
			base=$$(basename "$$f" .c); \
			dir=$$(dirname "$$f" | sed 's|.*/||'); \
			printf "  %-50s " "$$f"; \
			if ./$(TARGET) -arch=$(1) -std=c99 -I includes -o $(TEST_OUTPUT_DIR)/$$base.$(1).s "$$f" 2>/dev/null; then \
				echo "OK"; passed=$$((passed+1)); \
			else \
				echo "FAILED"; failed=$$((failed+1)); \
			fi; \
		fi; \
	done; \
	echo "  $(2): $$passed passed, $$failed failed"; \
	echo ""; \
	test "$$failed" -eq 0
endef

# Test x86_64 code generation
test-codegen-x86_64: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_arch_codegen_tests,x86_64,x86_64)

# Test ARM64 code generation
test-codegen-arm64: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_arch_codegen_tests,arm64,ARM64)

# Test ARM64 macOS code generation
test-codegen-arm64-macos: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_arch_codegen_tests,arm64_macos,ARM64-macOS)

# Test PowerPC code generation
test-codegen-ppc32: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_arch_codegen_tests,ppc32,PPC32)

test-codegen-ppc64: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_arch_codegen_tests,ppc64,PPC64)

test-codegen-ppc64le: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_arch_codegen_tests,ppc64le,PPC64LE)

# Test S/370 code generation
test-codegen-s370: $(TARGET) | $(TEST_OUTPUT_DIR)
	$(call run_arch_codegen_tests,s370,S/370)

# Test all architectures
test-codegen-all-arch: test-codegen-x86_64 test-codegen-arm64 test-codegen-arm64-macos test-codegen-ppc32 test-codegen-ppc64 test-codegen-ppc64le test-codegen-s370
	@echo ""
	@echo "All architecture tests complete."

# ============================================================
# Execution Tests (compile and run, compare with native compiler)
# ============================================================

test-exec: $(TARGET)
	@$(TESTDIR)/exec/run_exec_tests.sh

# Target DataLayout differential: the same C source must preserve its declared
# layout contract at every optimization level for representative ILP32 ABIs
# (including the i64-alignment difference between i386 and PPC32) and LP64.
test-layout-matrix: $(TARGET) | $(TEST_OUTPUT_DIR)
	@set -e; \
	for target in x86 ppc32 x86_64; do \
		case "$$target" in \
			x86) defs='-DEXPECT_PROBE_SIZE=20 -DEXPECT_PROBE_ALIGN=4 -DEXPECT_LL_OFFSET=4 -DEXPECT_DOUBLE_OFFSET=12 -DEXPECT_ARRAY_SIZE=12 -DEXPECT_PTR_OFFSET=8' ;; \
			ppc32) defs='-DEXPECT_PROBE_SIZE=24 -DEXPECT_PROBE_ALIGN=8 -DEXPECT_LL_OFFSET=8 -DEXPECT_DOUBLE_OFFSET=16 -DEXPECT_ARRAY_SIZE=12 -DEXPECT_PTR_OFFSET=8' ;; \
			x86_64) defs='-DEXPECT_PROBE_SIZE=24 -DEXPECT_PROBE_ALIGN=8 -DEXPECT_LL_OFFSET=8 -DEXPECT_DOUBLE_OFFSET=16 -DEXPECT_ARRAY_SIZE=16 -DEXPECT_PTR_OFFSET=8' ;; \
		esac; \
		for opt in O0 Og O1 O2 O3; do \
			out='$(TEST_OUTPUT_DIR)/layout_contract.'"$$target"'.'"$$opt"'.s'; \
			./$(TARGET) -std=c11 -arch="$$target" -"$$opt" $$defs \
				-I includes -o "$$out" $(TESTDIR)/exec/layout_contract_c11.c \
				>/dev/null; \
			test -s "$$out"; \
		done; \
	done
	@$(TESTDIR)/exec/run_exec_tests.sh --all-opts \
		$(TESTDIR)/exec/layout_contract_c11.c
	@echo "MCC target/optimizer layout matrix passed"

test-run: $(TARGET) | $(TEST_OUTPUT_DIR)
	@echo "=== Execution Tests ==="
	@echo "Note: These tests compile and run code on the host system."
	@echo "Requires: assembler (as/gas) and linker (ld/gcc)"
	@echo ""
	@if [ -f $(TESTDIR)/hello.c ]; then \
		printf "  %-50s " "tests/hello.c"; \
		if ./$(TARGET) -std=c99 -I includes -o $(TEST_OUTPUT_DIR)/hello.s $(TESTDIR)/hello.c 2>/dev/null && \
		   gcc -c $(TEST_OUTPUT_DIR)/hello.s -o $(TEST_OUTPUT_DIR)/hello.o 2>/dev/null && \
		   gcc $(MCC_HOST_LINK_FLAGS) $(TEST_OUTPUT_DIR)/hello.o -o $(TEST_OUTPUT_DIR)/hello 2>/dev/null; then \
			output=$$($(TEST_OUTPUT_DIR)/hello 2>&1); \
			if echo "$$output" | grep -q "Hello"; then \
				echo "OK (output: $$output)"; \
			else \
				echo "WRONG OUTPUT: $$output"; exit 1; \
			fi; \
		else \
			echo "COMPILE FAILED"; exit 1; \
		fi; \
	fi
	@echo ""

# ============================================================
# Cleanup
# ============================================================

clean-tests:
	rm -rf $(TEST_OUTPUT_DIR)
