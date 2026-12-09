/* Operating-system services for hosted POSIX C environments. */
#define _POSIX_C_SOURCE 200809L
/* off_t of 64 bits on 32-bit hosts: files of 2 GiB or more. */
#define _FILE_OFFSET_BITS 64
#include "os.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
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
    if (flags & COB_OS_EXCLUSIVE)
        mode |= O_EXCL;
    int fd = open(path, mode, 0666);
    struct stat status;
    if (fd >= 0 && fstat(fd, &status) == 0 && S_ISDIR(status.st_mode)) {
        close(fd);
        errno = EISDIR;
        return -1;
    }
    return fd;
}

int cob_os_file_id(const char *path, uint64_t *device, uint64_t *inode)
{
    struct stat status;
    if (stat(path, &status) != 0)
        return -1;
    *device = (uint64_t)status.st_dev;
    *inode = (uint64_t)status.st_ino;
    return 0;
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
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
            return written < 0 && (errno == ENOSPC || errno == EFBIG) ? COB_OS_FULL : -1;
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
    now->centisecond = (int)(clock.tv_nsec / COB_NS_PER_CENTISECOND);
}

_Noreturn void cob_os_exit(int status)
{
    exit(status);
}

_Static_assert(sizeof(struct termios) <= sizeof(cob_os_terminal_modes), "cob_os_terminal_modes holds a struct termios");

int cob_os_is_terminal(int fd)
{
    return isatty(fd);
}

int cob_os_terminal_raw(int fd, cob_os_terminal_modes *saved, int *erase)
{
    struct termios modes;
    if (tcgetattr(fd, &modes) != 0)
        return -1;
    memcpy(saved->words, &modes, sizeof modes);
    *erase = modes.c_cc[VERASE];
    modes.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL | INLCR | IGNCR | INPCK | ISTRIP | IXON);
    modes.c_lflag &= ~(tcflag_t)(ECHO | ICANON | ISIG | IEXTEN);
    modes.c_cflag = (modes.c_cflag & ~(tcflag_t)(CSIZE | PARENB)) | CS8;
    modes.c_cc[VMIN] = 1;
    modes.c_cc[VTIME] = 0;
    return tcsetattr(fd, TCSADRAIN, &modes) == 0 ? 0 : -1;
}

int cob_os_terminal_restore(int fd, const cob_os_terminal_modes *saved)
{
    struct termios modes;
    memcpy(&modes, saved->words, sizeof modes);
    return tcsetattr(fd, TCSADRAIN, &modes) == 0 ? 0 : -1;
}

int cob_os_terminal_size(int fd, int32_t *rows, int32_t *columns)
{
    struct winsize size;
    if (ioctl(fd, TIOCGWINSZ, &size) != 0 || size.ws_row == 0 || size.ws_col == 0)
        return -1;
    *rows = size.ws_row;
    *columns = size.ws_col;
    return 0;
}

int64_t cob_os_read_wait(int fd, void *buffer, size_t size, int32_t milliseconds)
{
    struct pollfd wait = { .fd = fd, .events = POLLIN };
    int ready = poll(&wait, 1, milliseconds < 0 ? -1 : milliseconds);
    if (ready <= 0)
        return ready < 0 && errno != EINTR ? -1 : 0;
    ssize_t got = read(fd, buffer, size);
    if (got < 0)
        return errno == EINTR || errno == EAGAIN ? 0 : -1;
    return got == 0 ? -1 : got;
}

int64_t cob_os_monotonic_ms(void)
{
    struct timespec clock;
    clock_gettime(CLOCK_MONOTONIC, &clock);
    return (int64_t)clock.tv_sec * COB_MS_PER_SECOND + clock.tv_nsec / COB_NS_PER_MS;
}

static void (*volatile fatal_handler)(void);

static const int fatal_signals[] = { SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGILL, SIGABRT, SIGFPE, SIGSEGV, SIGBUS };
enum { FATAL_SIGNALS = sizeof fatal_signals / sizeof fatal_signals[0] };

/* The actions the signals had before the handler took them (a signal the
 * program inherited ignored, under nohup or in the background, is left so). */
static struct sigaction previous[FATAL_SIGNALS];
static volatile sig_atomic_t taken[FATAL_SIGNALS];

/* The handler, then the signal again with the action it had before: a
 * handler installed earlier, or the default action.  The signal is blocked
 * while this runs, so the one raised here comes after it returns. */
static void on_fatal(int signal_number)
{
    int saved_errno = errno;
    void (*handler)(void) = fatal_handler;
    fatal_handler = NULL;
    if (handler)
        handler();
    for (size_t i = 0; i < FATAL_SIGNALS; i++)
        if (fatal_signals[i] == signal_number && taken[i]) {
            sigaction(signal_number, &previous[i], NULL);
            taken[i] = 0;
        }
    raise(signal_number);
    errno = saved_errno;
}

void cob_os_on_fatal_signal(void (*handler)(void))
{
    fatal_handler = handler;
    for (size_t i = 0; i < FATAL_SIGNALS; i++) {
        if (!handler) {
            if (taken[i])
                sigaction(fatal_signals[i], &previous[i], NULL);
            taken[i] = 0;
            continue;
        }
        if (taken[i] || sigaction(fatal_signals[i], NULL, &previous[i]) != 0 || previous[i].sa_handler == SIG_IGN)
            continue;
        struct sigaction action;
        memset(&action, 0, sizeof action);
        /* The other signals wait while the handler runs: it puts the terminal back once. */
        sigemptyset(&action.sa_mask);
        for (size_t k = 0; k < FATAL_SIGNALS; k++)
            sigaddset(&action.sa_mask, fatal_signals[k]);
        action.sa_handler = on_fatal;
        action.sa_flags = SA_RESETHAND;
        taken[i] = sigaction(fatal_signals[i], &action, NULL) == 0;
    }
}

const cob_os_console *cob_os_console_device(void)
{
    return NULL;
}
