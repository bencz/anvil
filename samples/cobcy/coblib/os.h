/* The operating-system services coblib uses, implemented once for hosted C
 * environments (os_posix.c) and once for freestanding Linux programs that
 * make system calls directly (os_linux.c).  The rest of coblib uses only
 * these and the freestanding C headers. */
#ifndef COB_OS_H
#define COB_OS_H

#include <stddef.h>
#include <stdint.h>

enum {
    COB_OS_STDIN = 0,
    COB_OS_STDOUT = 1,
    COB_OS_STDERR = 2
};

/* cob_os_open flags (COB_OS_EXCLUSIVE with COB_OS_CREATE: the file must not exist yet). */
enum {
    COB_OS_READ = 1,
    COB_OS_WRITE = 2,
    COB_OS_CREATE = 4,
    COB_OS_TRUNCATE = 8,
    COB_OS_APPEND = 16,
    COB_OS_EXCLUSIVE = 32
};

/* The units of the clocks: a second's milliseconds, a millisecond's and a centisecond's nanoseconds. */
enum { COB_MS_PER_SECOND = 1000, COB_NS_PER_MS = 1000000, COB_NS_PER_CENTISECOND = 10000000 };

/* cob_os_seek origins. */
enum {
    COB_OS_SEEK_SET = 0,
    COB_OS_SEEK_CUR = 1,
    COB_OS_SEEK_END = 2
};

typedef struct cob_os_time {
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    int centisecond;
} cob_os_time;

/* A descriptor, or -1 (also for a directory, which no file statement reads or writes).  Files of 2 GiB or more
 * open on 32-bit targets too. */
int cob_os_open(const char *path, int flags);
/* Bytes transferred, 0 at end of file, -1 on error. */
int64_t cob_os_read(int fd, void *buffer, size_t size);
/* All `size` bytes written: `size`; COB_OS_FULL when the device or the file
 * has no room for them (ENOSPC, EFBIG), -1 after another error. */
enum { COB_OS_FULL = -2 };
int64_t cob_os_write(int fd, const void *buffer, size_t size);
/* The new offset, or -1. */
int64_t cob_os_seek(int fd, int64_t offset, int origin);
int cob_os_close(int fd);
/* 0 on success. */
int cob_os_remove(const char *path);
int cob_os_exists(const char *path);
/* A file's identity, the same for each of its names: its device and inode; -1 when it does not exist. */
int cob_os_file_id(const char *path, uint64_t *device, uint64_t *inode);
/* An offset as the high and low 32-bit halves a 32-bit system call takes (two's complement for a negative one). */
static inline void cob_split_offset(int64_t offset, uint32_t *high, uint32_t *low)
{
    *high = (uint32_t)((uint64_t)offset >> 32);
    *low = (uint32_t)offset;
}
/* The command's exit status, or -1 when it cannot run (or the environment
 * runs no commands). */
int cob_os_system(const char *command);
/* Zero-filled memory, or NULL. */
void *cob_os_alloc(size_t size);
void cob_os_free(void *memory);
/* The current local time (UTC where the environment has no time zone). */
void cob_os_local_time(cob_os_time *now);
_Noreturn void cob_os_exit(int status);

/* A terminal's modes as the system keeps them, saved to be put back (the
 * screen's VT driver, term_vt.c). */
typedef struct cob_os_terminal_modes {
    uint64_t words[16];
} cob_os_terminal_modes;

/* Whether `fd` is a terminal. */
int cob_os_is_terminal(int fd);
/* The modes of terminal `fd` saved into `saved`, then its input made raw:
 * each byte as typed, at once, without echo, signals, flow control or the
 * carriage return translated (the output's processing kept); the byte its
 * Backspace sends (the erase character) into *erase.  0 on success, -1 when
 * `fd` is no terminal. */
int cob_os_terminal_raw(int fd, cob_os_terminal_modes *saved, int *erase);
/* The modes `saved` put back, once the output written has drained. */
int cob_os_terminal_restore(int fd, const cob_os_terminal_modes *saved);
/* The terminal's size; 0 on success, -1 when it tells none. */
int cob_os_terminal_size(int fd, int32_t *rows, int32_t *columns);
/* Waits up to `milliseconds` (negative: without a limit) for input on `fd`,
 * then reads what is there: the bytes read, 0 when none came in time (or a
 * signal came), -1 at the end of the input or on an error. */
int64_t cob_os_read_wait(int fd, void *buffer, size_t size, int32_t milliseconds);
/* A clock that only moves forward, in milliseconds. */
int64_t cob_os_monotonic_ms(void);
/* `handler` (NULL: none) runs when a signal ends the program (a hangup, an
 * interrupt or termination from outside, a fault), before the action the
 * signal had (a handler installed before, or the default; an ignored
 * signal stays ignored): it may only write and put a terminal's modes
 * back.  The freestanding layer handles no signal. */
void cob_os_on_fatal_signal(void (*handler)(void));

#endif
