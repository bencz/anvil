/* The VT driver (term.h, docs/SCREEN.md): the terminals that follow ECMA-48
 * and xterm's private modes (xterm, the VTE terminals, Konsole, kitty,
 * Alacritty, WezTerm, foot, tmux, screen, the Linux console, Windows
 * Terminal).  It takes the terminal when the screen is first used: input
 * raw, the alternate screen, no wrap at the right edge, mouse reports in
 * SGR's form, bracketed paste.  It keeps what the terminal shows (its
 * front) and sends only what changed: in each changed row the cells from
 * the first that differs to the last, a run of one attribute after its SGR;
 * a scroll of the whole screen as the terminal's own (lines deleted or
 * inserted at the top).  It looks at the terminal's size before each wait
 * for input. */
#include "term.h"

#define CSI "\x1b["

/* Alternate screen (1049), no autowrap (7 off), mouse button and drag
 * reports (1000, 1002) in SGR's form (1006), bracketed paste (2004); leaving
 * puts each back, the colors, the cursor's shape (DECSCUSR 0) and its
 * visibility too. */
static const char enter_modes[] = CSI "?1049h" CSI "?7l" CSI "?1000h" CSI "?1002h" CSI "?1006h" CSI "?2004h";
static const char leave_modes[] = CSI "0m" CSI "?2004l" CSI "?1006l" CSI "?1002l" CSI "?1000l" CSI "?7h" CSI "0 q" CSI "?25h" CSI "?1049l";

enum { UNKNOWN = -1 };
static const uint32_t UNKNOWN_CHAR = 0xFFFFFFFFu;

static struct {
    bool open;
    cob_term_cell *front;
    size_t capacity;
    uint8_t *changed;
    size_t changed_capacity;
    /* The front's size: 0 rows when the terminal is to be drawn anew. */
    int32_t rows;
    int32_t columns;
    int64_t scrolled;
    int32_t attr;
    int shape;
    int cursor_on;
    /* The cursor's place as last sent (-1: not known, the drawing moved it). */
    int32_t cursor_row;
    int32_t cursor_column;
} vt;

static void out_text(const char *text)
{
    cob_term_out(text, cob_strlen(text));
}

static void out_number(int64_t value)
{
    char digits[COB_INTEGER_TEXT];
    cob_term_out(digits, cob_integer_text(value, digits));
}

static void move_to(int32_t row, int32_t column)
{
    out_text(CSI);
    out_number(row + 1);
    out_text(";");
    out_number(column + 1);
    out_text("H");
}

/* An attribute as SGR: the renditions, then the colors as the terminal's 16
 * (30 to 37 and 90 to 97, 40 to 47 and 100 to 107: blue and red trade
 * places between the PC's order and ANSI's). */
static void color(uint16_t attr)
{
    static const char ansi[8] = { '0', '4', '2', '6', '1', '5', '3', '7' };
    static const struct {
        uint16_t bit;
        const char *sgr;
    } renditions[] = {
        { COB_ATTR_BOLD, ";1" }, { COB_ATTR_DIM, ";2" }, { COB_ATTR_UNDERLINE, ";4" }, { COB_ATTR_BLINK, ";5" }, { COB_ATTR_REVERSE, ";7" },
    };
    unsigned fore = attr & COB_ATTR_FORE;
    unsigned back = (attr & COB_ATTR_BACK) >> COB_ATTR_BACK_SHIFT;
    out_text(CSI "0");
    for (size_t i = 0; i < sizeof renditions / sizeof renditions[0]; i++)
        if (attr & renditions[i].bit)
            out_text(renditions[i].sgr);
    out_text(fore & COB_ATTR_BRIGHT ? ";9" : ";3");
    cob_term_out(&ansi[fore & 7], 1);
    out_text(back & COB_ATTR_BRIGHT ? ";10" : ";4");
    cob_term_out(&ansi[back & 7], 1);
    out_text("m");
}

static bool same(const cob_term_cell *a, const cob_term_cell *b)
{
    return a->ch == b->ch && a->mark == b->mark && a->attr == b->attr && a->part == b->part;
}

static void forget_rows(int32_t from, int32_t to)
{
    cob_term_cell unknown = { UNKNOWN_CHAR, 0, 0, COB_CELL_WHOLE };
    for (int32_t r = from; r <= to; r++)
        for (int32_t c = 0; c < vt.columns; c++)
            vt.front[(size_t)r * (size_t)vt.columns + (size_t)c] = unknown;
}

/* Storage for the terminal's cells and a changed flag a row (what they held is drawn again after a resize). */
static bool reserve(int32_t rows, int32_t columns)
{
    void *front = vt.front;
    void *changed = vt.changed;
    bool ok = cob_reserve(&front, &vt.capacity, (size_t)rows * (size_t)columns, sizeof(cob_term_cell), 0) &&
              cob_reserve(&changed, &vt.changed_capacity, (size_t)rows, 1, 0);
    vt.front = front;
    vt.changed = changed;
    return ok;
}

/* A changed row: the cells from the first that differs from the front to
 * the last, a wide character drawn whole, then the cursor placed again
 * after it (the terminal may count it otherwise). */
static void draw_row(int32_t row)
{
    const cob_term_cell *model = cob_term_row(row);
    cob_term_cell *front = vt.front + (size_t)row * (size_t)vt.columns;
    int32_t first = 0;
    while (first < vt.columns && same(&model[first], &front[first]))
        first++;
    if (first == vt.columns)
        return;
    int32_t last = vt.columns - 1;
    while (last > first && same(&model[last], &front[last]))
        last--;
    if (first > 0 && model[first].part == COB_CELL_WIDE_SECOND)
        first--;
    if (last + 1 < vt.columns && model[last + 1].part == COB_CELL_WIDE_SECOND)
        last++;
    move_to(row, first);
    vt.cursor_row = UNKNOWN;
    for (int32_t c = first; c <= last; c++) {
        const cob_term_cell *x = &model[c];
        front[c] = *x;
        if (x->part == COB_CELL_WIDE_SECOND)
            continue;
        if (x->attr != vt.attr) {
            color(x->attr);
            vt.attr = x->attr;
        }
        char bytes[8];
        size_t length = cob_utf8_encode(cob_term_shown(x->ch), bytes);
        if (x->mark)
            length += cob_utf8_encode(x->mark, bytes + length);
        cob_term_out(bytes, length);
        if (x->part == COB_CELL_WIDE_FIRST && c + 2 <= last)
            move_to(row, c + 2);
    }
}

/* The cursor at the model's while its shape is not hidden and it lies on
 * the screen (one past the last column: on the last), hidden otherwise;
 * its shape by DECSCUSR: an underline for the normal cursor, a block for
 * insertion. */
static void draw_cursor(int32_t rows, int32_t columns)
{
    int32_t row;
    int32_t column;
    cob_term_cursor(&row, &column);
    int shape = cob_term_cursor_shape(-1);
    int on = shape != COB_CURSOR_HIDDEN && row >= 0 && row < rows && column >= 0 && column <= columns;
    if (on) {
        int32_t at = column < columns ? column : columns - 1;
        if (row != vt.cursor_row || at != vt.cursor_column)
            move_to(row, at);
        vt.cursor_row = row;
        vt.cursor_column = at;
        if (shape != vt.shape)
            out_text(shape == COB_CURSOR_INSERT ? CSI "2 q" : CSI "4 q");
        vt.shape = shape;
    }
    if (on != vt.cursor_on)
        out_text(on ? CSI "?25h" : CSI "?25l");
    vt.cursor_on = on;
}

static void vt_show(bool force)
{
    if (!vt.open || (!force && cob_term_hold(0)))
        return;
    int32_t rows;
    int32_t columns;
    cob_term_size(&rows, &columns);
    if (!reserve(rows, columns))
        cob_runtime_error("no memory for the terminal");
    cob_term_take_changes(vt.changed, rows);
    int64_t scrolled = cob_term_scrolled();
    int64_t by = scrolled - vt.scrolled;
    vt.scrolled = scrolled;
    if (vt.rows != rows || vt.columns != columns || by >= rows || by <= -rows) {
        vt.rows = rows;
        vt.columns = columns;
        forget_rows(0, rows - 1);
        out_text(CSI "0m" CSI "H" CSI "2J");
        vt.attr = UNKNOWN;
        vt.cursor_row = UNKNOWN;
        cob_fill(vt.changed, 1, (size_t)rows);
    } else if (by != 0) {
        /* Lines deleted at the top (inserted, for a scroll down) blank with
         * the terminal's own colors; the rows that come in are drawn. */
        int32_t count = (int32_t)(by > 0 ? by : -by);
        out_text(CSI "0m" CSI "H" CSI);
        out_number(count);
        out_text(by > 0 ? "M" : "L");
        vt.attr = UNKNOWN;
        vt.cursor_row = UNKNOWN;
        size_t width = (size_t)columns;
        for (int32_t i = 0; i < rows - count; i++) {
            int32_t to = by > 0 ? i : rows - 1 - i;
            int32_t from = by > 0 ? i + count : rows - 1 - i - count;
            cob_copy(vt.front + (size_t)to * width, vt.front + (size_t)from * width, width * sizeof(cob_term_cell));
        }
        if (by > 0)
            forget_rows(rows - count, rows - 1);
        else
            forget_rows(0, count - 1);
    }
    for (int32_t r = 0; r < rows; r++)
        if (vt.changed[r])
            draw_row(r);
    draw_cursor(rows, columns);
    cob_term_flush();
}

static void vt_abandon(void)
{
    const cob_term_io *io = cob_term_io_in_use();
    io->write(io->context, leave_modes, sizeof leave_modes - 1);
    io->restore(io->context);
}

static bool vt_open(void)
{
    const cob_term_io *io = cob_term_io_in_use();
    int erase = 0x7F;
    if (!io->is_terminal(io->context))
        return false;
    /* The handler is there before the terminal is raw, and stays until its modes are back: a signal at any time
     * leaves the terminal as it was. */
    cob_os_on_fatal_signal(vt_abandon);
    if (io->raw(io->context, &erase) != 0) {
        cob_os_on_fatal_signal(NULL);
        return false;
    }
    cob_term_set_erase(erase);
    int32_t rows;
    int32_t columns;
    if (io->size(io->context, &rows, &columns) == 0)
        cob_term_set_size(rows, columns);
    vt.open = true;
    vt.rows = 0;
    vt.attr = UNKNOWN;
    vt.shape = UNKNOWN;
    vt.cursor_on = UNKNOWN;
    vt.cursor_row = UNKNOWN;
    out_text(enter_modes);
    cob_term_flush();
    return true;
}

/* A new size: the model takes it (a resize event queued) and the terminal,
 * which reflowed its lines its own way, is drawn anew. */
static void vt_poll(void)
{
    const cob_term_io *io = cob_term_io_in_use();
    int32_t rows;
    int32_t columns;
    int32_t model_rows;
    int32_t model_columns;
    if (io->size(io->context, &rows, &columns) != 0)
        return;
    cob_term_size(&model_rows, &model_columns);
    if ((rows != model_rows || columns != model_columns) && cob_term_resized(rows, columns))
        vt.rows = 0;
}

static int64_t vt_input(void *buffer, size_t size, int32_t milliseconds)
{
    const cob_term_io *io = cob_term_io_in_use();
    return io->read(io->context, buffer, size, milliseconds);
}

static void vt_bell(void)
{
    out_text("\a");
    cob_term_flush();
}

static void vt_end(void)
{
    if (!vt.open)
        return;
    vt_show(true);
    out_text(leave_modes);
    cob_term_flush();
    vt.open = false;
    const cob_term_io *io = cob_term_io_in_use();
    io->restore(io->context);
    cob_os_on_fatal_signal(NULL);
}

const cob_term_driver cob_term_vt_driver = {
    true, false, vt_open, vt_show, vt_poll, vt_input, NULL, NULL, vt_bell, vt_end, vt_abandon,
};
