/* The Console driver (term.h, docs/SCREEN.md): a console of cells and input
 * records, the Windows console, through cob_os_console.  It keeps what the
 * console shows (its front) and writes only what changed: in each changed
 * row the cells from the first that differs to the last, in one call.  The
 * console's input records are the keys, the mouse and resizes; it looks at
 * the window's size before each wait for input.
 *
 * A cell holds one UTF-16 unit: a character past the Basic Multilingual
 * Plane shows as U+FFFD, a wide character takes its two cells marked as
 * the leading and the trailing one, a combining mark is not shown.  The
 * console's attribute has the PC's colors in the order of COB_ATTR_FORE
 * and COB_ATTR_BACK; bold is the bright foreground, dim the plain one,
 * blink the bright background (as the PC's text modes showed them),
 * reverse the two colors traded, underline the console's own. */
#include "term.h"

/* The console's values (wincon.h, winuser.h): the attribute bits of a
 * wide character's two cells and of an underline; the virtual-key codes
 * of the keys that type no character or type a control one; the
 * modifier keys of the control-key state; the mouse's buttons and event
 * flags (the wheel's distance, positive away from the user, in the button
 * state's high 16 bits). */
enum {
    CELL_LEADING = 0x0100,
    CELL_TRAILING = 0x0200,
    CELL_UNDERSCORE = 0x8000,
    VK_BACK = 0x08,
    VK_TAB = 0x09,
    VK_RETURN = 0x0D,
    VK_ESCAPE = 0x1B,
    VK_PRIOR = 0x21,
    VK_NEXT = 0x22,
    VK_END = 0x23,
    VK_HOME = 0x24,
    VK_LEFT = 0x25,
    VK_UP = 0x26,
    VK_RIGHT = 0x27,
    VK_DOWN = 0x28,
    VK_INSERT = 0x2D,
    VK_DELETE = 0x2E,
    VK_F1 = 0x70,
    VK_F12 = 0x7B,
    RIGHT_ALT = 0x0001,
    LEFT_ALT = 0x0002,
    RIGHT_CTRL = 0x0004,
    LEFT_CTRL = 0x0008,
    SHIFT = 0x0010,
    BUTTON_LEFT = 0x0001,
    BUTTON_RIGHT = 0x0002,
    BUTTON_MIDDLE = 0x0004,
    MOUSE_MOVED = 0x0001,
    MOUSE_WHEELED = 0x0004,
    MOUSE_HWHEELED = 0x0008,
    CURSOR_NORMAL_SIZE = 25,
    CURSOR_INSERT_SIZE = 100,
    RECORDS = 64
};

enum { UNKNOWN = -1 };
static const uint32_t UNKNOWN_CHAR = 0xFFFFFFFFu;

/* The named keys of the virtual-key codes. */
static const struct {
    uint32_t virtual_key;
    int32_t key;
} named[] = {
    { VK_BACK, COB_KEY_BACKSPACE }, { VK_TAB, COB_KEY_TAB }, { VK_RETURN, COB_KEY_ENTER }, { VK_ESCAPE, COB_KEY_ESCAPE },
    { VK_PRIOR, COB_KEY_PAGE_UP }, { VK_NEXT, COB_KEY_PAGE_DOWN }, { VK_END, COB_KEY_END }, { VK_HOME, COB_KEY_HOME },
    { VK_LEFT, COB_KEY_LEFT }, { VK_UP, COB_KEY_UP }, { VK_RIGHT, COB_KEY_RIGHT }, { VK_DOWN, COB_KEY_DOWN },
    { VK_INSERT, COB_KEY_INSERT }, { VK_DELETE, COB_KEY_DELETE },
};

static struct {
    bool open;
    const cob_os_console *device;
    cob_term_cell *front;
    size_t capacity;
    uint8_t *changed;
    size_t changed_capacity;
    uint16_t *chars;
    size_t chars_capacity;
    uint16_t *attrs;
    size_t attrs_capacity;
    /* The front's size: 0 rows when the console is to be drawn anew. */
    int32_t rows;
    int32_t columns;
    int64_t scrolled;
    /* The cursor as last set (-1: not known). */
    int32_t cursor_row;
    int32_t cursor_column;
    int32_t cursor_size;
    /* The mouse's buttons down at its last record. */
    uint32_t buttons;
} console;

static bool same(const cob_term_cell *a, const cob_term_cell *b)
{
    return a->ch == b->ch && a->mark == b->mark && a->attr == b->attr && a->part == b->part;
}

/* Storage for the console's cells, a changed flag a row and one row's run. */
static bool reserve(int32_t rows, int32_t columns)
{
    void *front = console.front;
    void *changed = console.changed;
    void *chars = console.chars;
    void *attrs = console.attrs;
    bool ok = cob_reserve(&front, &console.capacity, (size_t)rows * (size_t)columns, sizeof(cob_term_cell), 0) &&
              cob_reserve(&changed, &console.changed_capacity, (size_t)rows, 1, 0) &&
              cob_reserve(&chars, &console.chars_capacity, (size_t)columns, sizeof(uint16_t), 0) &&
              cob_reserve(&attrs, &console.attrs_capacity, (size_t)columns, sizeof(uint16_t), 0);
    console.front = front;
    console.changed = changed;
    console.chars = chars;
    console.attrs = attrs;
    return ok;
}

static void forget_all(void)
{
    cob_term_cell unknown = { UNKNOWN_CHAR, 0, 0, COB_CELL_WHOLE };
    for (size_t i = 0; i < (size_t)console.rows * (size_t)console.columns; i++)
        console.front[i] = unknown;
}

/* A model's attribute as the console's (the file's comment). */
static uint16_t console_attr(uint16_t attr)
{
    unsigned fore = attr & COB_ATTR_FORE;
    unsigned back = (attr & COB_ATTR_BACK) >> COB_ATTR_BACK_SHIFT;
    if (attr & COB_ATTR_BOLD)
        fore |= COB_ATTR_BRIGHT;
    if (attr & COB_ATTR_DIM)
        fore &= ~(unsigned)COB_ATTR_BRIGHT;
    if (attr & COB_ATTR_BLINK)
        back |= COB_ATTR_BRIGHT;
    if (attr & COB_ATTR_REVERSE) {
        unsigned swap = fore;
        fore = back;
        back = swap;
    }
    uint16_t out = (uint16_t)(fore | back << COB_ATTR_BACK_SHIFT);
    if (attr & COB_ATTR_UNDERLINE)
        out |= CELL_UNDERSCORE;
    return out;
}

/* A changed row: the cells from the first that differs from the front to
 * the last (a wide character's two cells together), in one write. */
static void draw_row(int32_t row)
{
    const cob_term_cell *model = cob_term_row(row);
    cob_term_cell *front = console.front + (size_t)row * (size_t)console.columns;
    int32_t first = 0;
    while (first < console.columns && same(&model[first], &front[first]))
        first++;
    if (first == console.columns)
        return;
    int32_t last = console.columns - 1;
    while (last > first && same(&model[last], &front[last]))
        last--;
    if (first > 0 && model[first].part == COB_CELL_WIDE_SECOND)
        first--;
    if (last + 1 < console.columns && model[last + 1].part == COB_CELL_WIDE_SECOND)
        last++;
    int32_t count = 0;
    for (int32_t c = first; c <= last; c++) {
        const cob_term_cell *x = &model[c];
        front[c] = *x;
        uint32_t ch = cob_term_shown(x->ch);
        uint16_t attr = console_attr(x->attr);
        if (x->part == COB_CELL_WIDE_SECOND) {
            /* The character is its first cell's. */
            ch = c > 0 ? cob_term_shown(model[c - 1].ch) : ' ';
            attr |= CELL_TRAILING;
        } else if (x->part == COB_CELL_WIDE_FIRST)
            attr |= CELL_LEADING;
        console.chars[count] = (uint16_t)(ch > 0xFFFF ? 0xFFFD : ch);
        console.attrs[count] = attr;
        count++;
    }
    console.device->cells(console.device->context, row, first, console.chars, console.attrs, count);
}

/* The cursor at the model's while its shape is not hidden and it lies on
 * the screen (one past the last column: on the last), hidden otherwise:
 * a quarter of the cell normally, the whole cell for insertion. */
static void draw_cursor(int32_t rows, int32_t columns)
{
    int32_t row;
    int32_t column;
    cob_term_cursor(&row, &column);
    int shape = cob_term_cursor_shape(-1);
    bool on = shape != COB_CURSOR_HIDDEN && row >= 0 && row < rows && column >= 0 && column <= columns;
    int32_t size = !on ? 0 : shape == COB_CURSOR_INSERT ? CURSOR_INSERT_SIZE : CURSOR_NORMAL_SIZE;
    int32_t at = column < columns ? column : columns - 1;
    if (!on)
        row = at = 0;
    if (size == console.cursor_size && row == console.cursor_row && at == console.cursor_column)
        return;
    console.device->cursor(console.device->context, row, at, size);
    console.cursor_size = size;
    console.cursor_row = row;
    console.cursor_column = at;
}

static void console_show(bool force)
{
    if (!console.open || (!force && cob_term_hold(0)))
        return;
    int32_t rows;
    int32_t columns;
    cob_term_size(&rows, &columns);
    if (!reserve(rows, columns))
        cob_runtime_error("no memory for the console");
    cob_term_take_changes(console.changed, rows);
    int64_t scrolled = cob_term_scrolled();
    /* The console's cells stay where they are when the model scrolls: every row is looked at again. */
    if (scrolled != console.scrolled)
        cob_fill(console.changed, 1, (size_t)rows);
    console.scrolled = scrolled;
    if (console.rows != rows || console.columns != columns) {
        console.rows = rows;
        console.columns = columns;
        forget_all();
        cob_fill(console.changed, 1, (size_t)rows);
    }
    for (int32_t r = 0; r < rows; r++)
        if (console.changed[r])
            draw_row(r);
    draw_cursor(rows, columns);
}

static void console_abandon(void)
{
    if (console.device)
        console.device->close(console.device->context);
}

static bool console_open(void)
{
    const cob_os_console *device = cob_term_console_in_use();
    if (!device)
        return false;
    console.device = device;
    /* The handler is there before the console is taken, and stays until it is given back. */
    cob_os_on_fatal_signal(console_abandon);
    if (device->open(device->context) != 0) {
        cob_os_on_fatal_signal(NULL);
        console.device = NULL;
        return false;
    }
    int32_t rows;
    int32_t columns;
    if (device->size(device->context, &rows, &columns) == 0)
        cob_term_set_size(rows, columns);
    console.open = true;
    console.rows = 0;
    console.scrolled = cob_term_scrolled();
    console.cursor_row = UNKNOWN;
    console.cursor_column = UNKNOWN;
    console.cursor_size = UNKNOWN;
    console.buttons = 0;
    return true;
}

/* A new size: the model takes it (a resize event queued) and the console is drawn anew. */
static void console_poll(void)
{
    int32_t rows;
    int32_t columns;
    int32_t model_rows;
    int32_t model_columns;
    if (console.device->size(console.device->context, &rows, &columns) != 0)
        return;
    cob_term_size(&model_rows, &model_columns);
    if ((rows != model_rows || columns != model_columns) && cob_term_resized(rows, columns))
        console.rows = 0;
}

/* The modifier bits of a control-key state. */
static int32_t modifiers(uint32_t state)
{
    int32_t key = 0;
    if (state & SHIFT)
        key |= COB_KEY_SHIFT;
    if (state & (LEFT_ALT | RIGHT_ALT))
        key |= COB_KEY_ALT;
    if (state & (LEFT_CTRL | RIGHT_CTRL))
        key |= COB_KEY_CTRL;
    return key;
}

/* A key pressed as the decoder of a terminal's bytes would make it: a
 * named key with its modifiers; a control character typed as Ctrl with
 * its letter; a character with Alt (not AltGr, which is Ctrl with the
 * right Alt and types a character of its own) as Alt with it; any other
 * character as itself, Shift being in it already. */
static int32_t key_of(const cob_os_console_event *record)
{
    int32_t mods = modifiers(record->state);
    if (record->virtual_key >= VK_F1 && record->virtual_key <= VK_F12)
        return (COB_KEY_F1 + (int32_t)(record->virtual_key - VK_F1)) | mods;
    for (size_t i = 0; i < sizeof named / sizeof named[0]; i++)
        if (named[i].virtual_key == record->virtual_key)
            return named[i].key | mods;
    uint32_t ch = record->ch;
    if (ch == 0)
        return COB_KEY_NONE;
    if (ch < 0x20)
        return COB_KEY_CTRL | (int32_t)(ch >= 1 && ch <= 26 ? 'a' + ch - 1 : ch + 0x40);
    bool alt_gr = (record->state & RIGHT_ALT) && (record->state & LEFT_CTRL);
    if ((mods & COB_KEY_ALT) && !alt_gr)
        return COB_KEY_ALT | (int32_t)ch;
    return (int32_t)ch;
}

static void post_mouse(const cob_os_console_event *record, int32_t button, int32_t action)
{
    cob_term_event event = { COB_KEY_MOUSE, record->row < 0 ? 0 : record->row, record->column < 0 ? 0 : record->column, button, action };
    cob_term_post(&event);
}

/* A mouse record: the wheel turned; a button pressed or let go (each that
 * changed since the last record); a move with a button down. */
static void mouse(const cob_os_console_event *record)
{
    static const struct {
        uint32_t bit;
        int32_t button;
    } buttons[] = { { BUTTON_LEFT, COB_MOUSE_LEFT }, { BUTTON_MIDDLE, COB_MOUSE_MIDDLE }, { BUTTON_RIGHT, COB_MOUSE_RIGHT } };
    if (record->flags & MOUSE_HWHEELED)
        return;
    if (record->flags & MOUSE_WHEELED) {
        int16_t distance = (int16_t)(record->buttons >> 16);
        post_mouse(record, distance > 0 ? COB_MOUSE_WHEEL_UP : COB_MOUSE_WHEEL_DOWN, COB_MOUSE_PRESS);
        return;
    }
    uint32_t now = record->buttons & (BUTTON_LEFT | BUTTON_MIDDLE | BUTTON_RIGHT);
    uint32_t before = console.buttons;
    console.buttons = now;
    bool changed = false;
    for (size_t i = 0; i < sizeof buttons / sizeof buttons[0]; i++) {
        uint32_t bit = buttons[i].bit;
        if ((now ^ before) & bit) {
            post_mouse(record, buttons[i].button, now & bit ? COB_MOUSE_PRESS : COB_MOUSE_RELEASE);
            changed = true;
        }
    }
    if (!changed && (record->flags & MOUSE_MOVED) && now) {
        int32_t button = now & BUTTON_LEFT ? COB_MOUSE_LEFT : now & BUTTON_MIDDLE ? COB_MOUSE_MIDDLE : COB_MOUSE_RIGHT;
        post_mouse(record, button, COB_MOUSE_MOVE);
    }
}

static int64_t console_events(int32_t milliseconds)
{
    cob_os_console_event records[RECORDS];
    int64_t got = console.device->read(console.device->context, records, RECORDS, milliseconds);
    for (int64_t i = 0; i < got; i++) {
        const cob_os_console_event *record = &records[i];
        if (record->kind == COB_OS_CONSOLE_KEY) {
            int32_t key = key_of(record);
            for (uint32_t n = 0; key != COB_KEY_NONE && n < (record->repeat ? record->repeat : 1); n++)
                cob_term_post_key(key);
        } else if (record->kind == COB_OS_CONSOLE_MOUSE)
            mouse(record);
        else if (record->kind == COB_OS_CONSOLE_SIZE)
            console_poll();
    }
    return got;
}

static void console_bell(void)
{
    console.device->bell(console.device->context);
}

static void console_end(void)
{
    if (!console.open)
        return;
    console_show(true);
    console.open = false;
    console.device->close(console.device->context);
    cob_os_on_fatal_signal(NULL);
}

const cob_term_driver cob_term_console_driver = {
    true, false, console_open, console_show, console_poll, NULL, console_events, NULL, console_bell, console_end, console_abandon,
};
