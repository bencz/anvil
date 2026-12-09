/* Keys and events (term.h, docs/SCREEN.md): the decoder of a device's
 * bytes, the event queue, and the wait for the next event.
 *
 * The escape sequences are ECMA-48's as xterm and the terminals that follow
 * it send them: CSI (Escape [) with parameters and a final byte, SS3
 * (Escape O) with one byte; a modifier parameter is 1 plus Shift 1, Alt 2,
 * Ctrl 4, Meta 8.  Keys: CSI A to D and H, F (arrows, Home, End), CSI P to
 * S and SS3 P to S (F1 to F4), CSI n ~ (VT220's 2 Ins, 3 Del, 5 PgUp,
 * 6 PgDn, 11 to 24 F1 to F12; 1 and 7 Home, 4 and 8 End), CSI [ A to E (the
 * Linux console's F1 to F5), CSI Z (Shift+Tab), CSI code ; m u and
 * CSI 27 ; m ; code ~ (a key named by its code); bracketed paste is
 * CSI 200 ~ ... CSI 201 ~; mouse reports are SGR's CSI < b ; x ; y M or m
 * (mode 1006) and X10's CSI M b x y. */
#include "term.h"

enum { ESC = 0x1B, MOD_SHIFT = 1, MOD_ALT = 2, MOD_CTRL = 4, MOD_META = 8 };

/* The keys of a final byte after CSI (with modifiers: CSI 1 ; m final) or
 * after SS3. */
static const struct {
    unsigned char final;
    int32_t key;
} finals[] = {
    { 'A', COB_KEY_UP }, { 'B', COB_KEY_DOWN }, { 'C', COB_KEY_RIGHT }, { 'D', COB_KEY_LEFT }, { 'H', COB_KEY_HOME },
    { 'F', COB_KEY_END }, { 'P', COB_KEY_F1 }, { 'Q', COB_KEY_F1 + 1 }, { 'R', COB_KEY_F1 + 2 }, { 'S', COB_KEY_F1 + 3 },
};

/* The keys of CSI n ~. */
static const struct {
    unsigned char number;
    int32_t key;
} tildes[] = {
    { 1, COB_KEY_HOME }, { 2, COB_KEY_INSERT }, { 3, COB_KEY_DELETE }, { 4, COB_KEY_END }, { 5, COB_KEY_PAGE_UP },
    { 6, COB_KEY_PAGE_DOWN }, { 7, COB_KEY_HOME }, { 8, COB_KEY_END }, { 11, COB_KEY_F1 }, { 12, COB_KEY_F1 + 1 },
    { 13, COB_KEY_F1 + 2 }, { 14, COB_KEY_F1 + 3 }, { 15, COB_KEY_F1 + 4 }, { 17, COB_KEY_F1 + 5 }, { 18, COB_KEY_F1 + 6 },
    { 19, COB_KEY_F1 + 7 }, { 20, COB_KEY_F1 + 8 }, { 21, COB_KEY_F1 + 9 }, { 23, COB_KEY_F1 + 10 }, { 24, COB_KEY_F1 + 11 },
};

/* What a terminal sends after a pasted text. */
static const unsigned char paste_end[] = { ESC, '[', '2', '0', '1', '~' };

typedef struct run {
    cob_term_decoder *decoder;
    cob_term_emit emit;
    void *sink;
    int64_t now;
} run;

static void put(const run *r, int32_t key)
{
    cob_term_event event = { key, 0, 0, 0, 0 };
    r->emit(r->sink, &event);
}

/* The modifier bits of a parameter (1 + bits) as key bits; Meta is Alt. */
static int32_t modifiers(int64_t parameter)
{
    int64_t bits = parameter > 1 ? parameter - 1 : 0;
    int32_t key = 0;
    if (bits & MOD_SHIFT)
        key |= COB_KEY_SHIFT;
    if (bits & (MOD_ALT | MOD_META))
        key |= COB_KEY_ALT;
    if (bits & MOD_CTRL)
        key |= COB_KEY_CTRL;
    return key;
}

static void hold(const run *r, unsigned char b)
{
    r->decoder->held[0] = b;
    r->decoder->held_length = 1;
    r->decoder->held_since = r->now;
}

/* The bytes held of a UTF-8 character that is not whole or not valid: each
 * a replacement character. */
static void flush_character(const run *r)
{
    size_t count = r->decoder->held_length;
    r->decoder->held_length = 0;
    for (size_t i = 0; i < count; i++)
        put(r, 0xFFFD);
}

/* A control byte typed: the keys of their own, else Ctrl with its letter;
 * a 0 byte is no key. */
static void control_byte(const run *r, unsigned char b)
{
    cob_term_decoder *d = r->decoder;
    if (b == '\t')
        put(r, COB_KEY_TAB);
    else if (b == 0x08 || b == 0x7F)
        put(r, !d->keyboard || b == d->erase ? COB_KEY_BACKSPACE : COB_KEY_BACKSPACE | COB_KEY_CTRL);
    else if (b >= 1 && b <= 26)
        put(r, COB_KEY_CTRL | (int32_t)('a' + b - 1));
    else if (b)
        put(r, COB_KEY_CTRL | (int32_t)(b + 0x40));
}

/* A byte that is no part of a sequence: a character's, the end of a line,
 * a control key. */
static void text_byte(const run *r, unsigned char b)
{
    cob_term_decoder *d = r->decoder;
    bool folds = !d->keyboard || d->paste;
    if (folds && b == '\n' && d->after_return) {
        d->after_return = false;
        return;
    }
    d->after_return = b == '\r';
    if (b == '\f' && d->snapshots && !d->keyboard)
        put(r, COB_KEY_SNAPSHOT);
    else if (b == '\r' || (folds && b == '\n'))
        put(r, COB_KEY_ENTER);
    else if (b == '\n')
        put(r, COB_KEY_ENTER | COB_KEY_CTRL);
    else if (cob_utf8_length(b) > 1)
        hold(r, b);
    else if (b >= 0x80)
        put(r, 0xFFFD);
    else if (b < 0x20 || b == 0x7F)
        control_byte(r, b);
    else
        put(r, b);
}

/* A byte that continues the UTF-8 character held. */
static void character_byte(const run *r, unsigned char b)
{
    cob_term_decoder *d = r->decoder;
    d->held[d->held_length++] = b;
    size_t want = cob_utf8_length(d->held[0]);
    if (d->held_length < want)
        return;
    size_t used;
    uint32_t ch = cob_utf8_decode((const char *)d->held, want, &used);
    if (used != want) {
        flush_character(r);
        return;
    }
    d->held_length = 0;
    put(r, (int32_t)ch);
}

/* A key named by its code (CSI u, xterm's modifyOtherKeys, Escape with a
 * byte), with the modifier parameter. */
static void key_with_modifiers(const run *r, int64_t code, int64_t parameter)
{
    int32_t mods = modifiers(parameter);
    switch (code) {
    case '\r':
        put(r, COB_KEY_ENTER | mods);
        return;
    case ESC:
        put(r, COB_KEY_ESCAPE | mods);
        return;
    case '\t':
        put(r, COB_KEY_TAB | mods);
        return;
    case 0x08:
    case 0x7F:
        put(r, COB_KEY_BACKSPACE | mods);
        return;
    default:
        break;
    }
    if (code >= 1 && code <= 26) {
        /* A control byte (Ctrl and Alt with a letter): Ctrl with its letter. */
        code += 'a' - 1;
        mods |= COB_KEY_CTRL;
    }
    if (code < 0x20 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
        return;
    if (!(mods & (COB_KEY_CTRL | COB_KEY_ALT))) {
        /* Shift with a character: the character it types. */
        put(r, (int32_t)(code >= 'a' && code <= 'z' && (mods & COB_KEY_SHIFT) ? code - ('a' - 'A') : code));
        return;
    }
    if (code >= 'A' && code <= 'Z') {
        code += 'a' - 'A';
        mods |= COB_KEY_SHIFT;
    }
    put(r, (int32_t)code | mods);
}

/* A mouse report: `b` the button with xterm's flags (0 left, 1 middle,
 * 2 right, 3 a release in X10's form; 32 a move, 64 the wheel, 128 the
 * buttons past the fifth; 4, 8 and 16 the modifiers), at the cell (row,
 * column) from 0. */
/* The button byte of a mouse report (xterm's, X10's and SGR's): the button in the low two bits (3: X10's release),
 * motion, the wheel and the extra buttons in the bits above. */
enum { MOUSE_BUTTON = 3, MOUSE_RELEASE_X10 = 3, MOUSE_MOTION = 32, MOUSE_WHEEL = 64, MOUSE_EXTRA = 128, X10_OFFSET = 32 };

static void mouse(const run *r, int64_t b, int64_t row, int64_t column, bool release)
{
    cob_term_decoder *d = r->decoder;
    cob_term_event event = { COB_KEY_MOUSE, 0, 0, 0, 0 };
    event.row = row < 0 ? 0 : row > INT32_MAX ? INT32_MAX : (int32_t)row;
    event.column = column < 0 ? 0 : column > INT32_MAX ? INT32_MAX : (int32_t)column;
    event.action = (b & MOUSE_MOTION) ? COB_MOUSE_MOVE : release ? COB_MOUSE_RELEASE : COB_MOUSE_PRESS;
    int64_t button = b & MOUSE_BUTTON;
    if (b & MOUSE_EXTRA)
        event.button = COB_MOUSE_OTHER;
    else if (b & MOUSE_WHEEL)
        event.button = button == 0 ? COB_MOUSE_WHEEL_UP : button == 1 ? COB_MOUSE_WHEEL_DOWN : COB_MOUSE_OTHER;
    else if (button == MOUSE_RELEASE_X10 && event.action != COB_MOUSE_MOVE) {
        /* X10's release names no button: the one down. */
        event.action = COB_MOUSE_RELEASE;
        event.button = d->mouse_down;
    } else
        event.button = button == 0 ? COB_MOUSE_LEFT : button == 1 ? COB_MOUSE_MIDDLE : button == 2 ? COB_MOUSE_RIGHT : COB_MOUSE_OTHER;
    if (event.action == COB_MOUSE_PRESS)
        d->mouse_down = event.button;
    r->emit(r->sink, &event);
}

static int32_t final_key(unsigned char final)
{
    for (size_t i = 0; i < sizeof finals / sizeof finals[0]; i++)
        if (finals[i].final == final)
            return finals[i].key;
    return COB_KEY_NONE;
}

static int32_t tilde_key(int64_t number)
{
    for (size_t i = 0; i < sizeof tildes / sizeof tildes[0]; i++)
        if (tildes[i].number == number)
            return tildes[i].key;
    return COB_KEY_NONE;
}

/* A whole CSI sequence: `p` its bytes after CSI, the final one last.  An
 * unknown one makes no key. */
static void csi(const run *r, const unsigned char *p, size_t length)
{
    unsigned char final = p[length - 1];
    unsigned char prefix = 0;
    size_t i = 0;
    if (i + 1 < length && p[i] >= '<' && p[i] <= '?')
        prefix = p[i++];
    int64_t parameters[4] = { 0, 0, 0, 0 };
    int count = 0;
    bool sub = false;
    for (; i + 1 < length; i++) {
        unsigned char c = p[i];
        if (c >= '0' && c <= '9') {
            if (!count)
                count = 1;
            if (!sub && parameters[count - 1] < INT32_MAX)
                parameters[count - 1] = parameters[count - 1] * 10 + (c - '0');
        } else if (c == ';') {
            if (!count)
                count = 1;
            if (count == 4)
                return;
            count++;
            sub = false;
        } else if (c == ':') {
            sub = true;
        } else {
            return;
        }
    }
    if (prefix == '<' && (final == 'M' || final == 'm')) {
        mouse(r, parameters[0], parameters[2] - 1, parameters[1] - 1, final == 'm');
        return;
    }
    if (prefix)
        return;
    int32_t key;
    if (final == '~') {
        if (parameters[0] == 200)
            r->decoder->paste = true;
        else if (parameters[0] == 27)
            key_with_modifiers(r, parameters[2], parameters[1]);
        else if ((key = tilde_key(parameters[0])) != COB_KEY_NONE)
            put(r, key | modifiers(parameters[1]));
    } else if (final == 'u') {
        key_with_modifiers(r, parameters[0], parameters[1]);
    } else if (final == 'Z') {
        put(r, COB_KEY_TAB | COB_KEY_SHIFT);
    } else if ((key = final_key(final)) != COB_KEY_NONE) {
        put(r, key | modifiers(parameters[1]));
    }
}

static void feed(const run *r, unsigned char b);

/* A byte of an escape sequence (the bytes held start with Escape). */
static void sequence_byte(const run *r, unsigned char b)
{
    cob_term_decoder *d = r->decoder;
    size_t n = d->held_length;
    if (n == 1) {
        if (b == '[' || b == 'O') {
            d->held[d->held_length++] = b;
        } else if (d->keyboard && b == ESC) {
            /* Two Escapes: the first a key, the second held. */
            put(r, COB_KEY_ESCAPE);
            d->held_since = r->now;
        } else if (d->keyboard && b >= 0x80) {
            d->held_length = 0;
            text_byte(r, b);
        } else if (d->keyboard) {
            d->held_length = 0;
            key_with_modifiers(r, b, 1 + MOD_ALT);
        } else {
            d->held_length = 0;
            put(r, COB_KEY_ESCAPE);
            feed(r, b);
        }
        return;
    }
    if (n >= 3 && d->held[2] == 'M') {
        /* X10's mouse report: three bytes, each X10_OFFSET more than its value (row and column from 1). */
        d->held[d->held_length++] = b;
        if (d->held_length < 6)
            return;
        d->held_length = 0;
        mouse(r, d->held[3] - X10_OFFSET, d->held[5] - X10_OFFSET - 1, d->held[4] - X10_OFFSET - 1, false);
        return;
    }
    if (b < 0x20 || b >= 0x7F) {
        /* No sequence's byte: the sequence is dropped and the byte is a key
         * (an Escape the start of the next sequence). */
        d->held_length = 0;
        feed(r, b);
        return;
    }
    if (d->held[1] == 'O') {
        /* SS3 and its key, after the parameters some terminals give it:
         * "1;2" or "2", the last one the modifiers. */
        if ((b >= '0' && b <= '9') || b == ';') {
            if (n < COB_DECODE_HELD)
                d->held[d->held_length++] = b;
            return;
        }
        d->held_length = 0;
        int64_t parameter = 0;
        for (size_t i = 2; i < n; i++)
            parameter = d->held[i] == ';' ? 0 : parameter < INT32_MAX ? parameter * 10 + (d->held[i] - '0') : parameter;
        int32_t key = final_key(b);
        if (key == COB_KEY_NONE && b == 'M')
            key = COB_KEY_ENTER;
        if (key != COB_KEY_NONE)
            put(r, key | modifiers(parameter));
        return;
    }
    if (n == 3 && d->held[2] == '[') {
        d->held_length = 0;
        if (b >= 'A' && b <= 'E')
            put(r, COB_KEY_F1 + (b - 'A'));
        return;
    }
    if (b >= 0x40 && !(n == 2 && (b == '[' || b == 'M'))) {
        bool whole = n < COB_DECODE_HELD;
        if (whole)
            d->held[n++] = b;
        d->held_length = 0;
        if (whole)
            csi(r, d->held + 2, n - 2);
        return;
    }
    /* A longer sequence is dropped at its final byte. */
    if (n < COB_DECODE_HELD)
        d->held[d->held_length++] = b;
}

/* A byte of pasted text: text, up to the paste's end; an Escape in it is
 * dropped. */
static void paste_byte(const run *r, unsigned char b)
{
    cob_term_decoder *d = r->decoder;
    if (d->held_length || b == ESC) {
        if (b == paste_end[d->held_length]) {
            d->held[d->held_length++] = b;
            if (d->held_length == sizeof paste_end) {
                d->held_length = 0;
                d->paste = false;
            }
            return;
        }
        size_t n = d->held_length;
        d->held_length = 0;
        for (size_t i = 1; i < n; i++)
            text_byte(r, paste_end[i]);
        if (b == ESC)
            hold(r, b);
        else
            text_byte(r, b);
        return;
    }
    text_byte(r, b);
}

static void feed(const run *r, unsigned char b)
{
    cob_term_decoder *d = r->decoder;
    if (d->held_length && d->held[0] != ESC) {
        if ((b & 0xC0) == 0x80) {
            character_byte(r, b);
            return;
        }
        flush_character(r);
    }
    if (d->paste)
        paste_byte(r, b);
    else if (d->held_length)
        sequence_byte(r, b);
    else if (b == ESC)
        hold(r, b);
    else
        text_byte(r, b);
}

void cob_term_decode(cob_term_decoder *decoder, const unsigned char *bytes, size_t length, int64_t now, cob_term_emit emit,
                     void *sink)
{
    run r = { decoder, emit, sink, now };
    for (size_t i = 0; i < length; i++)
        feed(&r, bytes[i]);
}

void cob_term_decode_flush(cob_term_decoder *decoder, cob_term_emit emit, void *sink)
{
    run r = { decoder, emit, sink, 0 };
    size_t n = decoder->held_length;
    if (!n)
        return;
    if (decoder->held[0] != ESC) {
        flush_character(&r);
        return;
    }
    decoder->held_length = 0;
    if (decoder->paste) {
        for (size_t i = 1; i < n; i++)
            text_byte(&r, paste_end[i]);
    } else if (n == 1) {
        put(&r, COB_KEY_ESCAPE);
    } else if (n == 2) {
        /* Escape and [ or O, no more: Alt with it from a terminal, else the
         * two keys. */
        if (decoder->keyboard) {
            key_with_modifiers(&r, decoder->held[1], 1 + MOD_ALT);
        } else {
            put(&r, COB_KEY_ESCAPE);
            text_byte(&r, decoder->held[1]);
        }
    }
}

int64_t cob_term_decode_hold_left(const cob_term_decoder *decoder, int64_t now)
{
    /* Escape and two bytes more are a sequence, not keys: they wait for the rest however long it takes. */
    bool sequence = decoder->held[0] == ESC && (decoder->paste || decoder->held_length >= 3);
    if (!decoder->held_length || sequence)
        return -1;
    int64_t left = decoder->held_since + COB_DECODE_HOLD_MS - now;
    return left < 0 ? 0 : left;
}

/* The queue: a ring of events.  The device is read only while it is empty,
 * at most READ_BYTES at a time, and a byte makes at most a few events, so
 * it never fills; an event past it would be lost. */
enum { QUEUE_SIZE = 1024, READ_BYTES = 128, READ_SLICE_MS = 100 };

static struct {
    cob_term_event events[QUEUE_SIZE];
    uint32_t head;
    uint32_t count;
    cob_term_decoder decoder;
    bool ended;
} queue;

void cob_term_post(const cob_term_event *event)
{
    if (event->key == COB_KEY_NONE || queue.count == QUEUE_SIZE)
        return;
    if (event->key == COB_KEY_MOUSE && event->action == COB_MOUSE_MOVE && queue.count) {
        /* A move right after another is one move, to the last cell. */
        cob_term_event *last = &queue.events[(queue.head + queue.count - 1) % QUEUE_SIZE];
        if (last->key == COB_KEY_MOUSE && last->action == COB_MOUSE_MOVE) {
            *last = *event;
            return;
        }
    }
    queue.events[(queue.head + queue.count) % QUEUE_SIZE] = *event;
    queue.count++;
}

void cob_term_post_key(int32_t key)
{
    cob_term_event event = { key, 0, 0, 0, 0 };
    cob_term_post(&event);
}

static void emit(void *sink, const cob_term_event *event)
{
    (void)sink;
    cob_term_post(event);
}

void cob_term_drop_events(void)
{
    queue.head = 0;
    queue.count = 0;
    queue.decoder.held_length = 0;
    queue.decoder.paste = false;
    queue.decoder.after_return = false;
    queue.ended = false;
}

static bool take(cob_term_event *event)
{
    if (!queue.count)
        return false;
    *event = queue.events[queue.head];
    queue.head = (queue.head + 1) % QUEUE_SIZE;
    queue.count--;
    return true;
}

int32_t cob_term_wait(int32_t milliseconds, cob_term_event *event)
{
    cob_term_open();
    const cob_term_driver *driver = cob_term_driver_in_use();
    int64_t deadline = milliseconds < 0 ? -1 : cob_os_monotonic_ms() + milliseconds;
    cob_term_event none = { COB_KEY_NONE, 0, 0, 0, 0 };
    /* The device is read at least once, so a key typed ahead comes even
     * with no time to wait. */
    bool read = false;
    for (;;) {
        if (take(event)) {
            if (event->key != COB_KEY_SNAPSHOT)
                return event->key;
            if (driver->snapshot)
                driver->snapshot();
            continue;
        }
        if (queue.ended) {
            *event = none;
            event->key = COB_KEY_ENDED;
            return COB_KEY_ENDED;
        }
        if (driver->poll) {
            driver->poll();
            if (queue.count)
                continue;
        }
        cob_term_refresh(true);
        int64_t now = cob_os_monotonic_ms();
        int64_t hold_left = cob_term_decode_hold_left(&queue.decoder, now);
        if (hold_left == 0) {
            /* The rest of what is held may have come meanwhile: what the device has now is read before the hold ends. */
            unsigned char pending[READ_BYTES];
            int64_t got = cob_term_input(driver, pending, sizeof pending, 0);
            if (got > 0) {
                cob_term_decode(&queue.decoder, pending, (size_t)got, now, emit, NULL);
                continue;
            }
            queue.ended = got < 0;
            cob_term_decode_flush(&queue.decoder, emit, NULL);
            continue;
        }
        if (deadline >= 0 && now >= deadline && read) {
            *event = none;
            return COB_KEY_NONE;
        }
        int64_t wait = deadline < 0 ? -1 : deadline > now ? deadline - now : 0;
        if (hold_left > 0 && (wait < 0 || hold_left < wait))
            wait = hold_left;
        /* A driver that tells the device's size looks at it at least this
         * often, so a resize comes while the program waits. */
        if (driver->poll && (wait < 0 || wait > READ_SLICE_MS))
            wait = READ_SLICE_MS;
        queue.decoder.keyboard = driver->keyboard;
        queue.decoder.snapshots = driver->snapshots;
        if (driver->events && !cob_term_ahead_waiting()) {
            int64_t records = driver->events((int32_t)wait);
            read = true;
            if (records < 0) {
                queue.ended = true;
                cob_term_decode_flush(&queue.decoder, emit, NULL);
            }
            continue;
        }
        unsigned char bytes[READ_BYTES];
        int64_t got = cob_term_input(driver, bytes, sizeof bytes, (int32_t)wait);
        read = true;
        if (got < 0) {
            queue.ended = true;
            cob_term_decode_flush(&queue.decoder, emit, NULL);
            continue;
        }
        cob_term_decode(&queue.decoder, bytes, (size_t)got, cob_os_monotonic_ms(), emit, NULL);
    }
}

void cob_term_set_erase(int erase)
{
    queue.decoder.erase = erase;
}
