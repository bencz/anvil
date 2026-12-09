/* The terminal layer of coblib (docs/SCREEN.md): the screen model, the keys
 * and events decoded from a device's bytes, and the drivers that show the
 * model and read the keys (VT, Dump, Stream).  The COBOL screen runtime
 * (term_cobol.c, cob_screen.h) works on the model and the event queue only;
 * the drivers are the only code that does terminal I/O.  coblib is
 * single-threaded: there is one model, one queue and one driver. */
#ifndef COB_TERM_H
#define COB_TERM_H

#include "cob_internal.h"

/* A cell's attribute: the foreground color in the low four bits and the
 * background in the next four (blue 1, green 2, red 4, bright 8: the 16
 * colors of the PC's text modes, COBOL's 0-7 and their bright forms), then
 * the other renditions. */
enum {
    COB_ATTR_FORE = 0x000F,
    COB_ATTR_BACK = 0x00F0,
    COB_ATTR_BACK_SHIFT = 4,
    COB_ATTR_BRIGHT = 0x0008,
    COB_ATTR_BOLD = 0x0100,
    COB_ATTR_DIM = 0x0200,
    COB_ATTR_UNDERLINE = 0x0400,
    COB_ATTR_BLINK = 0x0800,
    COB_ATTR_REVERSE = 0x1000,
    COB_ATTR_STANDARD = 0x0007
};

/* A cell: a character with its width (a wide character's second cell
 * continues it and holds 0), a combining mark that goes on it, and its
 * attribute. */
enum { COB_CELL_WHOLE = 0, COB_CELL_WIDE_FIRST = 1, COB_CELL_WIDE_SECOND = 2 };

typedef struct cob_term_cell {
    uint32_t ch;
    uint32_t mark;
    uint16_t attr;
    uint8_t part;
} cob_term_cell;

/* The screen's size when no driver tells another: the 24 by 80 of the
 * terminals COBOL screens are written for.  A model larger than
 * COB_TERM_MOST_CELLS is refused. */
enum { COB_TERM_ROWS = 24, COB_TERM_COLUMNS = 80, COB_TERM_MOST_CELLS = 1 << 20 };

enum { COB_CURSOR_HIDDEN = 0, COB_CURSOR_NORMAL = 1, COB_CURSOR_INSERT = 2 };

/* Character widths (term_width.c). */
/* The columns a character takes on a terminal: 0 for a mark that goes on
 * the character before it, 2 for a wide one, else 1. */
int cob_char_width(uint32_t ch);

/* a + b held within int32_t: a position past the screen (a large LINE or COLUMN) is as good as any other past it. */
static inline int32_t cob_term_add(int32_t a, int32_t b)
{
    int64_t sum = (int64_t)a + b;
    return sum > INT32_MAX ? INT32_MAX : sum < INT32_MIN ? INT32_MIN : (int32_t)sum;
}

/* The screen model (term_screen.c).  Rows and columns count from 0; the
 * cursor may stand outside the screen.  Every operation brings what it
 * writes within the screen and marks the rows it changed. */
void cob_term_size(int32_t *rows, int32_t *columns);
/* A new size: the cells that still fit kept from the top left, new ones
 * blank, the cursor brought above the last row and column; false when it
 * cannot be had. */
bool cob_term_set_size(int32_t rows, int32_t columns);
/* `text` (UTF-8) from (row, column) on that row only, each character in its
 * cell, what lies past the screen's edges not shown; the column after it. */
int32_t cob_term_write(int32_t row, int32_t column, const char *text, size_t length, uint16_t attr);
/* One character (a mark goes on the cell before `column`); its width. */
int cob_term_put(int32_t row, int32_t column, uint32_t ch, uint16_t attr);
/* The rectangle (corners within or outside the screen) moved up by `rows`
 * (down when negative) and left by `columns` (right when negative), what is
 * uncovered blank in `attr`; with both 0 the rectangle is cleared. */
void cob_term_scroll(int32_t top, int32_t left, int32_t bottom, int32_t right, int32_t rows, int32_t columns, uint16_t attr);
void cob_term_clear(int32_t top, int32_t left, int32_t bottom, int32_t right, uint16_t attr);
void cob_term_cursor(int32_t *row, int32_t *column);
void cob_term_set_cursor(int32_t row, int32_t column);
/* The cursor's shape (COB_CURSOR_*) before the call; then `shape` unless
 * it is negative. */
int cob_term_cursor_shape(int shape);
/* The depth of held updates changed by `by` (never below 0), returned: a
 * driver shows the model once it is 0 again. */
int32_t cob_term_hold(int32_t by);
/* A row's cells (`row` within the screen), for the drivers. */
const cob_term_cell *cob_term_row(int32_t row);
/* For the driver that shows the model: the rows changed since the last call
 * (one flag a row into `changed`, `rows` of them), cleared; and the count of
 * rows the whole screen scrolled up (down: less) since the model began. */
void cob_term_take_changes(uint8_t *changed, int32_t rows);
int64_t cob_term_scrolled(void);
/* The model back to its first state: blank, the default size, the cursor
 * at the top left and shown (the unit checks start each case so; a program
 * has one screen for its whole run). */
void cob_term_reset_model(void);

/* The model as text (the Dump driver's format, docs/SCREEN.md), written in
 * pieces through `write`. */
typedef void (*cob_term_writer)(void *context, const char *text, size_t length);
void cob_term_dump(cob_term_writer write, void *context);

/* Keys.  A key is a character's code point, or a named key from
 * COB_KEY_NAMED on, with modifier bits; a control byte typed is Ctrl with
 * its letter.  The other events of the queue follow the keys. */
enum {
    COB_KEY_NONE = 0,
    COB_KEY_SHIFT = 0x1000000,
    COB_KEY_ALT = 0x2000000,
    COB_KEY_CTRL = 0x4000000,
    COB_KEY_MODIFIERS = 0x7000000,
    COB_KEY_NAMED = 0x110000,
    COB_KEY_UP = COB_KEY_NAMED,
    COB_KEY_DOWN,
    COB_KEY_RIGHT,
    COB_KEY_LEFT,
    COB_KEY_HOME,
    COB_KEY_END,
    COB_KEY_PAGE_UP,
    COB_KEY_PAGE_DOWN,
    COB_KEY_INSERT,
    COB_KEY_DELETE,
    COB_KEY_TAB,
    COB_KEY_ENTER,
    COB_KEY_ESCAPE,
    COB_KEY_BACKSPACE,
    COB_KEY_F1,
    COB_KEY_F12 = COB_KEY_F1 + 11,
    COB_KEY_MOUSE,
    COB_KEY_RESIZE,
    COB_KEY_SNAPSHOT,
    COB_KEY_ENDED
};

enum { COB_MOUSE_LEFT, COB_MOUSE_MIDDLE, COB_MOUSE_RIGHT, COB_MOUSE_WHEEL_UP, COB_MOUSE_WHEEL_DOWN, COB_MOUSE_OTHER };
enum { COB_MOUSE_PRESS, COB_MOUSE_RELEASE, COB_MOUSE_MOVE };

/* An event: its key, and for COB_KEY_MOUSE the cell, the button and what
 * it did. */
typedef struct cob_term_event {
    int32_t key;
    int32_t row;
    int32_t column;
    int32_t button;
    int32_t action;
} cob_term_event;

/* The decoder of a device's bytes (term_keys.c): characters in UTF-8, the
 * xterm and ECMA-48 sequences of the cursor, editing and function keys with
 * their modifiers, Alt with a key, bracketed paste, SGR and X10 mouse
 * reports.  The start of a sequence or of a character waits
 * COB_DECODE_HOLD_MS for the rest: a lone Escape is the Escape key then. */
enum { COB_DECODE_HELD = 48, COB_DECODE_HOLD_MS = 50 };

typedef struct cob_term_decoder {
    /* A terminal's keys: Escape with a key is Alt with it, a carriage return
     * Enter and a line feed Ctrl+Enter, `erase` Backspace and the other of
     * DEL and BS Ctrl+Backspace.  Else a stream's (a pipe, a file): the end
     * of a line (CR, LF or both) is Enter, Escape with a byte both keys. */
    bool keyboard;
    int erase;
    /* A form feed is a snapshot of the screen, not a key (the Dump driver's). */
    bool snapshots;
    bool after_return;
    bool paste;
    int32_t mouse_down;
    unsigned char held[COB_DECODE_HELD];
    size_t held_length;
    int64_t held_since;
} cob_term_decoder;

typedef void (*cob_term_emit)(void *sink, const cob_term_event *event);

void cob_term_decode(cob_term_decoder *decoder, const unsigned char *bytes, size_t length, int64_t now, cob_term_emit emit,
                     void *sink);
/* The bytes held, as keys of their own (Escape as the Escape key), once no
 * more come: at the end of the input, or once their time is up. */
void cob_term_decode_flush(cob_term_decoder *decoder, cob_term_emit emit, void *sink);
/* How long the bytes held may still wait at `now` (0 or less: their time is
 * up), or -1 when nothing waits on time. */
int64_t cob_term_decode_hold_left(const cob_term_decoder *decoder, int64_t now);

/* The event queue and the key wait (term_keys.c). */
void cob_term_post(const cob_term_event *event);
void cob_term_post_key(int32_t key);
/* The next event, the device read while the queue is empty, waiting up to
 * `milliseconds` (negative: without a limit): its key into `event` and
 * returned; COB_KEY_NONE when none came in time, COB_KEY_ENDED once the
 * input has ended.  Before it waits, the driver shows the model. */
int32_t cob_term_wait(int32_t milliseconds, cob_term_event *event);
/* The events waiting and the bytes held dropped, the input's end forgotten. */
void cob_term_drop_events(void);
/* The byte the device's Backspace sends (a terminal's erase character). */
void cob_term_set_erase(int erase);

/* The device's I/O, which the drivers use: the standard input and output by
 * default, or a test's (cob_term_set_io).  read: up to `size` bytes once
 * some are there, waiting up to `milliseconds` (negative: no limit); 0 for
 * none in time, -1 at the end of the input.  raw: the terminal's modes
 * saved and its input made raw, its Backspace byte into *erase (0 on
 * success, -1 when it is no terminal); restore puts the modes back; size:
 * the terminal's rows and columns (0 on success, -1 when it tells none). */
typedef struct cob_term_io {
    int64_t (*read)(void *context, void *buffer, size_t size, int32_t milliseconds);
    void (*write)(void *context, const char *bytes, size_t size);
    int (*is_terminal)(void *context);
    int (*raw)(void *context, int *erase);
    void (*restore)(void *context);
    int (*size)(void *context, int32_t *rows, int32_t *columns);
    void *context;
} cob_term_io;

/* NULL: the standard input and output.  Kept, not copied. */
void cob_term_set_io(const cob_term_io *io);
const cob_term_io *cob_term_io_in_use(void);
/* Bytes for the device, kept until cob_term_flush writes them at once,
 * after the console's output. */
void cob_term_out(const char *bytes, size_t length);
void cob_term_flush(void);
/* A character as a device is to show it: a control character as the
 * picture DOS showed for it (term_driver.c). */
uint32_t cob_term_shown(uint32_t ch);

/* A driver (term_driver.c, term_vt.c, term_console.c).  open: whether the
 * device could be had; show: the model's changes shown (force: also while
 * updates are held); poll: before each wait for input, what the device
 * tells besides its input (the size); input: the device's bytes, as the
 * io's read; events: for a device of input records instead of bytes, the
 * records that come within `milliseconds` (negative: no limit) posted as
 * events (cob_term_post), their count returned, 0 when none came in time,
 * -1 at the end of the input; snapshot: a form feed in the input reached
 * (the Dump driver's);
 * bell; end: the device given back; abandon: the device given back at once,
 * nothing more shown, with only what a signal handler may do (a signal that
 * ends the program, an error while the driver ends).  A function may be
 * NULL. */
typedef struct cob_term_driver {
    bool keyboard;
    bool snapshots;
    bool (*open)(void);
    void (*show)(bool force);
    void (*poll)(void);
    int64_t (*input)(void *buffer, size_t size, int32_t milliseconds);
    int64_t (*events)(int32_t milliseconds);
    void (*snapshot)(void);
    void (*bell)(void);
    void (*end)(void);
    void (*abandon)(void);
} cob_term_driver;

extern const cob_term_driver cob_term_vt_driver;
extern const cob_term_driver cob_term_console_driver;

/* The console the Console driver uses: the system's (cob_os_console_device)
 * by default, or a test's (NULL: the system's).  Kept, not copied. */
void cob_term_set_console(const cob_os_console *console);
const cob_os_console *cob_term_console_in_use(void);

/* The driver in use, opened on the first use of the screen (cob_term_open)
 * as cob_screen_driver chose it; ended by cob_finish, a run-time error, or
 * cob_term_end. */
void cob_term_open(void);
const cob_term_driver *cob_term_driver_in_use(void);
/* The screen's size without opening it: the open screen's, else the
 * terminal's the screen would open on, else the model's. */
void cob_term_extent(int32_t *rows, int32_t *columns);
void cob_term_end(void);
/* The driver shows the model unless updates are held (force: even then). */
void cob_term_refresh(bool force);
void cob_term_bell(void);
/* The device has a new size: the model takes it and a COB_KEY_RESIZE event
 * is queued (a driver's, or a test's fake change); false when the model
 * cannot have it. */
bool cob_term_resized(int32_t rows, int32_t columns);
/* How many bells rang since the driver opened (for tests). */
int32_t cob_term_bells(void);
/* The driver's input (its `input`), after the console's input read ahead
 * before the screen opened (at most COB_TERM_READ_AHEAD bytes, the
 * console's buffer); for a driver of events, 0 once those bytes are read. */
enum { COB_TERM_READ_AHEAD = COB_STREAM_BUFFER };
int64_t cob_term_input(const cob_term_driver *driver, void *buffer, size_t size, int32_t milliseconds);
/* Whether bytes read ahead are still to be read. */
bool cob_term_ahead_waiting(void);
/* The console while the screen holds the terminal (term_cobol.c): plain
 * DISPLAY at the screen's cursor, plain ACCEPT a line typed there. */
extern const cob_terminal_console cob_term_console;

/* Screen fields (term_field.c): the text a field shows of `data` (a MOVE
 * into the field) in `out` (its length in bytes), how long up to a NUL
 * byte (0 for BLANK WHEN ZERO of a zero value); the text typed (`length`
 * bytes) stored into the field and MOVEd to its TO item; the FROM item
 * MOVEd to the TO item as it is (nothing typed); whether it is numeric. */
struct cob_screen_item;
int32_t cob_screen_field_text(const struct cob_screen_item *item, const cob_field *data, char *out);
void cob_screen_field_store(const struct cob_screen_item *item, const char *text, int32_t length);
void cob_screen_field_take(const struct cob_screen_item *item);
bool cob_screen_field_numeric(const struct cob_screen_item *item);

#endif
