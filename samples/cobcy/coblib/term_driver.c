/* The drivers (term.h, docs/SCREEN.md): which one is in use, when it opens
 * and ends, the device's I/O they share, and the Dump and Stream drivers.
 * The VT driver is term_vt.c's, the Console driver term_console.c's. */
#include "term.h"
#include "cob_screen.h"

static cob_os_terminal_modes saved_modes;
static bool modes_saved;

static int64_t standard_read(void *context, void *buffer, size_t size, int32_t milliseconds)
{
    (void)context;
    return cob_os_read_wait(COB_OS_STDIN, buffer, size, milliseconds);
}

static void standard_write(void *context, const char *bytes, size_t size)
{
    (void)context;
    cob_os_write(COB_OS_STDOUT, bytes, size);
}

static int standard_is_terminal(void *context)
{
    (void)context;
    return cob_os_is_terminal(COB_OS_STDIN) && cob_os_is_terminal(COB_OS_STDOUT);
}

static int standard_raw(void *context, int *erase)
{
    (void)context;
    if (cob_os_terminal_raw(COB_OS_STDIN, &saved_modes, erase) != 0)
        return -1;
    modes_saved = true;
    return 0;
}

static void standard_restore(void *context)
{
    (void)context;
    if (modes_saved)
        cob_os_terminal_restore(COB_OS_STDIN, &saved_modes);
    modes_saved = false;
}

static int standard_size(void *context, int32_t *rows, int32_t *columns)
{
    (void)context;
    return cob_os_terminal_size(COB_OS_STDOUT, rows, columns);
}

static const cob_term_io standard_io = {
    standard_read, standard_write, standard_is_terminal, standard_raw, standard_restore, standard_size, NULL,
};

static struct {
    const cob_term_io *io;
    const cob_os_console *console;
    int32_t choice;
    const cob_term_driver *driver;
    int32_t bells;
} term = { &standard_io, NULL, COB_SCREEN_DRIVER_AUTO, NULL, 0 };

void cob_term_set_io(const cob_term_io *io)
{
    term.io = io ? io : &standard_io;
}

void cob_term_set_console(const cob_os_console *console)
{
    term.console = console;
}

const cob_os_console *cob_term_console_in_use(void)
{
    return term.console ? term.console : cob_os_console_device();
}

const cob_term_io *cob_term_io_in_use(void)
{
    return term.io;
}

/* The bytes for the device kept until they are written at once. */
enum { OUTPUT_BUFFER = 4096 };

static struct {
    char bytes[OUTPUT_BUFFER];
    size_t length;
} output;

void cob_term_flush(void)
{
    cob_console_flush();
    if (output.length)
        term.io->write(term.io->context, output.bytes, output.length);
    output.length = 0;
}

void cob_term_out(const char *bytes, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (output.length == sizeof output.bytes)
            cob_term_flush();
        output.bytes[output.length++] = bytes[i];
    }
}

/* A character as a terminal is to show it: a C0 control as the picture DOS
 * showed for it (CP437's glyphs, 0 a blank), DEL as U+2302 and a C1
 * control (which a terminal would obey) as U+FFFD. */
uint32_t cob_term_shown(uint32_t ch)
{
    static const uint16_t controls[32] = {
        0x0020, 0x263A, 0x263B, 0x2665, 0x2666, 0x2663, 0x2660, 0x2022, 0x25D8, 0x25CB, 0x25D9,
        0x2642, 0x2640, 0x266A, 0x266B, 0x263C, 0x25BA, 0x25C4, 0x2195, 0x203C, 0x00B6, 0x00A7,
        0x25AC, 0x21A8, 0x2191, 0x2193, 0x2192, 0x2190, 0x221F, 0x2194, 0x25B2, 0x25BC,
    };
    if (ch < 0x20)
        return controls[ch];
    if (ch == 0x7F)
        return 0x2302;
    if (ch >= 0x80 && ch <= 0x9F)
        return 0xFFFD;
    return ch;
}

/* The console's input read ahead before the screen opened: the first keys. */
static struct {
    unsigned char bytes[COB_TERM_READ_AHEAD];
    size_t length;
    size_t start;
} ahead;

static int64_t device_input(void *buffer, size_t size, int32_t milliseconds)
{
    return term.io->read(term.io->context, buffer, size, milliseconds);
}

int64_t cob_term_input(const cob_term_driver *driver, void *buffer, size_t size, int32_t milliseconds)
{
    if (ahead.start < ahead.length) {
        size_t count = ahead.length - ahead.start < size ? ahead.length - ahead.start : size;
        cob_copy(buffer, ahead.bytes + ahead.start, count);
        ahead.start += count;
        return (int64_t)count;
    }
    if (driver->input)
        return driver->input(buffer, size, milliseconds);
    return driver->events ? 0 : -1;
}

bool cob_term_ahead_waiting(void)
{
    return ahead.start < ahead.length;
}

static void dump_write(void *context, const char *text, size_t length)
{
    (void)context;
    cob_term_out(text, length);
}

static void dump_screen(void)
{
    cob_term_dump(dump_write, NULL);
    cob_term_flush();
}

/* The Dump driver: the model written as text when the program ends and at
 * each form feed of the input; keys from the standard input as a stream. */
static const cob_term_driver dump_driver = {
    false, true, NULL, NULL, NULL, device_input, NULL, dump_screen, NULL, dump_screen, NULL,
};

/* The Stream driver: before each wait for a key and at the end, the rows
 * changed since, those that are not blank, as lines of text (trailing
 * blanks left out). */
static void stream_show(bool force)
{
    if (!force)
        return;
    int32_t rows;
    int32_t columns;
    cob_term_size(&rows, &columns);
    uint8_t *changed = cob_alloc((size_t)rows);
    cob_term_take_changes(changed, rows);
    for (int32_t r = 0; r < rows; r++) {
        if (!changed[r])
            continue;
        const cob_term_cell *cells = cob_term_row(r);
        int32_t end = columns;
        while (end > 0 && cells[end - 1].ch == ' ' && !cells[end - 1].mark)
            end--;
        for (int32_t c = 0; c < end; c++) {
            char bytes[8];
            size_t length = 0;
            if (cells[c].part == COB_CELL_WIDE_SECOND)
                continue;
            length += cob_utf8_encode(cob_term_shown(cells[c].ch), bytes);
            if (cells[c].mark)
                length += cob_utf8_encode(cells[c].mark, bytes + length);
            cob_term_out(bytes, length);
        }
        if (end)
            cob_term_out("\n", 1);
    }
    cob_free(changed);
    cob_term_flush();
}

static void stream_end(void)
{
    stream_show(true);
}

static const cob_term_driver stream_driver = {
    false, false, NULL, stream_show, NULL, device_input, NULL, NULL, NULL, stream_end, NULL,
};

void cob_screen_driver(int32_t kind)
{
    term.choice = kind;
}

/* Whether the screen opens on a console of cells (the Console driver): with
 * AUTO, when there is one (it is tried first). */
static bool on_console(void)
{
    return term.choice == COB_SCREEN_DRIVER_CONSOLE || (term.choice == COB_SCREEN_DRIVER_AUTO && cob_term_console_in_use());
}

/* Whether the screen opens on a terminal (the VT driver). */
static bool on_terminal(void)
{
    return term.choice == COB_SCREEN_DRIVER_VT || (term.choice == COB_SCREEN_DRIVER_AUTO && term.io->is_terminal(term.io->context));
}

void cob_term_open(void)
{
    if (term.driver)
        return;
    cob_console_flush();
    ahead.length = cob_console_take_input(ahead.bytes, sizeof ahead.bytes);
    ahead.start = 0;
    /* The drivers wanted, in order: the first that opens is had. */
    const cob_term_driver *wanted[3];
    size_t count = 0;
    if (on_console())
        wanted[count++] = &cob_term_console_driver;
    if (on_terminal())
        wanted[count++] = &cob_term_vt_driver;
    else if (term.choice == COB_SCREEN_DRIVER_DUMP)
        wanted[count++] = &dump_driver;
    wanted[count++] = &stream_driver;
    const cob_term_driver *want = NULL;
    for (size_t i = 0; !want; i++)
        if (!wanted[i]->open || wanted[i]->open())
            want = wanted[i];
    term.driver = want;
    term.bells = 0;
    cob_terminal = &cob_term_console;
}

const cob_term_driver *cob_term_driver_in_use(void)
{
    cob_term_open();
    return term.driver;
}

void cob_term_extent(int32_t *rows, int32_t *columns)
{
    const cob_os_console *console = cob_term_console_in_use();
    if (!term.driver && on_console() && console && console->size(console->context, rows, columns) == 0 && *rows > 0 && *columns > 0)
        return;
    if (!term.driver && on_terminal() && term.io->size(term.io->context, rows, columns) == 0 && *rows > 0 && *columns > 0)
        return;
    cob_term_size(rows, columns);
}

void cob_term_end(void)
{
    static bool ending;
    const cob_term_driver *driver = term.driver;
    if (!driver)
        return;
    if (ending) {
        /* A run-time error while the driver ends: the device given back as it can be. */
        if (driver->abandon)
            driver->abandon();
        return;
    }
    ending = true;
    if (driver->end)
        driver->end();
    ending = false;
    cob_terminal = NULL;
    term.driver = NULL;
    cob_term_drop_events();
}

void cob_term_refresh(bool force)
{
    if (term.driver && term.driver->show && (force || !cob_term_hold(0)))
        term.driver->show(force);
}

void cob_term_bell(void)
{
    cob_term_open();
    term.bells++;
    if (term.driver->bell)
        term.driver->bell();
}

int32_t cob_term_bells(void)
{
    return term.bells;
}

bool cob_term_resized(int32_t rows, int32_t columns)
{
    if (!cob_term_set_size(rows, columns))
        return false;
    cob_term_post_key(COB_KEY_RESIZE);
    return true;
}
