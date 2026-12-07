/* Operating-system services for freestanding Linux programs (no C library):
 * direct system calls, a fixed memory arena and the process entry point,
 * for AArch64, PowerPC (32-bit, 64-bit ELFv1 and ELFv2) and z/Architecture.
 * Programs linked with this file need the C memory routines (memcpy,
 * memset, memmove) and the compiler's run-time helpers from elsewhere. */
#include "cob_internal.h"

enum {
    AT_CURRENT_DIRECTORY = -100,
    OPEN_READ_ONLY = 0,
    OPEN_WRITE_ONLY = 1,
    OPEN_READ_WRITE = 2,
    OPEN_CREATE = 0100,
    OPEN_TRUNCATE = 01000,
    OPEN_APPEND = 02000,
    CLOCK_REAL_TIME = 0,
    ARENA_SIZE = 8 << 20,
    ARENA_ALIGN = 16
};

#if defined(__aarch64__)
enum {
    SYS_UNLINKAT = 35, SYS_FACCESSAT = 48, SYS_OPENAT = 56, SYS_CLOSE = 57, SYS_LSEEK = 62,
    SYS_READ = 63, SYS_WRITE = 64, SYS_EXIT_GROUP = 94, SYS_CLOCK_GETTIME = 113
};

static long system_call(long number, long a, long b, long c, long d)
{
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}

__asm__(".text\n"
        ".globl _start\n"
        ".type _start, %function\n"
        "_start:\n"
        "  mov x29, #0\n"
        "  mov x30, #0\n"
        "  bl cob_os_start\n");
#elif defined(__powerpc__)
enum {
    SYS_READ = 3, SYS_WRITE = 4, SYS_CLOSE = 6, SYS_LSEEK = 19, SYS_EXIT_GROUP = 234,
    SYS_CLOCK_GETTIME = 246, SYS_OPENAT = 286, SYS_UNLINKAT = 292, SYS_FACCESSAT = 298
};

/* The kernel reports an error by setting CR0.SO with the positive errno in
 * r3; negate it to the usual negative convention. */
static long system_call(long number, long a, long b, long c, long d)
{
    register long r0 __asm__("r0") = number;
    register long r3 __asm__("r3") = a;
    register long r4 __asm__("r4") = b;
    register long r5 __asm__("r5") = c;
    register long r6 __asm__("r6") = d;
    __asm__ volatile("sc\n\tbns+ 1f\n\tneg %1, %1\n1:"
                     : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6)
                     :
                     : "memory", "cr0", "r7", "r8", "r9", "r10", "r11", "r12", "ctr", "xer");
    return r3;
}

#if defined(__powerpc64__) && defined(_CALL_ELF) && _CALL_ELF == 2
__asm__(".abiversion 2\n"
        ".text\n"
        ".globl _start\n"
        "_start:\n"
        "  bl 1f\n"
        "1: mflr 12\n"
        "  addis 2, 12, (.TOC. - 1b)@ha\n"
        "  addi 2, 2, (.TOC. - 1b)@l\n"
        "  li 0, 0\n"
        "  stdu 1, -128(1)\n"
        "  bl cob_os_start\n"
        "  nop\n");
#elif defined(__powerpc64__)
__asm__(".section .opd, \"aw\"\n"
        ".align 3\n"
        ".globl _start\n"
        "_start:\n"
        "  .quad ._start, .TOC.@tocbase, 0\n"
        ".text\n"
        "._start:\n"
        "  li 0, 0\n"
        "  stdu 1, -128(1)\n"
        "  bl cob_os_start\n"
        "  nop\n");
#else
__asm__(".text\n"
        ".globl _start\n"
        "_start:\n"
        "  li 0, 0\n"
        "  stwu 1, -64(1)\n"
        "  bl cob_os_start\n");
#endif
#elif defined(__s390x__)
enum {
    SYS_READ = 3, SYS_WRITE = 4, SYS_CLOSE = 6, SYS_LSEEK = 19, SYS_EXIT_GROUP = 248,
    SYS_CLOCK_GETTIME = 260, SYS_OPENAT = 288, SYS_UNLINKAT = 294, SYS_FACCESSAT = 300
};

static long system_call(long number, long a, long b, long c, long d)
{
    register long r1 __asm__("r1") = number;
    register long r2 __asm__("r2") = a;
    register long r3 __asm__("r3") = b;
    register long r4 __asm__("r4") = c;
    register long r5 __asm__("r5") = d;
    __asm__ volatile("svc 0" : "+r"(r2) : "r"(r1), "r"(r3), "r"(r4), "r"(r5) : "memory");
    return r2;
}

__asm__(".text\n"
        ".globl _start\n"
        "_start:\n"
        "  lay %r15, -160(%r15)\n"
        "  brasl %r14, cob_os_start\n");
#else
#error "os_linux.c: no system call convention for this architecture"
#endif

int main(void);
_Noreturn void cob_os_start(void);

_Noreturn void cob_os_start(void)
{
    cob_os_exit(main());
}

int cob_os_open(const char *path, int flags)
{
    long mode = OPEN_READ_ONLY;
    if ((flags & COB_OS_READ) && (flags & COB_OS_WRITE))
        mode = OPEN_READ_WRITE;
    else if (flags & COB_OS_WRITE)
        mode = OPEN_WRITE_ONLY;
    if (flags & COB_OS_CREATE)
        mode |= OPEN_CREATE;
    if (flags & COB_OS_TRUNCATE)
        mode |= OPEN_TRUNCATE;
    if (flags & COB_OS_APPEND)
        mode |= OPEN_APPEND;
    long fd = system_call(SYS_OPENAT, AT_CURRENT_DIRECTORY, (long)path, mode, 0666);
    return fd < 0 ? -1 : (int)fd;
}

int64_t cob_os_read(int fd, void *buffer, size_t size)
{
    long got = system_call(SYS_READ, fd, (long)buffer, (long)size, 0);
    return got < 0 ? -1 : got;
}

int64_t cob_os_write(int fd, const void *buffer, size_t size)
{
    const char *data = buffer;
    size_t done = 0;
    while (done < size) {
        long written = system_call(SYS_WRITE, fd, (long)(data + done), (long)(size - done), 0);
        if (written <= 0)
            return done ? (int64_t)done : -1;
        done += (size_t)written;
    }
    return (int64_t)done;
}

int64_t cob_os_seek(int fd, int64_t offset, int origin)
{
    long position = system_call(SYS_LSEEK, fd, (long)offset, origin, 0);
    return position < 0 ? -1 : position;
}

int cob_os_close(int fd)
{
    return system_call(SYS_CLOSE, fd, 0, 0, 0) < 0 ? -1 : 0;
}

int cob_os_remove(const char *path)
{
    return system_call(SYS_UNLINKAT, AT_CURRENT_DIRECTORY, (long)path, 0, 0) < 0 ? -1 : 0;
}

int cob_os_exists(const char *path)
{
    return system_call(SYS_FACCESSAT, AT_CURRENT_DIRECTORY, (long)path, 0, 0) == 0;
}

int cob_os_system(const char *command)
{
    (void)command;
    return -1;
}

/* A bump allocator: freeing the most recent block reuses its space, other
 * blocks stay allocated until the program ends. */
static _Alignas(ARENA_ALIGN) unsigned char arena[ARENA_SIZE];
static size_t arena_top;
static size_t arena_last;

void *cob_os_alloc(size_t size)
{
    size_t rounded = (size + ARENA_ALIGN - 1) & ~(size_t)(ARENA_ALIGN - 1);
    if (rounded < size || rounded > ARENA_SIZE - arena_top)
        return NULL;
    arena_last = arena_top;
    arena_top += rounded;
    cob_fill(arena + arena_last, 0, rounded);
    return arena + arena_last;
}

void cob_os_free(void *memory)
{
    if (memory && (unsigned char *)memory == arena + arena_last)
        arena_top = arena_last;
}

void cob_os_local_time(cob_os_time *now)
{
    struct {
        long seconds;
        long nanoseconds;
    } clock = { 0, 0 };
    system_call(SYS_CLOCK_GETTIME, CLOCK_REAL_TIME, (long)&clock, 0, 0);
    int64_t seconds = clock.seconds;
    int64_t days = seconds >= 0 ? seconds / 86400 : (seconds - 86399) / 86400;
    int64_t of_day = seconds - days * 86400;
    cob_civil_from_days(days, &now->year, &now->month, &now->day);
    now->hour = (int)(of_day / 3600);
    now->minute = (int)(of_day / 60 % 60);
    now->second = (int)(of_day % 60);
    now->centisecond = (int)(clock.nanoseconds / 10000000);
}

_Noreturn void cob_os_exit(int status)
{
    for (;;)
        system_call(SYS_EXIT_GROUP, status, 0, 0, 0);
}
