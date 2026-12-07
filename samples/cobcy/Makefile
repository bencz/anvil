# cobcy - a COBOL compiler that generates code through ANVIL
#
# Targets:
#   all         the compiler (./cobcy) and the host run-time library
#   test        coblib unit checks and the execution corpus on the host
#   test-cross  the corpus on every other target (i386 on the host,
#               ARM64 and PowerPC under qemu-user, code generation only for
#               the IBM mainframe targets) and the coblib checks under qemu
#   test-all    test and test-cross
#   clean       remove the build

CC = gcc
BISON = bison
FLEX = flex
ANVIL_ROOT = ../..
ANVIL_LIB = $(ANVIL_ROOT)/lib/libanvil.a
BUILD_DIR = build
WARNINGS = -Wall -Wextra
CFLAGS = -std=c11 $(WARNINGS) -O2 -g -D_POSIX_C_SOURCE=200809L -MMD -MP
INCLUDES = -I$(ANVIL_ROOT)/include -Isrc -I$(BUILD_DIR)

COMPILER = cobcy
COMPILER_SRCS = src/main.c src/util.c src/picture.c src/symbol.c src/codegen.c src/runtime.c \
	src/value.c src/data.c src/statement.c src/procedure.c src/fileio.c
COMPILER_OBJS = $(COMPILER_SRCS:src/%.c=$(BUILD_DIR)/%.o) $(BUILD_DIR)/parser.o $(BUILD_DIR)/scanner.o

# The run-time library for hosted targets; tests/run_tests.sh builds the
# freestanding variant (os_linux.c) for each qemu target.
COBLIB = $(BUILD_DIR)/libcob.a
COBLIB_SRCS = coblib/data.c coblib/dbf.c coblib/edit.c coblib/file.c coblib/index.c coblib/os_posix.c
COBLIB_OBJS = $(COBLIB_SRCS:coblib/%.c=$(BUILD_DIR)/coblib/%.o)

UNIT_TEST = $(BUILD_DIR)/coblib_test

.PHONY: all test test-unit test-exec test-cross test-all clean FORCE

all: $(COMPILER) $(COBLIB)

$(ANVIL_LIB): FORCE
	$(MAKE) -C $(ANVIL_ROOT) lib

$(COMPILER): $(COMPILER_OBJS) $(ANVIL_LIB)
	$(CC) -o $@ $(COMPILER_OBJS) $(ANVIL_LIB) -lm

$(BUILD_DIR)/parser.c $(BUILD_DIR)/parser.h: src/parser.y | $(BUILD_DIR)
	$(BISON) -d -o $(BUILD_DIR)/parser.c $<

$(BUILD_DIR)/scanner.c: src/scanner.l $(BUILD_DIR)/parser.h | $(BUILD_DIR)
	$(FLEX) -o $@ $<

$(BUILD_DIR)/%.o: src/%.c $(BUILD_DIR)/parser.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/parser.o: $(BUILD_DIR)/parser.c
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/scanner.o: $(BUILD_DIR)/scanner.c
	$(CC) $(CFLAGS) $(INCLUDES) -c $< -o $@

$(COBLIB): $(COBLIB_OBJS)
	$(AR) rcs $@ $^

$(BUILD_DIR)/coblib/%.o: coblib/%.c | $(BUILD_DIR)/coblib
	$(CC) $(CFLAGS) -Wpedantic -c $< -o $@

$(UNIT_TEST): tests/unit/coblib_test.c $(COBLIB)
	$(CC) $(CFLAGS) -o $@ $< $(COBLIB)

$(BUILD_DIR) $(BUILD_DIR)/coblib:
	mkdir -p $@

test: test-unit test-exec

test-unit: $(UNIT_TEST)
	cd $(BUILD_DIR) && ./coblib_test

test-exec: all
	tests/run_tests.sh

test-cross: all
	tests/run_tests.sh --arch=x86
	tests/run_tests.sh --arch=arm64
	tests/run_tests.sh --arch=ppc32
	tests/run_tests.sh --arch=ppc64
	tests/run_tests.sh --arch=ppc64le
	tests/run_tests.sh --arch=zarch
	tests/run_tests.sh --arch=s390
	tests/run_tests.sh --arch=s370
	tests/run_tests.sh --arch=s370_xa

test-all: test test-cross

clean:
	rm -rf $(BUILD_DIR) $(COMPILER) tests/output

-include $(COMPILER_OBJS:.o=.d) $(COBLIB_OBJS:.o=.d)
