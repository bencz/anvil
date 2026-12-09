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
    OPEN_EXCLUSIVE = 0200,
    CLOCK_REAL_TIME = 0,
    ARENA_SIZE = 8 << 20,
    ARENA_ALIGN = 16,
    /* The error numbers the code looks at (the same on every target here). */
    LINUX_EINTR = 4,
    LINUX_EAGAIN = 11,
    LINUX_EFBIG = 27,
    LINUX_ENOSPC = 28
};

/* The kernel's struct timespec (a long each on every architecture here). */
typedef struct linux_timespec {
    long seconds;
    long nanoseconds;
} linux_timespec;

#if defined(__aarch64__)
enum {
    SYS_UNLINKAT = 35, SYS_FACCESSAT = 48, SYS_OPENAT = 56, SYS_CLOSE = 57, SYS_LSEEK = 62,
    SYS_READ = 63, SYS_WRITE = 64, SYS_EXIT_GROUP = 94, SYS_CLOCK_GETTIME = 113, SYS_STATX = 291
};

static long system_call5(long number, long a, long b, long c, long d, long e)
{
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = e;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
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
    SYS_READ = 3, SYS_WRITE = 4, SYS_CLOSE = 6, SYS_LSEEK = 19, SYS_LLSEEK = 140, SYS_EXIT_GROUP = 234,
    SYS_CLOCK_GETTIME = 246, SYS_OPENAT = 286, SYS_UNLINKAT = 292, SYS_FACCESSAT = 298, SYS_STATX = 383
};

/* The kernel reports an error by setting CR0.SO with the positive errno in
 * r3; negate it to the usual negative convention. */
static long system_call5(long number, long a, long b, long c, long d, long e)
{
    register long r0 __asm__("r0") = number;
    register long r3 __asm__("r3") = a;
    register long r4 __asm__("r4") = b;
    register long r5 __asm__("r5") = c;
    register long r6 __asm__("r6") = d;
    register long r7 __asm__("r7") = e;
    __asm__ volatile("sc\n\tbns+ 1f\n\tneg %1, %1\n1:"
                     : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
                     :
                     : "memory", "cr0", "r8", "r9", "r10", "r11", "r12", "ctr", "xer");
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
    SYS_CLOCK_GETTIME = 260, SYS_OPENAT = 288, SYS_UNLINKAT = 294, SYS_FACCESSAT = 300, SYS_STATX = 379
};

static long system_call5(long number, long a, long b, long c, long d, long e)
{
    register long r1 __asm__("r1") = number;
    register long r2 __asm__("r2") = a;
    register long r3 __asm__("r3") = b;
    register long r4 __asm__("r4") = c;
    register long r5 __asm__("r5") = d;
    register long r6 __asm__("r6") = e;
    __asm__ volatile("svc 0" : "+r"(r2) : "r"(r1), "r"(r3), "r"(r4), "r"(r5), "r"(r6) : "memory");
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

static long system_call(long number, long a, long b, long c, long d)
{
    return system_call5(number, a, b, c, d, 0);
}

/* A 32-bit kernel opens a file of 2 GiB or more only with O_LARGEFILE (PowerPC's value); a 64-bit one always does. */
#if defined(__powerpc__) && !defined(__powerpc64__)
enum { OPEN_LARGE_FILE = 0200000 };
#else
enum { OPEN_LARGE_FILE = 0 };
#endif

/* statx: the fields read of its 256-byte struct statx (the same layout on every architecture). */
enum { STATX_TYPE = 0x1, STATX_INO = 0x100, STATX_SIZE = 256, MODE_TYPE = 0170000, MODE_DIRECTORY = 0040000 };
typedef struct statx_result {
    uint32_t mask;
    uint32_t block_size;
    uint64_t attributes;
    uint32_t links;
    uint32_t user;
    uint32_t group;
    uint16_t mode;
    uint16_t spare;
    uint64_t inode;
    unsigned char sizes_and_times[88];
    uint32_t rdev_major;
    uint32_t rdev_minor;
    uint32_t dev_major;
    uint32_t dev_minor;
    unsigned char rest[STATX_SIZE - 144];
} statx_result;
_Static_assert(sizeof(statx_result) == STATX_SIZE, "struct statx is 256 bytes");

static bool file_status(const char *path, statx_result *out)
{
    return system_call5(SYS_STATX, AT_CURRENT_DIRECTORY, (long)path, 0, STATX_TYPE | STATX_INO, (long)out) == 0;
}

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
    if (flags & COB_OS_EXCLUSIVE)
        mode |= OPEN_EXCLUSIVE;
    statx_result status;
    if (file_status(path, &status) && (status.mode & MODE_TYPE) == MODE_DIRECTORY)
        return -1;
    long fd = system_call(SYS_OPENAT, AT_CURRENT_DIRECTORY, (long)path, mode | OPEN_LARGE_FILE, 0666);
    return fd < 0 ? -1 : (int)fd;
}

int cob_os_file_id(const char *path, uint64_t *device, uint64_t *inode)
{
    statx_result status;
    if (!file_status(path, &status))
        return -1;
    *device = (uint64_t)status.dev_major << 32 | status.dev_minor;
    *inode = status.inode;
    return 0;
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
        if (written == -LINUX_EINTR)
            continue;
        if (written <= 0)
            return written == -LINUX_ENOSPC || written == -LINUX_EFBIG ? COB_OS_FULL : -1;
        done += (size_t)written;
    }
    return (int64_t)done;
}

int64_t cob_os_seek(int fd, int64_t offset, int origin)
{
#if defined(__powerpc__) && !defined(__powerpc64__)
    /* A 32-bit long holds no offset of 2 GiB or more: _llseek takes it in halves and stores the result. */
    int64_t position = 0;
    uint32_t high;
    uint32_t low;
    cob_split_offset(offset, &high, &low);
    long r = system_call5(SYS_LLSEEK, fd, (long)high, (long)low, (long)&position, origin);
    return r < 0 ? -1 : position;
#else
    long position = system_call(SYS_LSEEK, fd, (long)offset, origin, 0);
    return position < 0 ? -1 : position;
#endif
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

/* A stack of blocks in a fixed arena, each after a header that links it to
 * the block before it: freeing a block marks it, and the marked blocks at
 * the top of the stack give their space back, so blocks freed in any order
 * are all reused once those after them are freed too. */
typedef struct arena_header {
    size_t previous;
    size_t freed;
} arena_header;

_Static_assert(sizeof(arena_header) <= ARENA_ALIGN, "a block's header fits its alignment");

enum { ARENA_NONE = ARENA_SIZE };

static _Alignas(ARENA_ALIGN) unsigned char arena[ARENA_SIZE];
static size_t arena_top;
static size_t arena_last = ARENA_NONE;

static arena_header *header_at(size_t offset)
{
    return (arena_header *)(void *)(arena + offset);
}

void *cob_os_alloc(size_t size)
{
    size_t rounded = (size + ARENA_ALIGN - 1) & ~(size_t)(ARENA_ALIGN - 1);
    if (rounded < size || arena_top + ARENA_ALIGN > ARENA_SIZE || rounded > ARENA_SIZE - ARENA_ALIGN - arena_top)
        return NULL;
    arena_header *header = header_at(arena_top);
    header->previous = arena_last;
    header->freed = 0;
    arena_last = arena_top;
    arena_top += ARENA_ALIGN + rounded;
    cob_fill(arena + arena_last + ARENA_ALIGN, 0, rounded);
    return arena + arena_last + ARENA_ALIGN;
}

void cob_os_free(void *memory)
{
    if (!memory)
        return;
    header_at((size_t)((unsigned char *)memory - arena) - ARENA_ALIGN)->freed = 1;
    while (arena_last != ARENA_NONE && header_at(arena_last)->freed) {
        arena_top = arena_last;
        arena_last = header_at(arena_last)->previous;
    }
}

void cob_os_local_time(cob_os_time *now)
{
    linux_timespec clock = { 0, 0 };
    system_call(SYS_CLOCK_GETTIME, CLOCK_REAL_TIME, (long)&clock, 0, 0);
    enum { MINUTE = 60, HOUR = 60 * MINUTE, DAY = 24 * HOUR };
    int64_t seconds = clock.seconds;
    int64_t days = seconds >= 0 ? seconds / DAY : (seconds - (DAY - 1)) / DAY;
    int64_t of_day = seconds - days * DAY;
    cob_civil_from_days(days, &now->year, &now->month, &now->day);
    now->hour = (int)(of_day / HOUR);
    now->minute = (int)(of_day % HOUR / MINUTE);
    now->second = (int)(of_day % MINUTE);
    now->centisecond = (int)(clock.nanoseconds / COB_NS_PER_CENTISECOND);
}

_Noreturn void cob_os_exit(int status)
{
    for (;;)
        system_call(SYS_EXIT_GROUP, status, 0, 0, 0);
}

/* The terminal (os.h).  ioctl and ppoll exist on every architecture here
 * (AArch64 has no poll).  The kernel's struct termios and its ioctl numbers
 * are asm-generic's (termbits.h, ioctls.h) but on PowerPC, whose
 * asm/termbits.h puts c_cc before c_line, adds the two speeds, and numbers
 * its flags and control characters its own way, and whose ioctl numbers
 * encode the structure's size (_IOR('t', 19, struct termios) for TCGETS,
 * _IOW('t', 21, ...) for TCSETSW, _IOR('t', 104, struct winsize) for
 * TIOCGWINSZ).  The input flags of termbits-common.h are the same on all. */
#if defined(__aarch64__)
enum { SYS_IOCTL = 29, SYS_PPOLL = 73 };
#elif defined(__powerpc__)
enum { SYS_IOCTL = 54, SYS_PPOLL = 281 };
#elif defined(__s390x__)
enum { SYS_IOCTL = 54, SYS_PPOLL = 302 };
#endif

#if defined(__powerpc__)
typedef struct kernel_termios {
    uint32_t iflag;
    uint32_t oflag;
    uint32_t cflag;
    uint32_t lflag;
    unsigned char cc[19];
    unsigned char line;
    uint32_t ispeed;
    uint32_t ospeed;
} kernel_termios;

#define TERMINAL_GET 0x402c7413ul
#define TERMINAL_SET_DRAINED 0x802c7415ul
#define WINDOW_SIZE_GET 0x40087468ul
/* The size a PowerPC ioctl number encodes: 13 bits from bit 16. */
#define IOCTL_SIZE(number) ((number) >> 16 & 0x1fffu)
_Static_assert(IOCTL_SIZE(TERMINAL_GET) == sizeof(kernel_termios), "TCGETS encodes struct termios's size");
_Static_assert(IOCTL_SIZE(TERMINAL_SET_DRAINED) == sizeof(kernel_termios), "TCSETSW encodes struct termios's size");
enum {
    INPUT_XON = 0x200,
    LOCAL_SIGNALS = 0x80,
    LOCAL_CANONICAL = 0x100,
    LOCAL_ECHO = 0x8,
    LOCAL_EXTENDED = 0x400,
    CONTROL_SIZE = 0x300,
    CONTROL_8_BITS = 0x300,
    CONTROL_PARITY = 0x1000,
    CC_MIN = 5,
    CC_TIME = 7
};
#else
typedef struct kernel_termios {
    uint32_t iflag;
    uint32_t oflag;
    uint32_t cflag;
    uint32_t lflag;
    unsigned char line;
    unsigned char cc[19];
} kernel_termios;

#define TERMINAL_GET 0x5401ul
#define TERMINAL_SET_DRAINED 0x5403ul
#define WINDOW_SIZE_GET 0x5413ul
enum {
    INPUT_XON = 0x400,
    LOCAL_SIGNALS = 0x1,
    LOCAL_CANONICAL = 0x2,
    LOCAL_ECHO = 0x8,
    LOCAL_EXTENDED = 0x8000,
    CONTROL_SIZE = 0x30,
    CONTROL_8_BITS = 0x30,
    CONTROL_PARITY = 0x100,
    CC_MIN = 6,
    CC_TIME = 5
};
#endif

enum {
    INPUT_BREAK = 0x2,
    INPUT_PARITY = 0x10,
    INPUT_STRIP = 0x20,
    INPUT_NL_TO_CR = 0x40,
    INPUT_IGNORE_CR = 0x80,
    INPUT_CR_TO_NL = 0x100,
    CC_ERASE = 2,
    POLL_INPUT = 1,
    CLOCK_MONOTONIC_ID = 1
};

_Static_assert(sizeof(kernel_termios) <= sizeof(cob_os_terminal_modes), "cob_os_terminal_modes holds the kernel's termios");

typedef struct kernel_window_size {
    unsigned short rows;
    unsigned short columns;
    unsigned short x_pixels;
    unsigned short y_pixels;
} kernel_window_size;

int cob_os_is_terminal(int fd)
{
    kernel_termios modes;
    return system_call(SYS_IOCTL, fd, (long)TERMINAL_GET, (long)&modes, 0) == 0;
}

int cob_os_terminal_raw(int fd, cob_os_terminal_modes *saved, int *erase)
{
    kernel_termios modes;
    if (system_call(SYS_IOCTL, fd, (long)TERMINAL_GET, (long)&modes, 0) != 0)
        return -1;
    cob_copy(saved->words, &modes, sizeof modes);
    *erase = modes.cc[CC_ERASE];
    modes.iflag &= ~(uint32_t)(INPUT_BREAK | INPUT_CR_TO_NL | INPUT_NL_TO_CR | INPUT_IGNORE_CR | INPUT_PARITY | INPUT_STRIP | INPUT_XON);
    modes.lflag &= ~(uint32_t)(LOCAL_ECHO | LOCAL_CANONICAL | LOCAL_SIGNALS | LOCAL_EXTENDED);
    modes.cflag = (modes.cflag & ~(uint32_t)(CONTROL_SIZE | CONTROL_PARITY)) | CONTROL_8_BITS;
    modes.cc[CC_MIN] = 1;
    modes.cc[CC_TIME] = 0;
    return system_call(SYS_IOCTL, fd, (long)TERMINAL_SET_DRAINED, (long)&modes, 0) == 0 ? 0 : -1;
}

int cob_os_terminal_restore(int fd, const cob_os_terminal_modes *saved)
{
    kernel_termios modes;
    cob_copy(&modes, saved->words, sizeof modes);
    return system_call(SYS_IOCTL, fd, (long)TERMINAL_SET_DRAINED, (long)&modes, 0) == 0 ? 0 : -1;
}

#if defined(__powerpc__)
_Static_assert(IOCTL_SIZE(WINDOW_SIZE_GET) == sizeof(kernel_window_size), "TIOCGWINSZ encodes struct winsize's size");
#endif

int cob_os_terminal_size(int fd, int32_t *rows, int32_t *columns)
{
    kernel_window_size size = { 0, 0, 0, 0 };
    if (system_call(SYS_IOCTL, fd, (long)WINDOW_SIZE_GET, (long)&size, 0) != 0 || size.rows == 0 || size.columns == 0)
        return -1;
    *rows = size.rows;
    *columns = size.columns;
    return 0;
}

int64_t cob_os_read_wait(int fd, void *buffer, size_t size, int32_t milliseconds)
{
    struct {
        int fd;
        short events;
        short revents;
    } wait = { fd, POLL_INPUT, 0 };
    linux_timespec limit = { milliseconds / COB_MS_PER_SECOND, milliseconds % COB_MS_PER_SECOND * (long)COB_NS_PER_MS };
    /* ppoll's fifth argument, the signal set's size, is read only with a
     * signal set, and none is given. */
    long ready = system_call(SYS_PPOLL, (long)&wait, 1, milliseconds < 0 ? 0 : (long)&limit, 0);
    if (ready <= 0)
        return ready < 0 && ready != -LINUX_EINTR ? -1 : 0;
    long got = system_call(SYS_READ, fd, (long)buffer, (long)size, 0);
    if (got < 0)
        return got == -LINUX_EINTR || got == -LINUX_EAGAIN ? 0 : -1;
    return got == 0 ? -1 : got;
}

int64_t cob_os_monotonic_ms(void)
{
    linux_timespec clock = { 0, 0 };
    system_call(SYS_CLOCK_GETTIME, CLOCK_MONOTONIC_ID, (long)&clock, 0, 0);
    return (int64_t)clock.seconds * COB_MS_PER_SECOND + clock.nanoseconds / COB_NS_PER_MS;
}

/* Signals: rt_sigaction with the kernel's struct sigaction (handler, flags,
 * restorer, then a 64-signal mask as longs, signal n at bit n - 1 counted
 * from the first long), the same on every architecture here.  No restorer
 * is given: the kernel returns from a handler through its own trampoline.
 * The signal numbers are the same on all of them too. */
#if defined(__aarch64__)
enum { SYS_KILL = 129, SYS_RT_SIGACTION = 134, SYS_RT_SIGPROCMASK = 135, SYS_GETPID = 172 };
#elif defined(__powerpc__)
enum { SYS_GETPID = 20, SYS_KILL = 37, SYS_RT_SIGACTION = 173, SYS_RT_SIGPROCMASK = 174 };
#elif defined(__s390x__)
enum { SYS_GETPID = 20, SYS_KILL = 37, SYS_RT_SIGACTION = 174, SYS_RT_SIGPROCMASK = 175 };
#endif

enum {
    SIGNAL_HANGUP = 1,
    SIGNAL_INTERRUPT = 2,
    SIGNAL_QUIT = 3,
    SIGNAL_ILLEGAL = 4,
    SIGNAL_ABORT = 6,
    SIGNAL_BUS = 7,
    SIGNAL_FLOATING_POINT = 8,
    SIGNAL_SEGMENTATION = 11,
    SIGNAL_TERMINATE = 15,
    SIGNAL_COUNT = 64,
    SIGNAL_MASK_BITS = 8 * sizeof(unsigned long),
    SIGNAL_MASK_WORDS = SIGNAL_COUNT / SIGNAL_MASK_BITS,
    SIGNAL_UNBLOCK = 1
};

#define SIGNAL_IGNORE ((void (*)(int))1)
#define ACTION_RESET_ON_ENTRY 0x80000000ul

typedef struct kernel_sigaction {
    void (*handler)(int);
    unsigned long flags;
    void (*restorer)(void);
    unsigned long mask[SIGNAL_MASK_WORDS];
} kernel_sigaction;

static const int fatal_signals[] = { SIGNAL_HANGUP, SIGNAL_INTERRUPT, SIGNAL_QUIT, SIGNAL_TERMINATE, SIGNAL_ILLEGAL,
                                     SIGNAL_ABORT, SIGNAL_FLOATING_POINT, SIGNAL_SEGMENTATION, SIGNAL_BUS };
enum { FATAL_SIGNALS = sizeof fatal_signals / sizeof fatal_signals[0] };

static void (*volatile fatal_handler)(void);
/* The actions the signals had before the handler took them (a signal the
 * program inherited ignored is left so). */
static kernel_sigaction previous[FATAL_SIGNALS];
static volatile int taken[FATAL_SIGNALS];

static void mask_add(unsigned long *mask, int signal_number)
{
    mask[(signal_number - 1) / SIGNAL_MASK_BITS] |= 1ul << (signal_number - 1) % SIGNAL_MASK_BITS;
}

static long set_action(int signal_number, const kernel_sigaction *action, kernel_sigaction *old)
{
    return system_call(SYS_RT_SIGACTION, signal_number, (long)action, (long)old, sizeof previous[0].mask);
}

/* The handler, then the action the signal had before put back and the
 * signal sent again: the kernel blocks it while this runs, so it is
 * unblocked for the action (the default one ends the program here). */
static void on_fatal(int signal_number)
{
    void (*handler)(void) = fatal_handler;
    fatal_handler = 0;
    if (handler)
        handler();
    for (size_t i = 0; i < FATAL_SIGNALS; i++)
        if (fatal_signals[i] == signal_number && taken[i]) {
            set_action(signal_number, &previous[i], 0);
            taken[i] = 0;
        }
    unsigned long unblock[SIGNAL_MASK_WORDS] = { 0 };
    mask_add(unblock, signal_number);
    system_call(SYS_KILL, system_call(SYS_GETPID, 0, 0, 0, 0), signal_number, 0, 0);
    system_call(SYS_RT_SIGPROCMASK, SIGNAL_UNBLOCK, (long)unblock, 0, sizeof unblock);
}

void cob_os_on_fatal_signal(void (*handler)(void))
{
    fatal_handler = handler;
    for (size_t i = 0; i < FATAL_SIGNALS; i++) {
        if (!handler) {
            if (taken[i])
                set_action(fatal_signals[i], &previous[i], 0);
            taken[i] = 0;
            continue;
        }
        if (taken[i] || set_action(fatal_signals[i], 0, &previous[i]) != 0 || previous[i].handler == SIGNAL_IGNORE)
            continue;
        kernel_sigaction action = { on_fatal, ACTION_RESET_ON_ENTRY, 0, { 0 } };
        /* The other signals wait while the handler runs: it puts the terminal back once. */
        for (size_t k = 0; k < FATAL_SIGNALS; k++)
            mask_add(action.mask, fatal_signals[k]);
        taken[i] = set_action(fatal_signals[i], &action, 0) == 0;
    }
}

const cob_os_console *cob_os_console_device(void)
{
    return NULL;
}
