/* The constant sizes tests/mem_runtime_codegen.c makes block memory
 * operations of and tests/mem_runtime_shim.c checks: each side of every
 * width the expansion uses, the chunk limit and past it. */
#define MEM_RUNTIME_SIZES(X)                                                                                                             \
    X(0) X(1) X(2) X(3) X(4) X(5) X(7) X(8) X(9) X(12) X(15) X(16) X(17) X(24) X(31) X(32) X(33) X(48) X(63) X(64) X(65) X(100) X(127)  \
        X(128) X(129) X(255) X(256) X(257) X(1000)
