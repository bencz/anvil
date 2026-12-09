/* coblib unit checks of the operating-system layer: files past 2 GiB and
 * their offsets, and the fatal-signal handler run before a handler the
 * program had installed.  fatal_signal.c checks the handler with a signal
 * from outside. */
#include "../../coblib/cob_internal.h"

#include <signal.h>

static int failures;

static void say(const char *text)
{
    cob_os_write(COB_OS_STDOUT, text, cob_strlen(text));
}

static void check(bool condition, const char *what)
{
    if (!condition) {
        say("FAIL: ");
        say(what);
        say("\n");
        failures++;
    }
}

/* An offset past 2 GiB: a sparse file of that size written, read and measured. */
static void test_large_file(void)
{
    static const char name[] = "os-large.dat";
    const int64_t far = INT64_C(3) << 30;
    int fd = cob_os_open(name, COB_OS_READ | COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE);
    check(fd >= 0, "a file to grow past 2 GiB");
    if (fd < 0)
        return;
    check(cob_os_seek(fd, far, COB_OS_SEEK_SET) == far, "a seek to 3 GiB");
    check(cob_os_write(fd, "Z", 1) == 1, "a byte written there");
    check(cob_os_seek(fd, 0, COB_OS_SEEK_END) == far + 1, "the file's size past 2 GiB");
    char byte = 0;
    check(cob_os_seek(fd, far, COB_OS_SEEK_SET) == far && cob_os_read(fd, &byte, 1) == 1 && byte == 'Z', "the byte read back");
    cob_os_close(fd);
    cob_os_remove(name);
}

/* A directory is not opened as a file; an exclusive creation refuses a file that exists. */
static void test_open_rules(void)
{
    check(cob_os_open(".", COB_OS_READ) < 0, "no descriptor for a directory");
    static const char name[] = "os-exclusive.dat";
    cob_os_remove(name);
    int fd = cob_os_open(name, COB_OS_WRITE | COB_OS_CREATE | COB_OS_EXCLUSIVE);
    check(fd >= 0, "an exclusive creation");
    if (fd >= 0)
        cob_os_close(fd);
    check(cob_os_open(name, COB_OS_WRITE | COB_OS_CREATE | COB_OS_EXCLUSIVE) < 0, "a second exclusive creation refused");
    uint64_t device;
    uint64_t inode;
    uint64_t device2;
    uint64_t inode2;
    check(cob_os_file_id(name, &device, &inode) == 0 && cob_os_file_id("./os-exclusive.dat", &device2, &inode2) == 0 && device == device2 &&
              inode == inode2,
          "two names of one file, one identity");
    cob_os_remove(name);
    check(cob_os_file_id(name, &device, &inode) < 0, "no identity for a file that does not exist");
}

static volatile sig_atomic_t ours_ran;
static volatile sig_atomic_t previous_ran;

static void previous_handler(int signal_number)
{
    (void)signal_number;
    previous_ran = ours_ran;
}

static void our_handler(void)
{
    ours_ran = 1;
}

static void test_fatal_signal_chain(void)
{
    signal(SIGTERM, previous_handler);
    cob_os_on_fatal_signal(our_handler);
    raise(SIGTERM);
    check(ours_ran, "the handler ran on SIGTERM");
    check(previous_ran, "the handler installed before ran after it");
    cob_os_on_fatal_signal(NULL);
    signal(SIGTERM, SIG_DFL);
}

int main(void)
{
    test_large_file();
    test_open_rules();
    test_fatal_signal_chain();
    say(failures ? "os unit checks failed\n" : "os unit checks passed\n");
    return failures != 0;
}
