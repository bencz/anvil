# MCC - Micro C Compiler
# Test Rules - Syntax Tests
#
# This file contains targets for running syntax-only tests.
# Tests are organized to run through ALL test directories.

# ============================================================
# Helper function to run syntax tests on a directory
# Usage: $(call run_syntax_tests,directory,standard,label)
# ============================================================

define run_syntax_tests
	@echo "=== $(3) Syntax Tests ($(1)) ==="
	@passed=0; failed=0; \
	for f in $(1)/*.c; do \
		if [ -f "$$f" ]; then \
			printf "  %-50s " "$$f"; \
			if ./$(TARGET) -std=$(2) -I includes -fsyntax-only "$$f" 2>/dev/null; then \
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
# Individual Syntax Test Targets
# ============================================================

# C89 syntax tests
test-syntax-c89: $(TARGET)
	$(call run_syntax_tests,$(TESTDIR)/c89,c89,C89)

# C99 syntax tests
test-syntax-c99: $(TARGET)
	$(call run_syntax_tests,$(TESTDIR)/c99,c99,C99)

# C11 syntax tests
test-syntax-c11: $(TARGET)
	$(call run_syntax_tests,$(TESTDIR)/c11,c11,C11)

# C23 syntax tests
test-syntax-c23: $(TARGET)
	$(call run_syntax_tests,$(TESTDIR)/c23,c23,C23)

# GNU extension syntax tests
test-syntax-gnu: $(TARGET)
	$(call run_syntax_tests,$(TESTDIR)/gnu,gnu99,GNU)

# Legacy syntax tests (tests/*.c)
test-syntax-legacy: $(TARGET)
	$(call run_syntax_tests,$(TESTDIR),c99,Legacy)

# The standard headers on every architecture, C89 and C11: no diagnostic.
HEADER_ARCHS = x86 x86_64 x86_64_windows arm64 arm64_macos ppc32 ppc64 ppc64le s370 s370_xa s390 zarch
test-headers: $(TARGET)
	@echo "=== Standard headers on every architecture ==="
	@failed=0; \
	for arch in $(HEADER_ARCHS); do \
		for std in c89 c11; do \
			output=$$(./$(TARGET) -arch=$$arch -std=$$std -I includes -o /dev/null $(TESTDIR)/headers/standard_headers.c 2>&1); \
			if [ $$? -ne 0 ] || [ -n "$$output" ]; then \
				echo "  $$arch $$std: FAILED"; echo "$$output" | head -5; failed=$$((failed+1)); \
			fi; \
		done; \
	done; \
	test $$failed -eq 0 && echo "  all architectures: OK"

# Unsupported or invalid constructs must fail, rather than becoming syntax-only
# false greens after tokens or semantics are discarded; they fail with an
# error, never with a signal (an exit status of 128 or more), and with at most
# NEGATIVE_MAX_ERRORS errors, or the count a "max-errors: N" comment in the
# test states, so that an error cascade after a recovery fails too; a
# "min-errors: N" comment asks for one error per construct a test rejects.
NEGATIVE_MAX_ERRORS ?= 4

test-negative: $(TARGET)
	@echo "=== Negative capability/semantic tests ==="
	@passed=0; failed=0; \
	for f in $(TESTDIR)/negative/*.c; do \
		case "$$f" in \
		*c23_*) std=c23 ;; \
		*c11_*|*ambiguous_*) std=c11 ;; \
		*c99_*) std=c99 ;; \
		*gnu_*) std=gnu99 ;; \
		*include_next*|*pragma_operator*) std=gnu99 ;; \
			*) std=c89 ;; \
		esac; \
		printf "  %-50s " "$$f"; \
		limit=$$(sed -n 's/.*max-errors: *\([0-9][0-9]*\).*/\1/p' "$$f" | head -n 1); \
		limit=$${limit:-$(NEGATIVE_MAX_ERRORS)}; \
		least=$$(sed -n 's/.*min-errors: *\([0-9][0-9]*\).*/\1/p' "$$f" | head -n 1); \
		least=$${least:-1}; \
		errors=$$(./$(TARGET) -std=$$std -I includes -fsyntax-only "$$f" 2>&1 >/dev/null | grep -c "error: "); \
		./$(TARGET) -std=$$std -I includes -fsyntax-only "$$f" >/dev/null 2>&1; status=$$?; \
		if [ $$status -eq 0 ]; then \
			echo "FALSE GREEN"; failed=$$((failed+1)); \
		elif [ $$status -ge 128 ]; then \
			echo "CRASHED ($$status)"; failed=$$((failed+1)); \
		elif [ $$errors -gt $$limit ]; then \
			echo "CASCADE ($$errors errors, at most $$limit)"; failed=$$((failed+1)); \
		elif [ $$errors -lt $$least ]; then \
			echo "MISSED ($$errors errors, at least $$least)"; failed=$$((failed+1)); \
		else \
			echo "REJECTED"; passed=$$((passed+1)); \
		fi; \
	done; \
	echo "  Negative: $$passed rejected, $$failed false greens, crashes, cascades or missed errors"; \
	test "$$failed" -eq 0
	@for option in -I -D; do \
		./$(TARGET) $$option >/dev/null 2>&1; status=$$?; \
		if [ $$status -eq 0 ] || [ $$status -ge 128 ]; then \
			echo "  $$option missing argument: FALSE GREEN or CRASH ($$status)"; exit 1; \
		fi; \
		echo "  $$option missing argument: REJECTED"; \
	done

# -fwrapv: signed overflow wraps in constant expressions (rejected without it).
test-wrapv: $(TARGET)
	@for flags in -fwrapv -fno-wrapv; do \
		./$(TARGET) -std=c11 $$flags -I includes -fsyntax-only $(TESTDIR)/wrapv/constant_wrap.c >/dev/null 2>&1 || \
			{ echo "  constant overflow ($$flags): REJECTED"; exit 1; }; \
	done
	@echo "  constant overflow: wraps"

# Each tests/diagnostics/NAME.c names its flags on its first line
# (`/* mcc-flags: ... */`); its diagnostics, file directories removed, must
# equal NAME.expected line for line.
test-diagnostics: $(TARGET)
	@echo "=== Diagnostic tests ==="
	@passed=0; failed=0; \
	for f in $(TESTDIR)/diagnostics/*.c; do \
		flags=$$(sed -n '1s|^/\* mcc-flags: \(.*\) \*/$$|\1|p' "$$f"); \
		printf "  %-50s " "$$f"; \
		if ./$(TARGET) $$flags -I includes "$$f" 2>&1 | grep -E ': (warning|error): ' | sed 's|^[^:]*/||' | \
			diff -u "$${f%.c}.expected" - >/dev/null; then \
			echo "OK"; passed=$$((passed+1)); \
		else \
			echo "MISMATCH"; failed=$$((failed+1)); \
		fi; \
	done; \
	echo "  Diagnostics: $$passed matched, $$failed mismatched"; \
	test "$$failed" -eq 0

# UTF-8 source, extended identifiers and their diagnostics, the sources
# generated from escapes (tests/unicode/run_unicode_tests.py; --compare
# also checks clang's and gcc's verdicts).
test-unicode: $(TARGET)
	@echo "=== Unicode source tests ==="
	@rm -rf $(OBJDIR)/unicode
	@python3 $(TESTDIR)/unicode/run_unicode_tests.py --mcc $(TARGET) --out $(OBJDIR)/unicode

test-unit:
	@mkdir -p $(OBJDIR)
	@$(CC) $(CFLAGS) $(TESTDIR)/unit/context_target.c src/context.c src/c_std.c \
		-o $(OBJDIR)/context_target_test
	@$(OBJDIR)/context_target_test
	@$(CC) $(CFLAGS) $(TESTDIR)/unit/layout.c src/context.c src/c_std.c src/target.c src/charset.c src/lexer/lex_unicode.c src/lexer/lex_unicode_data.c \
		src/types.c src/symtab.c src/builtins.c src/sema/sema_const.c $(CODEGEN_SRCS) $(ANVIL_LIB) \
		-o $(OBJDIR)/layout_test
	@$(OBJDIR)/layout_test
	@$(CC) $(CFLAGS) $(TESTDIR)/unit/unicode.c src/lexer/lex_unicode.c src/lexer/lex_unicode_data.c -o $(OBJDIR)/unicode_test
	@$(OBJDIR)/unicode_test
	@echo "MCC context/allocator unit tests passed"

# Driver options: -E output spacing and spelling, -fdisable-pass and -fexec-charset.
test-driver: $(TARGET)
	@echo "=== Driver option tests ==="
	@mkdir -p $(OBJDIR)
	@output=$$(./$(TARGET) -E $(TESTDIR)/driver/preprocess_line_spacing.c && ./$(TARGET) -E $(TESTDIR)/driver/preprocess_spelling.c) || exit 1; \
	for line in "int value;" "int [value];" "int 9;" 'int "$(TESTDIR)/driver/preprocess_line_spacing.c";' \
		'int a<:2:> = <% 1 %>;' 'const char *s = u8"y", *w = "L\"x\" <: %:%:";'; do \
		if ! printf '%s\n' "$$output" | grep -qxF "$$line"; then echo "  -E: missing line '$$line'"; printf '%s\n' "$$output"; exit 1; fi; \
	done; echo "  -E line spacing and spelling: OK"
	@if ./$(TARGET) -fdisable-pass=no-such-pass -O2 -o $(OBJDIR)/driver_unknown.s $(TESTDIR)/driver/disable_pass_inline.c 2>$(OBJDIR)/driver.err; then \
		echo "  -fdisable-pass unknown name: FALSE GREEN"; exit 1; fi; \
	grep -q "the passes are:.* inline" $(OBJDIR)/driver.err || { echo "  -fdisable-pass: no pass list"; cat $(OBJDIR)/driver.err; exit 1; }; \
	echo "  -fdisable-pass unknown name: REJECTED with the pass list"
	@./$(TARGET) -arch=x86_64 -O2 -o $(OBJDIR)/driver_inline.s $(TESTDIR)/driver/disable_pass_inline.c || exit 1; \
	./$(TARGET) -arch=x86_64 -O2 -fdisable-pass=inline -o $(OBJDIR)/driver_no_inline.s $(TESTDIR)/driver/disable_pass_inline.c || exit 1; \
	if grep -q "call.*helper" $(OBJDIR)/driver_inline.s || ! grep -q "call.*helper" $(OBJDIR)/driver_no_inline.s; then \
		echo "  -fdisable-pass=inline: no effect"; exit 1; fi; \
	echo "  -fdisable-pass=inline: OK"
	@host=$$(bash -c 'source ../../tests/host_arch.sh && echo "$$host_arch"'); \
	if [ -n "$$host" ] && [ "$$(./$(TARGET) -print-arch)" != "$$host" ]; then \
		echo "  -print-arch: '$$(./$(TARGET) -print-arch)', the host is '$$host'"; exit 1; fi; \
	if [ -z "$$host" ] && ./$(TARGET) -print-arch > /dev/null 2>&1; then \
		echo "  -print-arch: a default target on a host tests/host_arch.sh has none for"; exit 1; fi; \
	for arch in x86 x86_64 x86_64_windows arm64 arm64_macos ppc32 ppc64 ppc64le s390x m68k zarch s390 s370 s370_xa; do \
		if [ "$$(./$(TARGET) -arch=$$arch -print-arch)" != "$$arch" ]; then echo "  -arch=$$arch -print-arch: wrong name"; exit 1; fi; \
	done; echo "  -print-arch (the host's target without -arch, '$$host'): OK"
	@# MCC built for a host it has no target for: no default; -arch= still works.
	@if [ "$(HOST_PLATFORM)" = posix ]; then \
	$(CC) $(CFLAGS) -U__linux__ -U__APPLE__ -c $(SRCDIR)/platform/posix/host.c -o $(OBJDIR)/host_none.o && \
	$(CC) $(OBJDIR)/host_none.o $(filter-out $(HOST_OBJECT),$(ALL_OBJS)) -o $(OBJDIR)/mcc-no-host $(LDFLAGS) $(LDLIBS) || exit 1; \
	if $(OBJDIR)/mcc-no-host -o $(OBJDIR)/driver_no_host.s $(TESTDIR)/driver/disable_pass_inline.c 2> $(OBJDIR)/driver.err || \
	   ! grep -q "no target for this host" $(OBJDIR)/driver.err; then echo "  no host target: FALSE GREEN"; exit 1; fi; \
	if [ "$$($(OBJDIR)/mcc-no-host -arch=arm64 -print-arch)" != arm64 ]; then echo "  no host target, -arch=arm64: wrong target"; exit 1; fi; \
	echo "  no host target: REJECTED without -arch; -arch=arm64 still selects its target"; \
	else echo "  no host target: skipped (the check rebuilds the POSIX host layer)"; fi
	@# MCC built by a compiler that makes position-independent executables (and by one that does not: its host layer
	@# compiled with -fPIE and with -fno-pie): the host's code takes that model where the backend has it, as -fPIE gives
	@# it, and otherwise the target's own, which mcc-no-host (no host model) gives with -arch=; each MCC's code is the
	@# code of the flag of the model it reports, and the flags and other targets give what they give without a host
	@# model.  An MCC whose -fno-pie host layer does not link skips the checks of that one.
	@if [ "$(HOST_PLATFORM)" != posix ]; then echo "  host relocation model: skipped (the check rebuilds the POSIX host layer)"; \
	elif ! ./$(TARGET) -print-arch > /dev/null 2>&1; then echo "  host relocation model: skipped (no target for this host)"; \
	else \
	host=$$(./$(TARGET) -print-arch); other=x86; [ "$$host" = x86 ] && other=x86_64; \
	static_link=$$(bash -c '. ../../tests/host_arch.sh && static_link_flags "$$0"' "$$host"); \
	models=; \
	for model in pie static; do \
		if [ $$model = pie ]; then compile=-fPIE; link=; else compile=-fno-pie; link=$$static_link; fi; \
		$(CC) $(CFLAGS) $$compile -c $(SRCDIR)/platform/posix/host.c -o $(OBJDIR)/host_$$model.o || exit 1; \
		if $(CC) $$link $(OBJDIR)/host_$$model.o $(filter-out $(HOST_OBJECT),$(ALL_OBJS)) -o $(OBJDIR)/mcc-$$model \
		     $(LDFLAGS) $(LDLIBS) 2> $(OBJDIR)/reloc_link.err; then models="$$models $$model"; \
		else cat $(OBJDIR)/reloc_link.err; [ $$model = static ] || exit 1; \
			echo "  host relocation model: the -fno-pie host layer does not link; its checks are skipped"; fi; \
	done; \
	report() { "$$@" -print-reloc-model 2>&1; echo "status $$?"; }; \
	own=$$($(OBJDIR)/mcc-no-host -arch=$$host -print-reloc-model) || exit 1; \
	pie=$$(./$(TARGET) -fPIE -print-reloc-model 2> /dev/null) || pie=$$own; \
	$(OBJDIR)/mcc-no-host -arch=$$host -o $(OBJDIR)/reloc_own.s $(TESTDIR)/driver/extern_data.c || exit 1; \
	for model in $$models; do \
		mcc=$(OBJDIR)/mcc-$$model; expected=$$own; [ $$model = pie ] && expected=$$pie; \
		found=$$($$mcc -print-reloc-model); \
		if [ "$$found" != "$$expected" ]; then echo "  host relocation model, mcc-$$model: $$found, not $$expected"; exit 1; fi; \
		for option in -fno-pie -fPIE -fPIC; do \
			if [ "$$(report $$mcc $$option)" != "$$(report $(OBJDIR)/mcc-no-host -arch=$$host $$option)" ]; then \
				echo "  mcc-$$model $$option: the host's relocation model changed what it gives"; exit 1; fi; \
		done; \
		if [ "$$(report $$mcc -arch=$$other)" != "$$(report $(OBJDIR)/mcc-no-host -arch=$$other)" ]; then \
			echo "  mcc-$$model -arch=$$other: the host's relocation model changed what it gives"; exit 1; fi; \
		case $$found in static) flag=-fno-pie ;; pie) flag=-fPIE ;; pic) flag=-fPIC ;; *) echo "  mcc-$$model: no relocation model"; exit 1 ;; esac; \
		$$mcc -o $(OBJDIR)/reloc_default.s $(TESTDIR)/driver/extern_data.c && \
		./$(TARGET) $$flag -o $(OBJDIR)/reloc_flag.s $(TESTDIR)/driver/extern_data.c || exit 1; \
		if ! cmp -s $(OBJDIR)/reloc_default.s $(OBJDIR)/reloc_flag.s; then \
			echo "  mcc-$$model: the code is not the one $$flag gives"; exit 1; fi; \
		if [ "$$found" != "$$own" ] && cmp -s $(OBJDIR)/reloc_default.s $(OBJDIR)/reloc_own.s; then \
			echo "  mcc-$$model: $$found and the target's own model ($$own) give the same code"; exit 1; fi; \
	done; \
	if pic=$$(./$(TARGET) -fPIC -print-reloc-model 2> /dev/null) && [ "$$pic" != pic ]; then echo "  -fPIC: $$pic"; exit 1; fi; \
	echo "  host relocation model ($$pie where the building compiler makes PIE, $$own where it does not; checked:$$models): OK"; fi
	@sh $(TESTDIR)/driver/exec_charset.sh ./$(TARGET) $(OBJDIR)/exec_charset
	@sh $(TESTDIR)/driver/target_names.sh ./$(TARGET) $(OBJDIR)/target_names

test-branch-hints: $(TARGET)
	@mkdir -p $(OBJDIR)
	@./$(TARGET) -std=gnu11 -O2 -dump-ir $(TESTDIR)/unit/branch_hints.c -o $(OBJDIR)/branch_hints.s > /dev/null 2>&1
	@test "$$(grep -o '; weights.*' $(OBJDIR)/branch_hints.s.ir | sed 's/; weights //' | tr '\n' '|')" = \
		"1, 2000|2000, 1|1, 2000|2000, 1|1, 2000|2000, 1|1, 1, 2000, 1|2000, 1|2000, 1|2000, 1|2000, 1|2000, 1|2000, 1|1, 2000|1, 2000|1, 2000|"
	@echo "MCC branch hints reach the IR"

test-build-deps: $(TARGET)
	@test -s $(OBJDIR)/parse_parse_decl.d
	@grep -q 'include/parser.h' $(OBJDIR)/parse_parse_decl.d
	@echo "MCC generated header dependencies present"

# ============================================================
# Combined Syntax Test Targets
# ============================================================

# Run all syntax tests (all directories)
test-syntax: $(TARGET)
	@echo "=========================================="
	@echo "Running ALL Syntax Tests"
	@echo "=========================================="
	@echo ""
	$(call run_syntax_tests,$(TESTDIR)/c89,c89,C89)
	$(call run_syntax_tests,$(TESTDIR)/c99,c99,C99)
	$(call run_syntax_tests,$(TESTDIR)/c11,c11,C11)
	$(call run_syntax_tests,$(TESTDIR)/c23,c23,C23)
	$(call run_syntax_tests,$(TESTDIR)/gnu,gnu99,GNU)
	$(call run_syntax_tests,$(TESTDIR),c99,Legacy)
	@echo "=========================================="
	@echo "Syntax tests complete."
	@echo "=========================================="

# ============================================================
# Cross-Standard Tests
# ============================================================

test-cross: $(TARGET)
	@echo "=========================================="
	@echo "Running Cross-Standard Tests"
	@echo "(Verify warnings for features in older standards)"
	@echo "=========================================="
	@echo ""
	@echo "=== C99 features in C89 mode ==="
	@printf "  %-50s " "tests/cross/c99_in_c89.c"
	@output=$$(./$(TARGET) -std=c89 -I includes -fsyntax-only $(TESTDIR)/cross/c99_in_c89.c 2>&1); \
	warnings=$$(echo "$$output" | grep -c "warning\|extension" || true); \
	if [ "$$warnings" -gt 0 ]; then \
		echo "OK ($$warnings warnings)"; \
	else \
		echo "MISSING WARNINGS"; exit 1; \
	fi
	@echo ""
	@echo "=== C11 features in C99 mode ==="
	@printf "  %-50s " "tests/cross/c11_in_c99.c"
	@output=$$(./$(TARGET) -std=c99 -I includes -fsyntax-only $(TESTDIR)/cross/c11_in_c99.c 2>&1); \
	warnings=$$(echo "$$output" | grep -c "warning\|extension\|error\|requires" || true); \
	if [ "$$warnings" -gt 0 ]; then \
		echo "OK ($$warnings diagnostics)"; \
	else \
		echo "MISSING WARNINGS"; exit 1; \
	fi
	@echo ""
	@echo "=== C11 features in C89 mode ==="
	@printf "  %-50s " "tests/cross/c11_in_c89.c"
	@output=$$(./$(TARGET) -std=c89 -I includes -fsyntax-only $(TESTDIR)/cross/c11_in_c89.c 2>&1); \
	warnings=$$(echo "$$output" | grep -c "warning\|extension\|error\|requires" || true); \
	if [ "$$warnings" -gt 0 ]; then \
		echo "OK ($$warnings diagnostics)"; \
	else \
		echo "MISSING WARNINGS"; exit 1; \
	fi
	@echo ""
	@echo "=== C23 features in C11 mode ==="
	@printf "  %-50s " "tests/cross/c23_in_c11.c"
	@output=$$(./$(TARGET) -std=c11 -I includes -fsyntax-only $(TESTDIR)/cross/c23_in_c11.c 2>&1); \
	warnings=$$(echo "$$output" | grep -c "warning\|extension\|error\|C23" || true); \
	if [ "$$warnings" -gt 0 ]; then \
		echo "OK ($$warnings diagnostics)"; \
	else \
		echo "MISSING WARNINGS"; exit 1; \
	fi
	@echo ""
	@echo "=== C23 features in C89 mode ==="
	@printf "  %-50s " "tests/cross/c23_in_c89.c"
	@output=$$(./$(TARGET) -std=c89 -I includes -fsyntax-only $(TESTDIR)/cross/c23_in_c89.c 2>&1); \
	warnings=$$(echo "$$output" | grep -c "warning\|extension\|error\|C23" || true); \
	if [ "$$warnings" -gt 0 ]; then \
		echo "OK ($$warnings diagnostics)"; \
	else \
		echo "MISSING WARNINGS"; exit 1; \
	fi
	@echo ""
	@echo "Cross-standard tests complete."

# ============================================================
# Backward Compatibility Alias
# ============================================================

test: test-syntax
