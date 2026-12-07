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

/* cob_os_open flags. */
enum {
    COB_OS_READ = 1,
    COB_OS_WRITE = 2,
    COB_OS_CREATE = 4,
    COB_OS_TRUNCATE = 8,
    COB_OS_APPEND = 16
};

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

/* A descriptor, or -1. */
int cob_os_open(const char *path, int flags);
/* Bytes transferred, 0 at end of file, -1 on error. */
int64_t cob_os_read(int fd, void *buffer, size_t size);
int64_t cob_os_write(int fd, const void *buffer, size_t size);
/* The new offset, or -1. */
int64_t cob_os_seek(int fd, int64_t offset, int origin);
int cob_os_close(int fd);
/* 0 on success. */
int cob_os_remove(const char *path);
int cob_os_exists(const char *path);
/* The command's exit status, or -1 when it cannot run (or the environment
 * runs no commands). */
int cob_os_system(const char *command);
/* Zero-filled memory, or NULL. */
void *cob_os_alloc(size_t size);
void cob_os_free(void *memory);
/* The current local time (UTC where the environment has no time zone). */
void cob_os_local_time(cob_os_time *now);
_Noreturn void cob_os_exit(int status);

#endif
