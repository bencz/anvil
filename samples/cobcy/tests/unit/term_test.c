/* Unit checks of coblib's screen runtime (docs/SCREEN.md): the model, the
 * key decoder, the Dump, Stream, VT and Console drivers and the COBOL
 * DISPLAY and ACCEPT, through the API with scripted input and captured
 * output (a fake device installed with cob_term_set_io, a fake console with
 * cob_term_set_console).  It reports through coblib's own console, so the
 * same program runs hosted and freestanding. */
#include "../../coblib/term.h"
#include "../../coblib/cob_screen.h"

#if __STDC_HOSTED__
#include <signal.h>
#endif

static int failures;

/* The attributes of the screen fields and of the items they show (cob.h). */
#define ATTR(type, digits, scale, flags, picture) { (type), (digits), (scale), (flags), '$', (picture) }
static const cob_attr alnum = ATTR(COB_TYPE_ALPHANUMERIC, 0, 0, 0, NULL);
static const cob_attr edit_minus_zz9 = ATTR(COB_TYPE_NUMERIC_EDITED, 3, 0, COB_FLAG_SIGNED, "-zz9");
static const cob_attr edit_zz9_99 = ATTR(COB_TYPE_NUMERIC_EDITED, 5, 2, 0, "zz9.99");
static const cob_attr edit_zz9 = ATTR(COB_TYPE_NUMERIC_EDITED, 3, 0, 0, "zz9");
static const cob_attr edit_minus_z9_99 = ATTR(COB_TYPE_NUMERIC_EDITED, 4, 2, COB_FLAG_SIGNED, "-z9.99");
static const cob_attr edit_9990 = ATTR(COB_TYPE_NUMERIC_EDITED, 3, 0, 0, "9990");
static const cob_attr u9_3 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 3, 0, 0, NULL);
static const cob_attr s9_3 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 3, 0, COB_FLAG_SIGNED, NULL);
static const cob_attr u9_3v99 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 5, 2, 0, NULL);
static const cob_attr s9_2v99 = ATTR(COB_TYPE_NUMERIC_DISPLAY, 4, 2, COB_FLAG_SIGNED, NULL);

static void say(const char *text)
{
    cob_os_write(COB_OS_STDOUT, text, cob_strlen(text));
}

static void say_bytes(const char *text, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == 0x1B)
            say("\\e");
        else if (c == '\n')
            say("\\n\n");
        else if (c == '\a')
            say("\\a");
        else
            cob_os_write(COB_OS_STDOUT, text + i, 1);
    }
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

static bool same_bytes(const char *a, size_t a_length, const char *b, size_t b_length)
{
    if (a_length != b_length)
        return false;
    for (size_t i = 0; i < a_length; i++)
        if (a[i] != b[i])
            return false;
    return true;
}

static void check_text(const char *got, size_t got_length, const char *expected, const char *what)
{
    size_t expected_length = cob_strlen(expected);
    if (same_bytes(got, got_length, expected, expected_length))
        return;
    say("FAIL: ");
    say(what);
    say("\n--- expected\n");
    say_bytes(expected, expected_length);
    say("\n--- got\n");
    say_bytes(got, got_length);
    say("\n");
    failures++;
}

/* The fake device: input from segments (a NULL one is a wait that times
 * out; after the last the input has ended), output captured, a size and
 * whether it is a terminal. */
typedef struct segment {
    const char *text;
    size_t length;
} segment;

#define SEG(text) { text, sizeof text - 1 }
#define PAUSE { NULL, 0 }

enum { CAPTURE_SIZE = 1 << 16 };

static struct {
    const segment *segments;
    int count;
    int next;
    size_t offset;
    char captured[CAPTURE_SIZE];
    size_t captured_length;
    int terminal;
    int32_t rows;
    int32_t columns;
    int raw_calls;
    int restore_calls;
    /* Whether the terminal's signal handler was installed when the modes were made raw and when they were put
     * back (hosted only: the freestanding layer installs none). */
    bool handled_at_raw;
    bool handled_at_restore;
} fake;

static bool fatal_handler_installed(void)
{
#if __STDC_HOSTED__
    struct sigaction action;
    return sigaction(SIGTERM, NULL, &action) == 0 && action.sa_handler != SIG_DFL && action.sa_handler != SIG_IGN;
#else
    return true;
#endif
}

static int64_t fake_read(void *context, void *buffer, size_t size, int32_t milliseconds)
{
    (void)context;
    if (fake.next >= fake.count)
        return -1;
    const segment *s = &fake.segments[fake.next];
    if (!s->text) {
        /* A pause lasts the time the reader waits, as a quiet device's. */
        int64_t until = cob_os_monotonic_ms() + (milliseconds > 0 ? milliseconds : 0);
        while (cob_os_monotonic_ms() < until)
            continue;
        fake.next++;
        return 0;
    }
    size_t left = s->length - fake.offset;
    size_t n = left < size ? left : size;
    cob_copy(buffer, s->text + fake.offset, n);
    fake.offset += n;
    if (fake.offset == s->length) {
        fake.next++;
        fake.offset = 0;
    }
    return (int64_t)n;
}

static void capture(void *context, const char *bytes, size_t size)
{
    (void)context;
    for (size_t i = 0; i < size && fake.captured_length < CAPTURE_SIZE; i++)
        fake.captured[fake.captured_length++] = bytes[i];
}

static int fake_is_terminal(void *context)
{
    (void)context;
    return fake.terminal;
}

static int fake_raw(void *context, int *erase)
{
    (void)context;
    fake.raw_calls++;
    fake.handled_at_raw = fatal_handler_installed();
    *erase = 0x7F;
    return fake.terminal ? 0 : -1;
}

static void fake_restore(void *context)
{
    (void)context;
    fake.restore_calls++;
    fake.handled_at_restore = fatal_handler_installed();
}

static int fake_size(void *context, int32_t *rows, int32_t *columns)
{
    (void)context;
    if (!fake.rows)
        return -1;
    *rows = fake.rows;
    *columns = fake.columns;
    return 0;
}

static const cob_term_io fake_io = { fake_read, capture, fake_is_terminal, fake_raw, fake_restore, fake_size, NULL };

/* The fake console of cells: whether there is one, its size, its cells and
 * cursor as the driver set them, the cells each write covered, and input
 * records (a kind of 0 is a wait that times out; after the last, an error). */
enum { CONSOLE_ROWS = 4, CONSOLE_COLUMNS = 8, CONSOLE_LOG = 256 };

static struct {
    bool present;
    bool taken;
    int open_calls;
    int close_calls;
    bool handled_at_open;
    bool handled_at_close;
    int32_t rows;
    int32_t columns;
    uint16_t chars[CONSOLE_ROWS][CONSOLE_COLUMNS];
    uint16_t attrs[CONSOLE_ROWS][CONSOLE_COLUMNS];
    char log[CONSOLE_LOG];
    size_t log_length;
    int32_t cursor_row;
    int32_t cursor_column;
    int32_t cursor_size;
    int bells;
    const cob_os_console_event *records;
    int record_count;
    int next_record;
} screen;

static int screen_open(void *context)
{
    (void)context;
    screen.open_calls++;
    screen.handled_at_open = fatal_handler_installed();
    screen.taken = screen.present;
    return screen.present ? 0 : -1;
}

static void screen_close(void *context)
{
    (void)context;
    screen.close_calls++;
    screen.handled_at_close = fatal_handler_installed();
    screen.taken = false;
}

static int screen_size(void *context, int32_t *rows, int32_t *columns)
{
    (void)context;
    if (!screen.present)
        return -1;
    *rows = screen.rows;
    *columns = screen.columns;
    return 0;
}

static int64_t screen_read(void *context, cob_os_console_event *events, size_t count, int32_t milliseconds)
{
    (void)context;
    (void)milliseconds;
    if (screen.next_record >= screen.record_count)
        return -1;
    if (screen.records[screen.next_record].kind == 0) {
        screen.next_record++;
        return 0;
    }
    size_t made = 0;
    while (made < count && screen.next_record < screen.record_count && screen.records[screen.next_record].kind != 0)
        events[made++] = screen.records[screen.next_record++];
    return (int64_t)made;
}

static void log_number(int64_t value)
{
    char digits[COB_INTEGER_TEXT];
    size_t length = cob_integer_text(value, digits);
    for (size_t i = 0; i < length && screen.log_length < CONSOLE_LOG; i++)
        screen.log[screen.log_length++] = digits[i];
}

static void log_char(char c)
{
    if (screen.log_length < CONSOLE_LOG)
        screen.log[screen.log_length++] = c;
}

/* Each write logged as "row,column+count;". */
static void screen_cells(void *context, int32_t row, int32_t column, const uint16_t *chars, const uint16_t *attrs, int32_t count)
{
    (void)context;
    check(screen.taken, "cells written only while the console is taken");
    log_number(row);
    log_char(',');
    log_number(column);
    log_char('+');
    log_number(count);
    log_char(';');
    for (int32_t i = 0; i < count; i++)
        if (row >= 0 && row < CONSOLE_ROWS && column + i >= 0 && column + i < CONSOLE_COLUMNS) {
            screen.chars[row][column + i] = chars[i];
            screen.attrs[row][column + i] = attrs[i];
        }
}

static void screen_cursor(void *context, int32_t row, int32_t column, int32_t size)
{
    (void)context;
    screen.cursor_row = row;
    screen.cursor_column = column;
    screen.cursor_size = size;
}

static void screen_bell(void *context)
{
    (void)context;
    screen.bells++;
}

static const cob_os_console fake_console = { screen_open, screen_close, screen_size, screen_read, screen_cells, screen_cursor, screen_bell, NULL };

/* A fresh start: the driver ended, the model and the queue as at the
 * program's start, the fake device with `segments` as its input. */
static void start(int32_t driver, const segment *segments, int count)
{
    cob_term_end();
    cob_term_reset_model();
    cob_term_drop_events();
    fake.segments = segments;
    fake.count = count;
    fake.next = 0;
    fake.offset = 0;
    fake.captured_length = 0;
    fake.terminal = driver == COB_SCREEN_DRIVER_VT;
    fake.rows = 0;
    fake.columns = 0;
    fake.raw_calls = 0;
    fake.restore_calls = 0;
    cob_term_set_io(&fake_io);
    cob_fill(&screen, 0, sizeof screen);
    cob_term_set_console(&fake_console);
    cob_screen_driver(driver);
}

static struct {
    char text[CAPTURE_SIZE];
    size_t length;
} dumped;

static void dump_into(void *context, const char *text, size_t length)
{
    (void)context;
    for (size_t i = 0; i < length && dumped.length < CAPTURE_SIZE; i++)
        dumped.text[dumped.length++] = text[i];
}

static void check_model(const char *expected, const char *what)
{
    dumped.length = 0;
    cob_term_dump(dump_into, NULL);
    check_text(dumped.text, dumped.length, expected, what);
}

static void test_model(void)
{
    start(COB_SCREEN_DRIVER_DUMP, NULL, 0);
    cob_term_set_size(3, 12);
    cob_term_write(0, 0, "Hello", 5, 0x1F);
    cob_term_write(1, 2, "ab\xE4\xB8\xAD" "c", 6, COB_ATTR_STANDARD | COB_ATTR_UNDERLINE);
    cob_term_write(2, 10, "xyz", 3, COB_ATTR_STANDARD);
    cob_term_write(2, -2, "<>ok", 4, COB_ATTR_STANDARD | COB_ATTR_BOLD | COB_ATTR_REVERSE);
    cob_term_set_cursor(1, 4);
    check_model("screen 3 x 12, cursor 1, 4\n"
                " 0|Hello\n"
                " 1|  ab\xE4\xB8\xAD" "c\n"
                " 2|ok        xy\n"
                "colors\n"
                " 0|1F*5 07*7\n"
                " 1|07*2 07u*5 07*5\n"
                " 2|07hr*2 07*10\n",
                "text, a wide character, edges and attributes");
    /* Over the second half of the wide character: its first half blanks. */
    cob_term_put(1, 5, 'Z', COB_ATTR_STANDARD);
    cob_term_write(0, 5, "e\xCC\x81", 3, COB_ATTR_STANDARD);
    cob_term_put(0, 6, 0x01, COB_ATTR_STANDARD);
    check_model("screen 3 x 12, cursor 1, 4\n"
                " 0|Helloe\xCC\x81\xE2\x90\x81\n"
                " 1|  ab Zc\n"
                " 2|ok        xy\n"
                "colors\n"
                " 0|1F*5 07*7\n"
                " 1|07*2 07u*3 07*1 07u*1 07*5\n"
                " 2|07hr*2 07*10\n",
                "a wide character cut, a combining mark, a control picture");
}

static void fill_rows(int32_t rows)
{
    for (int32_t r = 0; r < rows; r++) {
        char line[2] = { (char)('A' + r), 0 };
        cob_term_write(r, 0, line, 1, COB_ATTR_STANDARD);
        cob_term_write(r, 1, "1234", 4, COB_ATTR_STANDARD);
    }
}

static void test_scroll(void)
{
    start(COB_SCREEN_DRIVER_DUMP, NULL, 0);
    cob_term_set_size(4, 6);
    fill_rows(4);
    cob_term_scroll(0, 0, 3, 5, 1, 0, 0x10);
    check_model("screen 4 x 6, cursor 0, 0\n"
                " 0|B1234\n"
                " 1|C1234\n"
                " 2|D1234\n"
                " 3|\n"
                "colors\n"
                " 3|10*6\n",
                "the whole screen scrolled up (the ring turns)");
    check(cob_term_scrolled() == 1, "the scroll counted");
    cob_term_scroll(0, 0, 3, 5, -2, 0, COB_ATTR_STANDARD);
    check_model("screen 4 x 6, cursor 0, 0\n"
                " 0|\n"
                " 1|\n"
                " 2|B1234\n"
                " 3|C1234\n",
                "the whole screen scrolled down");
    fill_rows(4);
    cob_term_scroll(1, 1, 2, 4, 0, 2, COB_ATTR_STANDARD);
    cob_term_scroll(0, 0, 0, 5, 0, -1, COB_ATTR_STANDARD);
    check_model("screen 4 x 6, cursor 0, 0\n"
                " 0| A1234\n"
                " 1|B34\n"
                " 2|C34\n"
                " 3|D1234\n",
                "rectangles moved left and right");
    /* A resize after the ring turned keeps the rows in their order. */
    cob_term_scroll(0, 0, 3, 5, 1, 0, COB_ATTR_STANDARD);
    cob_term_set_size(5, 4);
    check_model("screen 5 x 4, cursor 0, 0\n"
                " 0|B34\n"
                " 1|C34\n"
                " 2|D123\n"
                " 3|\n"
                " 4|\n",
                "a smaller width and more rows");
    cob_term_set_size(2, 8);
    check_model("screen 2 x 8, cursor 0, 0\n"
                " 0|B34\n"
                " 1|C34\n",
                "fewer rows, a larger width");
}

/* The events a decoder makes of byte strings, as text. */
static struct {
    char text[1024];
    size_t length;
} events;

static void event_text(const char *text)
{
    for (size_t i = 0; text[i] && events.length < sizeof events.text; i++)
        events.text[events.length++] = text[i];
}

static void event_number(int64_t value)
{
    char digits[24];
    size_t length = 0;
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    do {
        digits[sizeof digits - ++length] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    if (value < 0)
        event_text("-");
    for (size_t i = sizeof digits - length; i < sizeof digits; i++) {
        char one[2] = { digits[i], 0 };
        event_text(one);
    }
}

static void record(void *sink, const cob_term_event *event)
{
    static const char *const names[] = {
        "Up", "Down", "Right", "Left", "Home", "End", "PgUp", "PgDn", "Ins", "Del", "Tab", "Enter", "Esc", "BS",
        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", "Mouse", "Resize", "Snapshot", "Ended",
    };
    (void)sink;
    int32_t key = event->key;
    if (events.length)
        event_text(" ");
    if (key & COB_KEY_CTRL)
        event_text("C-");
    if (key & COB_KEY_ALT)
        event_text("A-");
    if (key & COB_KEY_SHIFT)
        event_text("S-");
    int32_t base = key & ~COB_KEY_MODIFIERS;
    if (base >= COB_KEY_NAMED) {
        event_text(names[base - COB_KEY_NAMED]);
    } else if (base > 0x20 && base < 0x7F) {
        char one[2] = { (char)base, 0 };
        event_text(one);
    } else {
        event_text("U+");
        event_number(base);
    }
    if (base == COB_KEY_MOUSE) {
        static const char *const buttons[] = { "left", "middle", "right", "wheel-up", "wheel-down", "other" };
        static const char *const actions[] = { "press", "release", "move" };
        event_text("(");
        event_text(actions[event->action]);
        event_text(",");
        event_text(buttons[event->button]);
        event_text(",");
        event_number(event->row);
        event_text(",");
        event_number(event->column);
        event_text(")");
    }
}

static void check_decode(bool keyboard, const char *bytes, const char *expected)
{
    cob_term_decoder decoder = { keyboard, 0x7F, true, false, false, 0, { 0 }, 0, 0 };
    events.length = 0;
    cob_term_decode(&decoder, (const unsigned char *)bytes, cob_strlen(bytes), 0, record, NULL);
    cob_term_decode_flush(&decoder, record, NULL);
    check_text(events.text, events.length, expected, bytes);
}

static void test_decoder(void)
{
    check_decode(true, "\x1b[A\x1b[B\x1b[C\x1b[D\x1bOA\x1bOD", "Up Down Right Left Up Left");
    check_decode(true, "\x1b[1;5C\x1b[1;2A\x1b[1;3D\x1b[1;6B", "C-Right S-Up A-Left C-S-Down");
    check_decode(true, "\x1b[H\x1b[F\x1b[1~\x1b[4~\x1b[7~\x1b[8~\x1bOH\x1bOF", "Home End Home End Home End Home End");
    check_decode(true, "\x1b[2~\x1b[3~\x1b[5~\x1b[6~\x1b[5;5~\x1b[3;2~", "Ins Del PgUp PgDn C-PgUp S-Del");
    check_decode(true, "\x1bOP\x1bOQ\x1bOR\x1bOS\x1b[15~\x1b[17~\x1b[18~\x1b[19~\x1b[20~\x1b[21~\x1b[23~\x1b[24~",
                 "F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 F11 F12");
    check_decode(true, "\x1b[1;2P\x1b[15;5~\x1b[24;3~\x1b[1;6Q\x1b[[A\x1b[[E", "S-F1 C-F5 A-F12 C-S-F2 F1 F5");
    check_decode(true, "\x1bO1;2P\x1bO5Q\x1bO1;3A\x1bOM", "S-F1 C-F2 A-Up Enter");
    check_decode(true, "\x1bx\x1bX\x1b" "5\x1b\r\x1b\x7f", "A-x A-S-x A-5 A-Enter A-BS");
    check_decode(true, "\r\n\t\x1b[Z\x7f\x08\x01\x1a", "Enter C-Enter Tab S-Tab BS C-BS C-a C-z");
    check_decode(true, "\x1b[97;5u\x1b[27;3;100~\x1b[13;5u\x1b[65;2u\x1b[9;2u", "C-a A-d C-Enter A S-Tab");
    check_decode(true, "\x1b", "Esc");
    check_decode(true, "\x1b\x1b", "Esc Esc");
    check_decode(true, "\x1b[", "A-[");
    check_decode(false, "\x1b[", "Esc [");
    check_decode(false, "a\r\nb\nc\rd\x1bx\x08\x7f\f", "a Enter b Enter c Enter d Esc x BS BS Snapshot");
    check_decode(true, "\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80\xFF\xC3(", "U+233 U+20013 U+128512 U+65533 U+65533 (");
    check_decode(true, "\x1b[<0;10;5M\x1b[<0;10;5m\x1b[<2;1;1M\x1b[<32;3;4M\x1b[<35;5;6M\x1b[<64;1;1M\x1b[<65;1;1M",
                 "Mouse(press,left,4,9) Mouse(release,left,4,9) Mouse(press,right,0,0) Mouse(move,left,3,2) Mouse(move,other,5,4) "
                 "Mouse(press,wheel-up,0,0) Mouse(press,wheel-down,0,0)");
    check_decode(true, "\x1b[M !!\x1b[M#\"#", "Mouse(press,left,0,0) Mouse(release,left,2,1)");
    check_decode(true, "\x1b[200~ab\r\ncd\x1b\x1b[20x\x1b[201~e", "a b Enter c d [ 2 0 x e");
    check_decode(true, "\x1b[99x\x1b[1\x03" "z\x1b[?1;2c", "C-c z");
}

/* The decoder splits nothing: a character and a sequence across two reads,
 * and the Escape held until its time is up. */
/* A terminal whose Backspace sends BS: BS is Backspace, DEL Ctrl+Backspace. */
static void test_decoder_erase(void)
{
    cob_term_decoder decoder = { true, 0x08, false, false, false, 0, { 0 }, 0, 0 };
    events.length = 0;
    cob_term_decode(&decoder, (const unsigned char *)"\x08\x7f", 2, 0, record, NULL);
    check_text(events.text, events.length, "BS C-BS", "an erase character of BS");
}

static void test_decoder_split(void)
{
    cob_term_decoder decoder = { true, 0x7F, false, false, false, 0, { 0 }, 0, 0 };
    events.length = 0;
    cob_term_decode(&decoder, (const unsigned char *)"\xE4\xB8", 2, 0, record, NULL);
    cob_term_decode(&decoder, (const unsigned char *)"\xAD\x1b[1", 4, 10, record, NULL);
    check(cob_term_decode_hold_left(&decoder, 20 + COB_DECODE_HOLD_MS) == -1, "a sequence's start waits for the rest, however long");
    cob_term_decode(&decoder, (const unsigned char *)";5H\x1b", 4, 30, record, NULL);
    check(cob_term_decode_hold_left(&decoder, 30 + COB_DECODE_HOLD_MS) == 0, "a lone Escape's time is up");
    cob_term_decode_flush(&decoder, record, NULL);
    check(cob_term_decode_hold_left(&decoder, 0) == -1, "nothing held");
    check_text(events.text, events.length, "U+20013 C-Home Esc", "split reads");
}

/* The rest of a sequence that comes once the hold is over, but before the program looks, completes it: a read of
 * what is pending comes before the held bytes are taken as keys. */
static void test_key_late_rest(void)
{
    static const segment input[] = { SEG("\x1b"), PAUSE, SEG("[A"), SEG("x") };
    start(COB_SCREEN_DRIVER_VT, input, 4);
    cob_term_event event;
    check(cob_term_wait(-1, &event) == COB_KEY_UP, "an Escape whose rest came late");
    check(cob_term_wait(-1, &event) == 'x', "the key after it");
    cob_term_end();
}

static void test_key_wait(void)
{
    /* After the pause that holds the Escape, a read finds nothing pending (the second pause), so it is a key. */
    static const segment input[] = { SEG("a\x1b[1;2"), SEG("A"), PAUSE, SEG("\x1b"), PAUSE, PAUSE, SEG("b") };
    start(COB_SCREEN_DRIVER_VT, input, 7);
    cob_term_event event;
    check(cob_term_wait(-1, &event) == 'a', "a character");
    check(cob_term_wait(-1, &event) == (COB_KEY_UP | COB_KEY_SHIFT), "a sequence across two reads");
    check(cob_term_wait(0, &event) == COB_KEY_NONE, "no key in time");
    check(cob_term_wait(-1, &event) == COB_KEY_ESCAPE, "a lone Escape once its time is up");
    check(cob_term_wait(-1, &event) == 'b', "the key after it");
    check(cob_term_wait(-1, &event) == COB_KEY_ENDED, "the input's end");
    cob_term_resized(10, 30);
    check(cob_term_wait(-1, &event) == COB_KEY_RESIZE, "a resize event");
    int32_t rows;
    int32_t columns;
    cob_term_size(&rows, &columns);
    check(rows == 10 && columns == 30, "the model takes the new size");
    cob_term_end();
    check(fake.raw_calls == 1 && fake.restore_calls == 1, "the terminal taken raw and given back");
}

static void check_captured(const char *expected, const char *what)
{
    check_text(fake.captured, fake.captured_length, expected, what);
}

static void test_dump_driver(void)
{
    static const segment input[] = { SEG("x\f") };
    start(COB_SCREEN_DRIVER_DUMP, input, 1);
    cob_term_set_size(2, 10);
    cob_term_write(0, 1, "dump", 4, 0x4E);
    check(cob_screen_key(-1) == COB_CRT_ENTER, "a character typed");
    check_captured("", "nothing written before the snapshot");
    cob_term_write(1, 0, "next", 4, COB_ATTR_STANDARD);
    check(cob_screen_key(-1) == COB_CRT_INPUT_ENDED, "the input ended, after the snapshot");
    check_captured("screen 2 x 10, cursor 0, 0\n"
                   " 0| dump\n"
                   " 1|next\n"
                   "colors\n"
                   " 0|07*1 4E*4 07*5\n",
                   "the form feed's snapshot");
    fake.captured_length = 0;
    cob_finish();
    check_captured("screen 2 x 10, cursor 0, 0\n"
                   " 0| dump\n"
                   " 1|next\n"
                   "colors\n"
                   " 0|07*1 4E*4 07*5\n",
                   "the screen at the end");
}

static void test_stream_driver(void)
{
    static const segment input[] = { SEG("\r") };
    static cob_screen_item items[] = {
        { "Name:", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, 0, 2, 3, -1, -1, 5, 0 },
        { "plain text", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, 0, 4, 1, -1, -1, 10, 0 },
    };
    start(COB_SCREEN_DRIVER_STREAM, input, 1);
    cob_screen_display(items, 2, 0, 0);
    check_captured("", "nothing shown before a key is read");
    check(cob_screen_key(-1) == COB_CRT_ENTER, "Enter from a stream");
    check_captured("  Name:\nplain text\n", "the rows changed, as text");
    fake.captured_length = 0;
    cob_term_end();
    check_captured("", "nothing changed since");
}

/* DISPLAY of a screen: literals and fields at absolute and relative
 * positions, colors, HIGHLIGHT and the other renditions, BLANK SCREEN,
 * ERASE EOL, the groups' clauses for their items. */
static void test_display(void)
{
    static char name[8] = "Ada";
    static cob_field name_field = { (unsigned char *)name, &alnum, 8 };
    static unsigned char count[3] = { '0', '4', '2' + 0x40 };
    static cob_field count_field = { count, &s9_3, 3 };
    static unsigned char amount[5] = { '0', '0', '3', '5', '0' };
    static cob_field amount_field = { amount, &u9_3v99, 5 };
    static cob_screen_item items[] = {
        { NULL, NULL, NULL, NULL, COB_SCREEN_GROUP, -1, COB_SCREEN_BLANK_SCREEN, 0, 0, 7, 1, 0, 0 },
        { "Title", NULL, NULL, NULL, COB_SCREEN_LITERAL, 0, COB_SCREEN_HIGHLIGHT, 1, 3, 6, -1, 5, 0 },
        { "Name:", NULL, NULL, NULL, COB_SCREEN_LITERAL, 0, 0, 3, 1, -1, -1, 5, 0 },
        { NULL, &alnum, &name_field, NULL, COB_SCREEN_FIELD, 0, COB_SCREEN_REVERSE, 0, 0, -1, -1, 8, 0 },
        { "|", NULL, NULL, NULL, COB_SCREEN_LITERAL, 0, COB_SCREEN_COLUMN_PLUS, 0, 2, -1, -1, 1, 0 },
        { NULL, NULL, NULL, NULL, COB_SCREEN_GROUP, 0, COB_SCREEN_UNDERLINE | COB_SCREEN_LINE_PLUS, 1, 2, 2, -1, 0, 0 },
        { NULL, &edit_minus_zz9, &count_field, NULL, COB_SCREEN_FIELD, 5, 0, 0, 0, -1, -1, 4, 0 },
        { NULL, &edit_zz9_99, &amount_field, NULL, COB_SCREEN_FIELD, 5, COB_SCREEN_BLINK, 0, 0, -1, 0, 6, 0 },
        { "secret", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, COB_SCREEN_LOWLIGHT, 6, 1, -1, -1, 6, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, NULL, 0);
    cob_term_set_size(6, 20);
    cob_term_write(5, 0, "old text on the row", 19, COB_ATTR_STANDARD);
    cob_screen_display(items, 9, 0, 0);
    check_model("screen 6 x 20, cursor 5, 6\n"
                " 0|  Title\n"
                " 1|\n"
                " 2|Name:Ada      |\n"
                " 3| - 42  3.50\n"
                " 4|\n"
                " 5|secret\n"
                "colors\n"
                " 0|17*2 1Eh*5 17*13\n"
                " 1|17*20\n"
                " 2|17*5 17r*8 17*7\n"
                " 3|17*1 12u*4 02ub*6 17*9\n"
                " 4|17*20\n"
                " 5|07l*6 17*14\n",
                "a screen displayed");
    static cob_screen_item erase_items[] = {
        { "X", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, COB_SCREEN_ERASE_EOL | COB_SCREEN_BELL, 3, 3, -1, -1, 1, 0 },
        { "Y", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, COB_SCREEN_ERASE_EOS, 0, 4, -1, -1, 1, 0 },
    };
    cob_screen_display(erase_items, 2, 2, 1);
    check(cob_term_bells() == 1, "BELL rang");
    check_model("screen 6 x 20, cursor 3, 4\n"
                " 0|  Title\n"
                " 1|\n"
                " 2|Name:Ada      |\n"
                " 3| -XY\n"
                " 4|\n"
                " 5|\n"
                "colors\n"
                " 0|17*2 1Eh*5 17*13\n"
                " 1|17*20\n"
                " 2|17*5 17r*8 17*7\n"
                " 3|17*1 12u*1 07*18\n",
                "ERASE EOL and EOS at a screen's origin");
}

static void test_display_clauses(void)
{
    static unsigned char zero[3] = { '0', '0', '0' };
    static cob_field zero_field = { zero, &u9_3, 3 };
    static cob_screen_item items[] = {
        { NULL, &edit_zz9, &zero_field, NULL, COB_SCREEN_FIELD, -1, COB_SCREEN_BLANK_ZERO, 1, 1, -1, -1, 3, 0 },
        { "|", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, 0, 0, 0, -1, -1, 1, 0 },
        { NULL, &edit_zz9, &zero_field, NULL, COB_SCREEN_FIELD, -1, 0, 0, 0, -1, -1, 3, 0 },
        { "new", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, COB_SCREEN_BLANK_LINE, 2, 3, -1, -1, 3, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, NULL, 0);
    cob_term_set_size(2, 10);
    cob_term_write(1, 0, "xxxxxxxxxx", 10, 0x70);
    cob_screen_display(items, 4, 0, 0);
    check_model("screen 2 x 10, cursor 1, 5\n"
                " 0|   |  0\n"
                " 1|  new\n",
                "BLANK WHEN ZERO, BLANK LINE");
}

static int32_t accept(cob_screen_item *items, int32_t count, int32_t timeout_ms)
{
    return cob_screen_accept(items, count, 0, 0, timeout_ms, NULL, NULL);
}

static void test_accept_fields(void)
{
    static const segment input[] = { SEG("John\tSmith\x1b[Z\x1b[3~\x1b[3~X\x1b[F!\r") };
    static char first[6] = "Ann";
    static cob_field first_field = { (unsigned char *)first, &alnum, 6 };
    static char last[8];
    static cob_field last_field = { (unsigned char *)last, &alnum, 8 };
    static cob_screen_item items[] = {
        { "First", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, 0, 1, 1, -1, -1, 5, 0 },
        { NULL, &alnum, &first_field, &first_field, COB_SCREEN_FIELD, -1, 0, 0, 7, -1, -1, 6, 0 },
        { "Last", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, 0, 2, 1, -1, -1, 4, 0 },
        { NULL, &alnum, NULL, &last_field, COB_SCREEN_FIELD, -1, COB_SCREEN_PROMPT, 0, 7, -1, -1, 8, '.' },
    };
    start(COB_SCREEN_DRIVER_DUMP, input, 1);
    cob_term_set_size(3, 16);
    check(accept(items, 4, -1) == COB_CRT_ENTER, "ACCEPT ends with Enter");
    check(same_bytes(first, 6, "Xn!   ", 6), "the first field: typed over, Backtab, Delete twice, End");
    check(same_bytes(last, 8, "Smith   ", 8), "the second field: TO only");
    check_model("screen 3 x 16, cursor 0, 9\n"
                " 0|First Xn!\n"
                " 1|Last  Smith\n"
                " 2|\n",
                "the fields shown as stored");
}

static void test_accept_editing(void)
{
    /* Insert mode puts characters before the cursor; Backspace takes the
     * one before it, Home goes to the start; a full field refuses an
     * insertion (the bell). */
    static const segment input[] = { SEG("abcd\x1b[H\x1b[2~XY\x1b[C\x7f\x1b[2~Z\x1b[2~QQ\r") };
    static char text[6];
    static cob_field text_field = { (unsigned char *)text, &alnum, 6 };
    static cob_screen_item items[] = {
        { NULL, &alnum, NULL, &text_field, COB_SCREEN_FIELD, -1, 0, 1, 1, -1, -1, 6, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, input, 1);
    check(accept(items, 1, -1) == COB_CRT_ENTER, "editing ends with Enter");
    check(same_bytes(text, 6, "XYZQcd", 6), "insert, backspace, overtype");
    check(cob_term_bells() == 1, "an insertion into a full field rings");
}

static void test_accept_auto_secure(void)
{
    static const segment input[] = { SEG("abcdef\fg") };
    static char code[3];
    static cob_field code_field = { (unsigned char *)code, &alnum, 3 };
    static char pin[4];
    static cob_field pin_field = { (unsigned char *)pin, &alnum, 4 };
    static cob_screen_item items[] = {
        { NULL, NULL, NULL, NULL, COB_SCREEN_GROUP, -1, COB_SCREEN_AUTO, 1, 1, -1, -1, 0, 0 },
        { NULL, &alnum, NULL, &code_field, COB_SCREEN_FIELD, 0, 0, 0, 0, -1, -1, 3, 0 },
        { NULL, &alnum, NULL, &pin_field, COB_SCREEN_FIELD, 0, COB_SCREEN_SECURE | COB_SCREEN_PROMPT, 0, 5, -1, -1, 4, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, input, 1);
    cob_term_set_size(1, 10);
    check(accept(items, 3, -1) == COB_CRT_ENTER, "AUTO out of the last field ends the ACCEPT");
    check(same_bytes(code, 3, "abc", 3), "AUTO: the first field filled");
    check(same_bytes(pin, 4, "defg", 4), "AUTO: the rest in the second");
    check_captured("screen 1 x 10, cursor 0, 7\n"
                   " 0|abc ***_\n",
                   "SECURE shows asterisks, the prompt where nothing was typed");
    check_model("screen 1 x 10, cursor 0, 7\n"
                " 0|abc ****\n",
                "after the ACCEPT");
}

static void test_accept_checks(void)
{
    /* REQUIRED refuses an empty field, FULL a field filled in part: the
     * bell rings and the cursor stays. */
    static const segment input[] = { SEG("\r\tab\tc\r\x1b[Hxyz\r") };
    static char need[4];
    static cob_field need_field = { (unsigned char *)need, &alnum, 4 };
    static char full[3];
    static cob_field full_field = { (unsigned char *)full, &alnum, 3 };
    static cob_screen_item items[] = {
        { NULL, &alnum, NULL, &need_field, COB_SCREEN_FIELD, -1, COB_SCREEN_REQUIRED, 1, 1, -1, -1, 4, 0 },
        { NULL, &alnum, NULL, &full_field, COB_SCREEN_FIELD, -1, COB_SCREEN_FULL, 2, 1, -1, -1, 3, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, input, 1);
    check(accept(items, 2, -1) == COB_CRT_ENTER, "the checks pass in the end");
    check(cob_term_bells() == 3, "Enter and Tab out of the empty field, Enter with the other filled in part: refused");
    check(same_bytes(need, 4, "ab  ", 4), "REQUIRED");
    check(same_bytes(full, 3, "xyz", 3), "FULL");
}

/* JUSTIFIED RIGHT stores the text after blanks, UPPER and LOWER change the
 * case of letters typed, a click goes to the field and character clicked. */
static void test_accept_clauses(void)
{
    static const segment input[] = { SEG("ab\x1b[<0;5;2MxY\x1b[<0;3;1Mz\x1b[<0;8;2MQ\r") };
    static char right[5];
    static cob_field right_field = { (unsigned char *)right, &alnum, 5 };
    static char upper[4];
    static cob_field upper_field = { (unsigned char *)upper, &alnum, 4 };
    static char lower[2];
    static cob_field lower_field = { (unsigned char *)lower, &alnum, 2 };
    static cob_screen_item items[] = {
        { NULL, &alnum, NULL, &right_field, COB_SCREEN_FIELD, -1, COB_SCREEN_JUSTIFIED, 1, 1, -1, -1, 5, 0 },
        { NULL, &alnum, NULL, &upper_field, COB_SCREEN_FIELD, -1, COB_SCREEN_UPPER, 2, 3, -1, -1, 4, 0 },
        { NULL, &alnum, NULL, &lower_field, COB_SCREEN_FIELD, -1, COB_SCREEN_LOWER, 0, 8, -1, -1, 2, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, input, 1);
    check(accept(items, 3, -1) == COB_CRT_ENTER, "clauses of fields");
    check(same_bytes(right, 5, "  abz", 5), "JUSTIFIED RIGHT, and a click back into the field");
    check(same_bytes(upper, 4, "  XY", 4), "UPPER, from the character clicked");
    check(same_bytes(lower, 2, "q ", 2), "LOWER");
}

static void test_accept_numeric(void)
{
    static const segment input[] = { SEG("42\t-7.25\r") };
    static unsigned char whole[3] = { '0', '9', '9' };
    static cob_field whole_field = { whole, &u9_3, 3 };
    static unsigned char part[4] = { '0', '1', '0', '0' };
    static cob_field part_field = { part, &s9_2v99, 4 };
    static cob_screen_item items[] = {
        { NULL, &edit_zz9, &whole_field, &whole_field, COB_SCREEN_FIELD, -1, 0, 1, 1, -1, -1, 3, 0 },
        { NULL, &edit_minus_z9_99, &part_field, &part_field, COB_SCREEN_FIELD, -1, 0, 1, 6, -1, -1, 6, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, input, 1);
    cob_term_set_size(1, 14);
    check(accept(items, 2, -1) == COB_CRT_ENTER, "numeric ACCEPT");
    check(cob_get_int(&whole_field) == 42, "an integer field typed over its value");
    check(cob_get_int(&part_field) == -725, "a signed field with decimals");
    check_model("screen 1 x 14, cursor 0, 10\n"
                " 0| 42  - 7.25\n",
                "the numeric fields edited after the ACCEPT");
    /* Fields nothing is typed into keep their values, whose edited text
     * would not read back as the same number (an implied point, a 0
     * insertion), or take their FROM item's. */
    static const segment enter[] = { SEG("\r") };
    static unsigned char implied[5] = { '1', '2', '3', '4', '5' };
    static cob_field implied_field = { implied, &u9_3v99, 5 };
    static unsigned char inserted[3] = { '1', '2', '3' };
    static cob_field inserted_field = { inserted, &u9_3, 3 };
    static unsigned char source[3] = { '0', '7', '7' };
    static cob_field source_field = { source, &u9_3, 3 };
    static unsigned char target[3] = { '0', '0', '5' };
    static cob_field target_field = { target, &u9_3, 3 };
    static cob_screen_item untouched[] = {
        { NULL, &u9_3v99, &implied_field, &implied_field, COB_SCREEN_FIELD, -1, 0, 1, 1, -1, -1, 5, 0 },
        { NULL, &edit_9990, &inserted_field, &inserted_field, COB_SCREEN_FIELD, -1, 0, 0, 0, -1, -1, 4, 0 },
        { NULL, &edit_9990, &source_field, &target_field, COB_SCREEN_FIELD, -1, 0, 0, 0, -1, -1, 4, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, enter, 1);
    check(accept(untouched, 3, -1) == COB_CRT_ENTER, "numeric fields left as they are");
    check(cob_get_int(&implied_field) == 12345 && cob_get_int(&inserted_field) == 123, "untouched USING fields keep their values");
    check(cob_get_int(&target_field) == 77, "an untouched FROM ... TO field takes the FROM value");
}

static void test_crt_status(void)
{
    static const struct {
        const char *keys;
        int32_t status;
    } cases[] = {
        { "\x1bOP", 1001 },       { "\x1b[24~", 1012 },    { "\x1b[1;2P", 1013 },   { "\x1b[24;2~", 1024 },
        { "\x1b[1;5Q", 1026 },    { "\x1b[1;6R", 1039 },   { "\x1b[24;3~", 1060 },  { "\x1b[1;4S", 1064 },
        { "\x1b[5~", 2001 },      { "\x1b[6~", 2002 },     { "\x1b", 2005 },        { "\x1b[1;4T", COB_CRT_INPUT_ENDED },
        { "", COB_CRT_INPUT_ENDED },
    };
    static char data[2];
    static cob_field data_field = { (unsigned char *)data, &alnum, 2 };
    static cob_screen_item items[] = {
        { NULL, &alnum, NULL, &data_field, COB_SCREEN_FIELD, -1, 0, 1, 1, -1, -1, 2, 0 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        segment input[1] = { { cases[i].keys, cob_strlen(cases[i].keys) } };
        start(COB_SCREEN_DRIVER_DUMP, input, 1);
        int32_t status = accept(items, 1, -1);
        check(status == cases[i].status && cob_screen_status() == status, cases[i].keys);
    }
    static const segment pause[] = { PAUSE, SEG("x") };
    start(COB_SCREEN_DRIVER_DUMP, pause, 2);
    check(accept(items, 1, 0) == COB_CRT_TIMEOUT, "no key within the time");
    check(cob_screen_key(0) == COB_CRT_ENTER && cob_screen_key(0) == COB_CRT_INPUT_ENDED, "a key typed ahead comes with no time to wait");
    check(cob_screen_accept(items, 0, 0, 0, -1, NULL, NULL) == COB_CRT_NO_FIELD, "no field to enter");
    static const segment keys[] = { SEG("\x1b[A\x1b[D\x1b[3~\x7f\x1b[H\x1b[F\x1b[2~\t\x1b[Z\x1b[B\x1b[C\ra") };
    static const int32_t statuses[] = { 2003, 2009, 2012, 2013, 2014, 2015, 2011, 2007, 2008, 2004, 2010, 0, 0, COB_CRT_INPUT_ENDED };
    start(COB_SCREEN_DRIVER_DUMP, keys, 1);
    for (size_t i = 0; i < sizeof statuses / sizeof statuses[0]; i++)
        check(cob_screen_key(-1) == statuses[i], "ACCEPT OMITTED's statuses");
}

static void test_cursor_and_resize(void)
{
    static const segment input[] = { SEG("Q"), PAUSE, SEG("\r") };
    static char a[4];
    static cob_field a_field = { (unsigned char *)a, &alnum, 4 };
    static char b[4];
    static cob_field b_field = { (unsigned char *)b, &alnum, 4 };
    static cob_screen_item items[] = {
        { NULL, &alnum, NULL, &a_field, COB_SCREEN_FIELD, -1, 0, 1, 1, -1, -1, 4, 0 },
        { NULL, &alnum, NULL, &b_field, COB_SCREEN_FIELD, -1, 0, 2, 3, -1, -1, 4, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, input, 3);
    int32_t line = 2;
    int32_t column = 5;
    check(cob_screen_accept(items, 2, 0, 0, -1, &line, &column) == COB_CRT_ENTER, "CURSOR IS");
    check(same_bytes(b, 4, "  Q ", 4), "the cursor started in the second field, at its third character");
    check(line == 2 && column == 6, "the cursor's position at the end");
    /* A resize ends an ACCEPT when the program asks for it. */
    static const segment resize[] = { SEG("z"), PAUSE };
    start(COB_SCREEN_DRIVER_DUMP, resize, 2);
    cob_screen_report_resize(1);
    cob_term_resized(12, 40);
    check(accept(items, 2, -1) == COB_CRT_RESIZED, "a resize ends the ACCEPT");
    check(cob_screen_lines() == 12 && cob_screen_columns() == 40, "LINES and COLUMNS follow the size");
    cob_screen_report_resize(0);
    cob_term_resized(14, 40);
    check(accept(items, 2, -1) == COB_CRT_INPUT_ENDED, "without the report the ACCEPT goes on");
}

/* The VT driver's bytes for a known screen: the modes taken, the screen
 * drawn whole, then only the cells that change, a whole-screen scroll as
 * the terminal's own, a new size drawn anew, the modes given back. */
static void test_vt_driver(void)
{
    static const segment input[] = { PAUSE, PAUSE, PAUSE };
    start(COB_SCREEN_DRIVER_VT, input, 3);
    fake.rows = 3;
    fake.columns = 6;
    cob_term_open();
    check(cob_term_driver_in_use() == &cob_term_vt_driver, "the VT driver on a terminal");
    check(fake.handled_at_raw, "the signal handler installed before the terminal is made raw");
    cob_term_write(0, 0, "Hi", 2, 0x1E);
    cob_term_write(1, 2, "\xE4\xB8\xAD" "a", 4, COB_ATTR_STANDARD | COB_ATTR_BOLD | COB_ATTR_UNDERLINE | 0x08);
    cob_term_set_cursor(2, 1);
    cob_term_refresh(false);
    check_captured("\x1b[?1049h\x1b[?7l\x1b[?1000h\x1b[?1002h\x1b[?1006h\x1b[?2004h"
                   "\x1b[0m\x1b[H\x1b[2J"
                   "\x1b[1;1H\x1b[0;93;44mHi\x1b[0;37;40m    "
                   "\x1b[2;1H  \x1b[0;1;4;97;40m\xE4\xB8\xAD\x1b[2;5Ha\x1b[0;37;40m "
                   "\x1b[3;1H      "
                   "\x1b[3;2H\x1b[4 q\x1b[?25h",
                   "the screen drawn whole");
    fake.captured_length = 0;
    cob_term_put(0, 1, 'o', 0x1E);
    cob_term_cursor_shape(COB_CURSOR_INSERT);
    cob_term_refresh(false);
    check_captured("\x1b[1;2H\x1b[0;93;44mo\x1b[3;2H\x1b[2 q", "one cell changed, the cursor's shape");
    fake.captured_length = 0;
    cob_term_refresh(true);
    check_captured("", "nothing changed: nothing sent, the cursor not placed again");
    cob_term_hold(1);
    cob_term_scroll(0, 0, 2, 5, 1, 0, COB_ATTR_STANDARD);
    cob_term_refresh(false);
    check_captured("", "nothing while updates are held");
    cob_term_hold(-1);
    cob_term_cursor_shape(COB_CURSOR_HIDDEN);
    cob_term_refresh(false);
    check_captured("\x1b[0m\x1b[H\x1b[1M\x1b[3;1H\x1b[0;37;40m      \x1b[?25l", "a whole-screen scroll as the terminal's own");
    fake.captured_length = 0;
    cob_term_scroll(0, 0, 2, 5, -1, 0, COB_ATTR_STANDARD);
    cob_term_refresh(false);
    check_captured("\x1b[0m\x1b[H\x1b[1L\x1b[1;1H\x1b[0;37;40m      ", "a scroll down: a line inserted at the top");
    fake.captured_length = 0;
    fake.rows = 2;
    fake.columns = 3;
    cob_term_event event;
    check(cob_term_wait(-1, &event) == COB_KEY_RESIZE, "the terminal's new size, seen as the program waits");
    check_captured("", "drawn when the program next waits");
    check(cob_term_wait(-1, &event) == COB_KEY_ENDED, "then the input's end");
    check_captured("\x1b[0m\x1b[H\x1b[2J"
                   "\x1b[1;1H\x1b[0;37;40m   "
                   "\x1b[2;1H  \x1b[0;1;4;97;40m ",
                   "the new size drawn anew: the wide character cut at the edge");
    fake.captured_length = 0;
    cob_term_bell();
    check_captured("\a", "the bell");
    fake.captured_length = 0;
    cob_finish();
    check_captured("\x1b[0m\x1b[?2004l\x1b[?1006l\x1b[?1002l\x1b[?1000l\x1b[?7h\x1b[0 q\x1b[?25h\x1b[?1049l", "the modes given back");
    check(fake.restore_calls == 1, "the terminal's modes restored at the end");
    check(fake.handled_at_restore, "the signal handler still installed while the modes are put back");
    start(COB_SCREEN_DRIVER_VT, NULL, 0);
    fake.terminal = 0;
    cob_term_open();
    check(cob_term_driver_in_use() != &cob_term_vt_driver, "no terminal: the Stream driver instead");
}

/* The Console driver on a console of cells: the whole screen written at
 * first, then only the cells that change; the attributes as the console's;
 * a wide character in two cells; the cursor; the console's input records as
 * keys, the mouse and a resize; the console given back at the end. */
static void test_console_driver(void)
{
    static const cob_os_console_event records[] = {
        { COB_OS_CONSOLE_KEY, 'X', 'x', 1, 0, 0, 0, 0, 0 },
        { COB_OS_CONSOLE_KEY, 0x26, 0, 1, 0, 0, 0, 0, 0x10 },
        { COB_OS_CONSOLE_KEY, 0x74, 0, 1, 0, 0, 0, 0, 0 },
        { COB_OS_CONSOLE_KEY, 'A', 1, 1, 0, 0, 0, 0, 0x08 },
        { COB_OS_CONSOLE_KEY, 'X', 'x', 1, 0, 0, 0, 0, 0x02 },
        { COB_OS_CONSOLE_KEY, 'Q', '@', 1, 0, 0, 0, 0, 0x01 | 0x08 },
        { COB_OS_CONSOLE_KEY, 0x0D, '\r', 1, 0, 0, 0, 0, 0 },
        { COB_OS_CONSOLE_KEY, 0x09, '\t', 1, 0, 0, 0, 0, 0x10 },
        { COB_OS_CONSOLE_KEY, 0x08, 0x08, 1, 0, 0, 0, 0, 0 },
        { COB_OS_CONSOLE_KEY, 0x10, 0, 1, 0, 0, 0, 0, 0x10 },
        { COB_OS_CONSOLE_KEY, 'Z', 'z', 2, 0, 0, 0, 0, 0 },
        { COB_OS_CONSOLE_KEY, 0, 0x1F600, 1, 0, 0, 0, 0, 0 },
        { 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        { COB_OS_CONSOLE_MOUSE, 0, 0, 0, 1, 2, 0x1, 0, 0 },
        { COB_OS_CONSOLE_MOUSE, 0, 0, 0, 1, 3, 0x1, 0x1, 0 },
        { COB_OS_CONSOLE_MOUSE, 0, 0, 0, 1, 3, 0, 0, 0 },
        { COB_OS_CONSOLE_MOUSE, 0, 0, 0, 2, 4, 0x00780000u, 0x4, 0 },
        { COB_OS_CONSOLE_MOUSE, 0, 0, 0, 2, 4, 0, 0x1, 0 },
        { COB_OS_CONSOLE_SIZE, 0, 0, 0, 0, 0, 0, 0, 0 },
    };
    start(COB_SCREEN_DRIVER_AUTO, NULL, 0);
    screen.present = true;
    screen.rows = 3;
    screen.columns = 6;
    screen.records = records;
    screen.record_count = (int)(sizeof records / sizeof records[0]);
    cob_term_open();
    check(cob_term_driver_in_use() == &cob_term_console_driver, "the Console driver on a console, chosen first");
    check(screen.open_calls == 1 && screen.handled_at_open, "the console taken, the signal handler installed before");
    int32_t rows;
    int32_t columns;
    cob_term_size(&rows, &columns);
    check(rows == 3 && columns == 6, "the model takes the console's size");
    cob_term_write(0, 0, "Hi", 2, 0x1E);
    cob_term_write(1, 2, "\xE4\xB8\xAD" "a", 4, COB_ATTR_STANDARD | COB_ATTR_BOLD | COB_ATTR_UNDERLINE);
    cob_term_write(2, 0, "r", 1, 0x1E | COB_ATTR_REVERSE);
    cob_term_write(2, 1, "b", 1, COB_ATTR_STANDARD | COB_ATTR_BLINK);
    cob_term_write(2, 2, "d", 1, 0x0F | COB_ATTR_DIM);
    cob_term_write(2, 3, "\x01", 1, COB_ATTR_STANDARD);
    cob_term_set_cursor(2, 1);
    cob_term_refresh(false);
    check_text(screen.log, screen.log_length, "0,0+6;1,0+6;2,0+6;", "the screen written whole, a row at a time");
    check(screen.chars[0][0] == 'H' && screen.chars[0][1] == 'i' && screen.chars[0][2] == ' ' && screen.attrs[0][0] == 0x1E &&
              screen.attrs[0][5] == COB_ATTR_STANDARD,
          "text and colors in the console's order");
    check(screen.chars[1][2] == 0x4E2D && screen.chars[1][3] == 0x4E2D && screen.attrs[1][2] == (0x0F | 0x8000 | 0x0100) &&
              screen.attrs[1][3] == (0x0F | 0x8000 | 0x0200) && screen.chars[1][4] == 'a' && screen.attrs[1][4] == (0x0F | 0x8000),
          "a wide character in its leading and trailing cells; bold bright, underline the console's");
    check(screen.attrs[2][0] == 0xE1 && screen.attrs[2][1] == 0x87 && screen.attrs[2][2] == 0x07 && screen.chars[2][3] == 0x263A,
          "reverse trades the colors, blink is the bright background, dim the plain foreground; a control as DOS showed it");
    check(screen.cursor_row == 2 && screen.cursor_column == 1 && screen.cursor_size == 25, "the cursor, a quarter of the cell");
    screen.log_length = 0;
    cob_term_put(0, 1, 'o', 0x1E);
    cob_term_cursor_shape(COB_CURSOR_INSERT);
    cob_term_refresh(false);
    check_text(screen.log, screen.log_length, "0,1+1;", "one cell changed, one cell written");
    check(screen.chars[0][1] == 'o' && screen.cursor_size == 100, "the cell, and the insertion cursor a whole cell");
    screen.log_length = 0;
    cob_term_refresh(true);
    check_text(screen.log, screen.log_length, "", "nothing changed: nothing written");
    cob_term_scroll(0, 0, 2, 5, 1, 0, COB_ATTR_STANDARD);
    cob_term_cursor_shape(COB_CURSOR_HIDDEN);
    cob_term_refresh(false);
    check_text(screen.log, screen.log_length, "0,0+5;1,0+5;2,0+4;", "a scroll: the cells that differ written");
    check(screen.chars[0][3] == 0x4E2D && screen.chars[1][1] == 'b' && screen.chars[2][0] == ' ' && screen.cursor_size == 0,
          "the rows moved up, the last blank, the cursor hidden");
    cob_term_event event;
    static const int32_t keys[] = {
        'x', COB_KEY_UP | COB_KEY_SHIFT, COB_KEY_F1 + 4, COB_KEY_CTRL | 'a', COB_KEY_ALT | 'x', '@', COB_KEY_ENTER,
        COB_KEY_TAB | COB_KEY_SHIFT, COB_KEY_BACKSPACE, 'z', 'z', 0x1F600,
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (cob_term_wait(-1, &event) != keys[i]) {
            check(false, "the console's keys as the decoder of a terminal's bytes makes them");
            break;
        }
    check(cob_term_wait(0, &event) == COB_KEY_NONE, "no record in time");
    check(cob_term_wait(-1, &event) == COB_KEY_MOUSE && event.button == COB_MOUSE_LEFT && event.action == COB_MOUSE_PRESS &&
              event.row == 1 && event.column == 2,
          "a click");
    check(cob_term_wait(-1, &event) == COB_KEY_MOUSE && event.action == COB_MOUSE_MOVE && event.column == 3, "a drag");
    check(cob_term_wait(-1, &event) == COB_KEY_MOUSE && event.action == COB_MOUSE_RELEASE && event.button == COB_MOUSE_LEFT,
          "the button let go");
    check(cob_term_wait(-1, &event) == COB_KEY_MOUSE && event.button == COB_MOUSE_WHEEL_UP, "the wheel turned away");
    screen.rows = 2;
    screen.columns = 4;
    check(cob_term_wait(-1, &event) == COB_KEY_RESIZE, "the console's new size");
    cob_term_size(&rows, &columns);
    check(rows == 2 && columns == 4, "the model takes it");
    check(cob_term_wait(-1, &event) == COB_KEY_ENDED, "an error reading the console ends the input");
    cob_term_bell();
    check(screen.bells == 1, "the bell");
    cob_finish();
    check(screen.close_calls == 1 && screen.handled_at_close, "the console given back, the signal handler still there");
    start(COB_SCREEN_DRIVER_CONSOLE, NULL, 0);
    cob_term_open();
    check(screen.open_calls == 1 && cob_term_driver_in_use() != &cob_term_console_driver, "no console: the Stream driver instead");
    cob_term_end();
}

static void test_os_terminal(void)
{
    int32_t rows;
    int32_t columns;
    cob_os_terminal_modes modes;
    int erase;
    int fd = cob_os_open("term-unit.txt", COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE);
    check(!cob_os_is_terminal(fd), "a file is no terminal");
    check(cob_os_terminal_size(fd, &rows, &columns) == -1, "and tells no size");
    check(cob_os_terminal_raw(fd, &modes, &erase) == -1, "nor can it be made raw");
    if (cob_os_is_terminal(COB_OS_STDOUT))
        check(cob_os_terminal_size(COB_OS_STDOUT, &rows, &columns) == 0 && rows > 0 && columns > 0, "a terminal's size");
    cob_os_write(fd, "keys", 4);
    cob_os_close(fd);
    fd = cob_os_open("term-unit.txt", COB_OS_READ);
    char bytes[8];
    check(cob_os_read_wait(fd, bytes, sizeof bytes, 100) == 4 && same_bytes(bytes, 4, "keys", 4), "read with a wait");
    check(cob_os_read_wait(fd, bytes, sizeof bytes, -1) == -1, "the end of a file");
    cob_os_close(fd);
    cob_os_remove("term-unit.txt");
    int64_t before = cob_os_monotonic_ms();
    check(cob_os_monotonic_ms() >= before && before >= 0, "the monotonic clock");
}

/* While the screen holds the terminal, plain DISPLAY writes at its cursor
 * (on a line of its own after a screen's DISPLAY, the screen scrolled past
 * its last line) and plain ACCEPT reads a line from its keys, echoed. */
static void test_console_on_screen(void)
{
    static const segment input[] = { SEG("ab\x7f" "cd\rlast") };
    static cob_screen_item title[] = {
        { "Title", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, 0, 1, 3, -1, -1, 5, 0 },
    };
    static char line[6];
    static cob_field line_field = { (unsigned char *)line, &alnum, 6 };
    static cob_field hello = { (unsigned char *)"hello", &alnum, 5 };
    start(COB_SCREEN_DRIVER_DUMP, input, 1);
    cob_term_set_size(3, 10);
    cob_screen_display(title, 1, 0, 0);
    cob_file *console = cob_console(0);
    cob_display(console, &hello);
    cob_display_end(console, 1);
    cob_accept(&line_field);
    check(same_bytes(line, 6, "acd   ", 6), "a plain ACCEPT reads the screen's keys, Backspace taken");
    check_model("screen 3 x 10, cursor 2, 0\n"
                " 0|hello\n"
                " 1|acd\n"
                " 2|\n",
                "plain DISPLAY and ACCEPT on the screen, which scrolled");
    cob_accept(&line_field);
    check(same_bytes(line, 6, "last  ", 6), "the input's end ends a line typed");
}

/* A plain ACCEPT on the screen goes on below at the right edge (the screen
 * scrolls), and both Backspace keys take characters out across the lines. */
static void test_console_line_wraps(void)
{
    static const segment input[] = { SEG("abcdefghijkl\x08\x7f\x7fY\r") };
    static char line[12];
    static cob_field line_field = { (unsigned char *)line, &alnum, 12 };
    static cob_field hello = { (unsigned char *)"hello", &alnum, 5 };
    start(COB_SCREEN_DRIVER_VT, input, 1);
    fake.rows = 2;
    fake.columns = 10;
    cob_term_open();
    cob_file *console = cob_console(0);
    cob_display(console, &hello);
    cob_display_end(console, 1);
    cob_accept(&line_field);
    check(same_bytes(line, 12, "abcdefghiY  ", 12), "a plain ACCEPT over two lines, with Backspace and Ctrl+Backspace");
    check_model("screen 2 x 10, cursor 1, 0\n"
                " 0|abcdefghiY\n"
                " 1|\n",
                "the typed line wrapped, scrolled and erased back over the edge");
    cob_term_end();
}

/* ACCEPT FROM LINES and COLUMNS tell the terminal's size without opening
 * the screen on it. */
static void test_size_unopened(void)
{
    start(COB_SCREEN_DRIVER_VT, NULL, 0);
    fake.rows = 30;
    fake.columns = 100;
    check(cob_screen_lines() == 30 && cob_screen_columns() == 100, "LINES and COLUMNS are the terminal's");
    check(fake.raw_calls == 0 && fake.captured_length == 0, "LINES and COLUMNS leave the terminal as it was");
    cob_term_end();
}

/* A screen resized again and again, each time a little larger, fits the
 * freestanding layer's memory: its storage grows by doubling. */
/* Positions at the ends of the 32-bit range (LINE and COLUMN PLUS of a large value) are past the screen, nothing
 * shown there, never an overflow. */
static void test_far_positions(void)
{
    static cob_screen_item items[] = {
        { "A", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, COB_SCREEN_COLUMN_PLUS, 1, INT32_MAX, -1, -1, 1, 0 },
        { "B", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, COB_SCREEN_LINE_PLUS | COB_SCREEN_COLUMN_PLUS, INT32_MAX, INT32_MAX, -1, -1, 1, 0 },
        { "C", NULL, NULL, NULL, COB_SCREEN_LITERAL, -1, 0, INT32_MIN, INT32_MIN, -1, -1, 1, 0 },
    };
    start(COB_SCREEN_DRIVER_DUMP, NULL, 0);
    cob_term_set_size(2, 4);
    cob_screen_display(items, 3, 0, 0);
    check_model("screen 2 x 4, cursor -2147483648, -2147483647\n"
                " 0|\n"
                " 1|\n",
                "items placed past the screen show nothing");
}

static void test_growing_resizes(void)
{
    start(COB_SCREEN_DRIVER_DUMP, NULL, 0);
    bool ok = true;
    for (int32_t rows = COB_TERM_ROWS; ok && rows <= 600; rows += 3)
        ok = cob_term_set_size(rows, 100);
    check(ok, "a screen grown a row at a time to 600 by 100");
    cob_term_reset_model();
}

int main(void)
{
    test_model();
    test_scroll();
    test_decoder();
    test_decoder_erase();
    test_decoder_split();
    test_key_wait();
    test_key_late_rest();
    test_dump_driver();
    test_stream_driver();
    test_display();
    test_display_clauses();
    test_accept_fields();
    test_accept_editing();
    test_accept_auto_secure();
    test_accept_checks();
    test_accept_clauses();
    test_accept_numeric();
    test_crt_status();
    test_cursor_and_resize();
    test_console_on_screen();
    test_vt_driver();
    test_console_driver();
    test_os_terminal();
    test_size_unopened();
    test_console_line_wraps();
    test_growing_resizes();
    test_far_positions();
    cob_term_end();
    cob_term_set_io(NULL);
    cob_term_set_console(NULL);
    say(failures ? "screen unit checks failed\n" : "screen unit checks passed\n");
    cob_finish();
    return failures != 0;
}
