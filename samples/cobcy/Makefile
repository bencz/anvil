# cobcy - a COBOL compiler that generates code through ANVIL
#
# Targets:
#   all         the compiler (./cobcy) and the host run-time library
#   test        coblib unit checks and the execution corpus on the host
#   test-cross  the corpus on every other target (i386 on an x86-64 host,
#               Windows x64 under Wine, ARM64, PowerPC and m68k under qemu-user,
#               x86 assembled only on another host, code generation only for
#               the IBM mainframe targets), built
#               with -g (--debug), and the coblib checks under qemu and Wine
#   test-sanitize  coblib unit checks built with clang's AddressSanitizer
#               (leaks included) and UndefinedBehaviorSanitizer
#   test-debug  the host corpus compiled with -g: the same runs, and the
#               text without its debug information equals the plain text
#   test-all    test, test-sanitize, test-debug and test-cross
#   clean       remove the build
#
# SYSROOTS=DIR: DIR/<arch> is the root of a Linux system for arm64, ppc32,
# ppc64, ppc64le, m68k and zarch (s390x), whose C library the programs link
# statically to run under qemu-user; without it those targets' programs
# are compiled and assembled only.

CC = gcc
SYSROOTS =
ANVIL_ROOT = ../..
ANVIL_LIB = $(ANVIL_ROOT)/lib/libanvil.a
BUILD_DIR = build
WARNINGS = -Wall -Wextra
CFLAGS = -std=c11 $(WARNINGS) -O2 -g -D_POSIX_C_SOURCE=200809L -MMD -MP
INCLUDES = -I$(ANVIL_ROOT)/include -Isrc

COMPILER = cobcy
COMPILER_SRCS = src/main.c src/util.c src/source.c src/lexer.c src/parse.c src/parse_data.c src/parse_expr.c src/parse_proc.c \
	src/picture.c src/layout.c src/host.c src/cg.c src/runtime.c src/cg_data.c src/cg_arith.c src/cg_cond.c src/cg_stmt.c \
	src/cg_proc.c src/cg_file.c src/cg_screen.c
# The compiler encodes the initial values of the data with coblib's own
# data routines, so they hold the bytes the run time would store, and checks
# -compile-time= with its calendar.
COMPILER_COBLIB = numeric edit move compare mathematics util calendar
COMPILER_OBJS = $(COMPILER_SRCS:src/%.c=$(BUILD_DIR)/%.o) $(COMPILER_COBLIB:%=$(BUILD_DIR)/host/%.o)

# The run-time library for the host; tests/run_tests.sh builds it for each
# other target (with os_windows.c and MinGW-w64 for Windows).
COBLIB = $(BUILD_DIR)/libcob.a
# The sources of the run-time library but its system layer (os_*.c);
# tests/run_tests.sh reads them with `make coblib-names`.
COBLIB_NAMES = calendar call compare date edit file inspect intrinsic mathematics move numeric rdd_dbf rdd_file rdd_ntx rdd_record sort \
	strings term_cobol term_console term_driver term_field term_keys term_screen term_vt term_width util
COBLIB_SRCS = $(COBLIB_NAMES:%=coblib/%.c) coblib/os_posix.c
# ANVIL's decimal routines, which the decimal operations the compiler emits call (anvil_build_decimal_*).
ANVIL_DECIMAL_RUNTIME = $(ANVIL_ROOT)/runtime/anvil_decimal.c
COBLIB_OBJS = $(COBLIB_SRCS:coblib/%.c=$(BUILD_DIR)/coblib/%.o) $(BUILD_DIR)/coblib/anvil_decimal.o

UNIT_TESTS = $(patsubst tests/unit/%.c,$(BUILD_DIR)/%,$(wildcard tests/unit/*_test.c))
SANITIZE_DIR = $(BUILD_DIR)/sanitize
SANITIZE_CFLAGS = -std=c11 $(WARNINGS) -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all \
	-D_POSIX_C_SOURCE=200809L
SANITIZE_TESTS = $(patsubst tests/unit/%.c,$(SANITIZE_DIR)/%,$(wildcard tests/unit/*_test.c))

.PHONY: all test test-unit test-sanitize test-exec test-targets test-debug test-cross test-all clean coblib-names FORCE

all: $(COMPILER) $(COBLIB)

$(ANVIL_LIB): FORCE
	$(MAKE) -C $(ANVIL_ROOT) lib

$(COMPILER): $(COMPILER_OBJS) $(ANVIL_LIB)
	$(CC) -o $@ $(COMPILER_OBJS) $(ANVIL_LIB) -lm

$(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/host/%.o: coblib/%.c | $(BUILD_DIR)/host
	$(CC) $(CFLAGS) -c $< -o $@

$(COBLIB): $(COBLIB_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD_DIR)/coblib/%.o: coblib/%.c | $(BUILD_DIR)/coblib
	$(CC) $(CFLAGS) -Wpedantic -c $< -o $@

$(BUILD_DIR)/coblib/anvil_decimal.o: $(ANVIL_DECIMAL_RUNTIME) | $(BUILD_DIR)/coblib
	$(CC) $(CFLAGS) -Wpedantic -c $< -o $@

$(BUILD_DIR)/%_test: tests/unit/%_test.c $(COBLIB)
	$(CC) $(CFLAGS) -o $@ $< $(COBLIB)

$(BUILD_DIR) $(BUILD_DIR)/coblib $(BUILD_DIR)/host:
	mkdir -p $@

test: test-unit test-exec test-targets

test-unit: $(UNIT_TESTS)
	cd $(BUILD_DIR) && for unit in $(notdir $(UNIT_TESTS)); do ./$$unit || exit 1; done

$(SANITIZE_DIR)/%_test: tests/unit/%_test.c $(COBLIB_SRCS) $(ANVIL_DECIMAL_RUNTIME) | $(SANITIZE_DIR)
	clang $(SANITIZE_CFLAGS) -o $@ $< $(COBLIB_SRCS) $(ANVIL_DECIMAL_RUNTIME)

$(SANITIZE_DIR):
	mkdir -p $@

test-sanitize: $(SANITIZE_TESTS)
	cd $(SANITIZE_DIR) && for unit in $(notdir $(SANITIZE_TESTS)); do ./$$unit || exit 1; done

coblib-names:
	@echo $(COBLIB_NAMES)

test-exec: all
	tests/run_tests.sh

test-targets: all
	sh tests/target_names.sh ./cobcy $(BUILD_DIR)/target_names

test-debug: all
	tests/run_tests.sh --debug

sysroot = $(if $(SYSROOTS),--sysroot=$(abspath $(SYSROOTS))/$(1))

# test runs the corpus on the host's target (tests/host_arch.sh), test-cross
# on every other one; the targets that run under qemu-user take SYSROOTS.
HOST_ARCH := $(shell bash -c 'source $(ANVIL_ROOT)/tests/host_arch.sh && echo "$$host_arch"')
CROSS_ARCHS = $(filter-out $(HOST_ARCH),x86_64 x86 x86_64_windows arm64 ppc32 ppc64 ppc64le m68k zarch s390 s370 s370_xa)
SYSROOT_ARCHS = arm64 ppc32 ppc64 ppc64le m68k zarch

define cross_run
	tests/run_tests.sh --debug --arch=$(1) $(if $(filter $(1),$(SYSROOT_ARCHS)),$(call sysroot,$(1)))

endef

test-cross: all
	$(foreach arch,$(CROSS_ARCHS),$(call cross_run,$(arch)))
test-all: test test-sanitize test-debug test-cross

clean:
	rm -rf $(BUILD_DIR) $(COMPILER) tests/output

-include $(COMPILER_OBJS:.o=.d) $(COBLIB_OBJS:.o=.d)
