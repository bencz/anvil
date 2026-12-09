/* The fatal-signal handler of the operating-system layer (os.h), hosted
 * and freestanding: tests/run_tests.sh ends this program with SIGTERM once
 * it says it waits, and the handler must run before the signal's default
 * action ends the program. */
#include "../../coblib/cob_internal.h"

enum { WAIT_LIMIT_MS = 20000, POLL_MS = 100 };

static void say(const char *text)
{
    cob_os_write(COB_OS_STDOUT, text, cob_strlen(text));
}

static void handler(void)
{
    say("handler ran\n");
}

int main(void)
{
    cob_os_on_fatal_signal(handler);
    say("waiting\n");
    int64_t deadline = cob_os_monotonic_ms() + WAIT_LIMIT_MS;
    char byte;
    while (cob_os_monotonic_ms() < deadline)
        cob_os_read_wait(COB_OS_STDIN, &byte, 1, POLL_MS);
    say("no signal came\n");
    return 1;
}
