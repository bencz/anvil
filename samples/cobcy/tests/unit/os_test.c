/* coblib unit checks of the operating-system layer: the memory of the
 * freestanding layer filled to its last byte and given back in any order,
 * files past 2 GiB and their offsets, and (hosted only: a freestanding
 * program has no C library to install a handler of its own) the signal
 * handler run before a handler the program had installed.  fatal_signal.c
 * checks the handler of both layers with a signal from outside. */
#include "../../coblib/cob_internal.h"

#if __STDC_HOSTED__
#include <signal.h>
#endif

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

/* A memory larger than any fixed arena of the freestanding layer: a layer
 * that gives this much allocates from the system. */
enum { SEARCH_LIMIT = 64 << 20 };

/* With the largest block that fits taken, the memory is full: one byte more
 * is refused, and freeing the block gives the space back. */
static void test_memory_full(void)
{
    size_t fits = 0;
    size_t refused = SEARCH_LIMIT;
    while (refused - fits > 1) {
        size_t middle = fits + (refused - fits) / 2;
        void *block = cob_os_alloc(middle);
        if (block) {
            cob_os_free(block);
            fits = middle;
        } else
            refused = middle;
    }
    if (refused == SEARCH_LIMIT)
        return;
    void *largest = cob_os_alloc(fits);
    check(largest != NULL, "the largest block");
    check(cob_os_alloc(1) == NULL, "one byte more when the memory is full");
    cob_os_free(largest);
    void *again = cob_os_alloc(fits);
    check(again != NULL, "the largest block again after it was freed");
    cob_os_free(again);

    /* A block freed under another comes back once the one above it is freed too. */
    unsigned char *lower = cob_os_alloc(fits / 2);
    unsigned char *upper = cob_os_alloc(1);
    check(lower && upper, "two blocks");
    cob_os_free(lower);
    check(cob_os_alloc(fits / 2) == NULL, "the lower block's room held while the upper one lives");
    cob_os_free(upper);
    unsigned char *reused = cob_os_alloc(fits / 2);
    check(reused == lower, "both blocks' room back once the upper one is freed");
    cob_os_free(reused);
}

/* An offset past 2 GiB: its halves, and a sparse file of that size written, read and measured. */
static void test_large_file(void)
{
    uint32_t high;
    uint32_t low;
    cob_split_offset(INT64_C(0x123456789), &high, &low);
    check(high == 1 && low == 0x23456789, "an offset's halves");
    cob_split_offset(-1, &high, &low);
    check(high == UINT32_MAX && low == UINT32_MAX, "a negative offset's halves");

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

#if __STDC_HOSTED__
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
#endif

int main(void)
{
    test_memory_full();
    test_large_file();
    test_open_rules();
#if __STDC_HOSTED__
    test_fatal_signal_chain();
#endif
    say(failures ? "os unit checks failed\n" : "os unit checks passed\n");
    return failures != 0;
}
