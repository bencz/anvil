/* Operating-system services for hosted POSIX C environments. */
#define _POSIX_C_SOURCE 200809L
#include "os.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

int cob_os_open(const char *path, int flags)
{
    int mode = O_RDONLY;
    if ((flags & COB_OS_READ) && (flags & COB_OS_WRITE))
        mode = O_RDWR;
    else if (flags & COB_OS_WRITE)
        mode = O_WRONLY;
    if (flags & COB_OS_CREATE)
        mode |= O_CREAT;
    if (flags & COB_OS_TRUNCATE)
        mode |= O_TRUNC;
    if (flags & COB_OS_APPEND)
        mode |= O_APPEND;
    return open(path, mode, 0666);
}

int64_t cob_os_read(int fd, void *buffer, size_t size)
{
    return read(fd, buffer, size);
}

int64_t cob_os_write(int fd, const void *buffer, size_t size)
{
    const char *data = buffer;
    size_t done = 0;
    while (done < size) {
        ssize_t written = write(fd, data + done, size - done);
        if (written <= 0)
            return done ? (int64_t)done : -1;
        done += (size_t)written;
    }
    return (int64_t)done;
}

int64_t cob_os_seek(int fd, int64_t offset, int origin)
{
    static const int origins[] = { [COB_OS_SEEK_SET] = SEEK_SET, [COB_OS_SEEK_CUR] = SEEK_CUR, [COB_OS_SEEK_END] = SEEK_END };
    return lseek(fd, (off_t)offset, origins[origin]);
}

int cob_os_close(int fd)
{
    return close(fd);
}

int cob_os_remove(const char *path)
{
    return unlink(path);
}

int cob_os_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

int cob_os_system(const char *command)
{
    return system(command);
}

void *cob_os_alloc(size_t size)
{
    return calloc(1, size);
}

void cob_os_free(void *memory)
{
    free(memory);
}

void cob_os_local_time(cob_os_time *now)
{
    struct timespec clock;
    clock_gettime(CLOCK_REALTIME, &clock);
    struct tm local;
    localtime_r(&clock.tv_sec, &local);
    now->year = local.tm_year + 1900;
    now->month = local.tm_mon + 1;
    now->day = local.tm_mday;
    now->hour = local.tm_hour;
    now->minute = local.tm_min;
    now->second = local.tm_sec;
    now->centisecond = (int)(clock.tv_nsec / 10000000);
}

_Noreturn void cob_os_exit(int status)
{
    exit(status);
}
