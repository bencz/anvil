/* The screen model (term.h, docs/SCREEN.md): a grid of cells, each a
 * character with the mark that may follow it and an attribute, and the
 * cursor.  A wide character takes two cells: its first holds it, its second
 * continues it; a write, a clear or a move that leaves either half alone
 * blanks it.  The rows are a ring in storage: a scroll of the whole screen
 * turns it and blanks the rows that come in instead of moving every row. */
#include "term.h"

typedef cob_term_cell cell;

static struct {
    int32_t rows;
    int32_t columns;
    /* The row of storage that holds the screen's first row. */
    int32_t top;
    cell *cells;
    size_t capacity;
    /* One flag a row of storage: its cells changed since the driver looked. */
    uint8_t *dirty;
    size_t dirty_capacity;
    int32_t row;
    int32_t column;
    int shape;
    int32_t held;
    int64_t scrolled;
    /* The cell a mark goes on (the character written last), -1: none. */
    int32_t mark_row;
    int32_t mark_column;
} screen = { .shape = COB_CURSOR_NORMAL, .mark_row = -1 };

static cell blank(uint16_t attr)
{
    cell c = { ' ', 0, attr, COB_CELL_WHOLE };
    return c;
}

static int32_t stored_row(int32_t row)
{
    int32_t stored = row + screen.top;
    return stored >= screen.rows ? stored - screen.rows : stored;
}

static cell *row_cells(int32_t row)
{
    return &screen.cells[(size_t)stored_row(row) * (size_t)screen.columns];
}

static cell *at(int32_t row, int32_t column)
{
    return row_cells(row) + column;
}

static void changed_rows(int32_t from, int32_t to)
{
    for (int32_t r = from < 0 ? 0 : from; r <= to && r < screen.rows; r++)
        screen.dirty[stored_row(r)] = 1;
}

static void fill(cell *cells, size_t count, uint16_t attr)
{
    for (size_t i = 0; i < count; i++)
        cells[i] = blank(attr);
}

/* Storage for `rows` by `columns` cells (and a dirty flag a row), the
 * cells and flags there kept. */
static bool reserve(int32_t rows, int32_t columns)
{
    size_t kept_cells = screen.cells ? (size_t)screen.rows * (size_t)screen.columns * sizeof(cell) : 0;
    size_t kept_rows = screen.dirty ? (size_t)screen.rows : 0;
    void *cells = screen.cells;
    void *dirty = screen.dirty;
    bool ok = cob_reserve(&cells, &screen.capacity, (size_t)rows * (size_t)columns, sizeof(cell), kept_cells) &&
              cob_reserve(&dirty, &screen.dirty_capacity, (size_t)rows, 1, kept_rows);
    screen.cells = cells;
    screen.dirty = dirty;
    return ok;
}

/* The model exists from its first use on, at the default size. */
static void ensure(void)
{
    if (screen.cells)
        return;
    if (!reserve(COB_TERM_ROWS, COB_TERM_COLUMNS))
        cob_runtime_error("no memory for the screen");
    screen.rows = COB_TERM_ROWS;
    screen.columns = COB_TERM_COLUMNS;
    fill(screen.cells, (size_t)screen.rows * (size_t)screen.columns, COB_ATTR_STANDARD);
    changed_rows(0, screen.rows - 1);
}

/* In columns `from` to `to` of a row: a half of a wide character whose
 * other half is gone becomes a blank. */
static void repair_span(int32_t row, int32_t from, int32_t to)
{
    for (int32_t c = from < 0 ? 0 : from; c <= to && c < screen.columns; c++) {
        cell *x = at(row, c);
        if (x->part == COB_CELL_WIDE_SECOND && (c == 0 || at(row, c - 1)->part != COB_CELL_WIDE_FIRST))
            *x = blank(x->attr);
        else if (x->part == COB_CELL_WIDE_FIRST && (c + 1 == screen.columns || at(row, c + 1)->part != COB_CELL_WIDE_SECOND))
            *x = blank(x->attr);
    }
}

/* Before columns `left` to `right` of a row change: a wide character that
 * crosses either edge loses its outer half. */
static void cut_edges(int32_t row, int32_t left, int32_t right)
{
    if (left > 0 && at(row, left - 1)->part == COB_CELL_WIDE_FIRST)
        *at(row, left - 1) = blank(at(row, left - 1)->attr);
    if (right + 1 < screen.columns && at(row, right + 1)->part == COB_CELL_WIDE_SECOND)
        *at(row, right + 1) = blank(at(row, right + 1)->attr);
}

void cob_term_size(int32_t *rows, int32_t *columns)
{
    ensure();
    *rows = screen.rows;
    *columns = screen.columns;
}

/* Rows [first, last) of storage reversed, for the rotation that unrolls the
 * ring in place. */
static void reverse_rows(int32_t first, int32_t last)
{
    size_t width = (size_t)screen.columns;
    for (int32_t a = first, b = last - 1; a < b; a++, b--) {
        cell *x = &screen.cells[(size_t)a * width];
        cell *y = &screen.cells[(size_t)b * width];
        for (size_t c = 0; c < width; c++) {
            cell t = x[c];
            x[c] = y[c];
            y[c] = t;
        }
    }
}

bool cob_term_set_size(int32_t rows, int32_t columns)
{
    if (rows < 1 || columns < 1 || (int64_t)rows * columns > COB_TERM_MOST_CELLS)
        return false;
    ensure();
    if (!reserve(rows, columns))
        return false;
    if (screen.top) {
        reverse_rows(0, screen.top);
        reverse_rows(screen.top, screen.rows);
        reverse_rows(0, screen.rows);
        screen.top = 0;
    }
    int32_t old_rows = screen.rows;
    int32_t old_columns = screen.columns;
    int32_t kept_rows = old_rows < rows ? old_rows : rows;
    int32_t kept_columns = old_columns < columns ? old_columns : columns;
    /* Rows move to their new stride: forward when it shrinks, backward when
     * it grows, so that no row is overwritten before it moved. */
    if (columns <= old_columns) {
        for (int32_t r = 0; r < kept_rows; r++)
            for (int32_t c = 0; c < kept_columns; c++)
                screen.cells[(size_t)r * (size_t)columns + (size_t)c] = screen.cells[(size_t)r * (size_t)old_columns + (size_t)c];
    } else {
        for (int32_t r = kept_rows - 1; r >= 0; r--)
            for (int32_t c = kept_columns - 1; c >= 0; c--)
                screen.cells[(size_t)r * (size_t)columns + (size_t)c] = screen.cells[(size_t)r * (size_t)old_columns + (size_t)c];
    }
    screen.rows = rows;
    screen.columns = columns;
    for (int32_t r = 0; r < rows; r++) {
        int32_t from = r < kept_rows ? kept_columns : 0;
        fill(at(r, from), (size_t)(columns - from), COB_ATTR_STANDARD);
        repair_span(r, columns - 1, columns - 1);
    }
    changed_rows(0, rows - 1);
    if (screen.row >= rows)
        screen.row = rows - 1;
    if (screen.column >= columns)
        screen.column = columns - 1;
    screen.mark_row = -1;
    return true;
}

/* A character of width 1 or 2 at a position within the screen (both cells
 * of a wide one); a mark after it goes on it. */
static void put_cell(int32_t row, int32_t column, uint32_t ch, int width, uint16_t attr)
{
    int32_t last = column + width - 1;
    changed_rows(row, row);
    cut_edges(row, column, last);
    cell first = { ch, 0, attr, width == 2 ? COB_CELL_WIDE_FIRST : COB_CELL_WHOLE };
    *at(row, column) = first;
    if (width == 2) {
        cell second = { 0, 0, attr, COB_CELL_WIDE_SECOND };
        *at(row, last) = second;
    }
    screen.mark_row = row;
    screen.mark_column = column;
}

static void add_mark(uint32_t mark)
{
    if (screen.mark_row < 0)
        return;
    cell *x = at(screen.mark_row, screen.mark_column);
    if (!x->mark)
        x->mark = mark;
    changed_rows(screen.mark_row, screen.mark_row);
}

/* A mark at the start of a write goes on the character before `column`. */
static void mark_before(int32_t row, int32_t column)
{
    screen.mark_row = -1;
    if (row < 0 || row >= screen.rows || column <= 0 || column > screen.columns)
        return;
    int32_t c = column - 1;
    if (at(row, c)->part == COB_CELL_WIDE_SECOND)
        c--;
    screen.mark_row = row;
    screen.mark_column = c;
}

/* A character at (row, column): within the screen it takes its cells, else
 * it is not shown; the columns it moves past. */
static int place(int32_t row, int32_t column, uint32_t ch, uint16_t attr)
{
    int width = cob_char_width(ch);
    if (width == 0) {
        add_mark(ch);
        return 0;
    }
    bool shown = row >= 0 && row < screen.rows && column >= 0 && (int64_t)column + width <= screen.columns;
    if (shown)
        put_cell(row, column, ch, width, attr);
    else
        screen.mark_row = -1;
    return width;
}

int32_t cob_term_write(int32_t row, int32_t column, const char *text, size_t length, uint16_t attr)
{
    ensure();
    mark_before(row, column);
    for (size_t i = 0; i < length;) {
        size_t used;
        uint32_t ch = cob_utf8_decode(text + i, length - i, &used);
        i += used;
        column += place(row, column, ch, attr);
    }
    return column;
}

int cob_term_put(int32_t row, int32_t column, uint32_t ch, uint16_t attr)
{
    ensure();
    if (cob_char_width(ch) == 0)
        mark_before(row, column);
    return place(row, column, ch, attr);
}

static int32_t clamp(int32_t value, int32_t low, int32_t high)
{
    return value < low ? low : value > high ? high : value;
}

void cob_term_scroll(int32_t top, int32_t left, int32_t bottom, int32_t right, int32_t rows, int32_t columns, uint16_t attr)
{
    ensure();
    top = clamp(top, 0, screen.rows);
    left = clamp(left, 0, screen.columns);
    bottom = clamp(bottom, -1, screen.rows - 1);
    right = clamp(right, -1, screen.columns - 1);
    if (top > bottom || left > right)
        return;
    screen.mark_row = -1;
    int32_t height = bottom - top + 1;
    int32_t width = right - left + 1;
    bool whole_rows = columns == 0 && left == 0 && right == screen.columns - 1;
    if (whole_rows && top == 0 && bottom == screen.rows - 1 && rows != 0 && rows < height && rows > -height) {
        /* The whole screen: the ring turns, the rows that come in blank. */
        int32_t count = rows > 0 ? rows : -rows;
        int32_t from = rows > 0 ? 0 : screen.rows - count;
        for (int32_t r = from; r < from + count; r++)
            fill(row_cells(r), (size_t)width, attr);
        screen.top = (int32_t)(((int64_t)screen.top + rows + screen.rows) % screen.rows);
        changed_rows(rows > 0 ? screen.rows - count : 0, rows > 0 ? screen.rows - 1 : count - 1);
        screen.scrolled += rows;
        return;
    }
    changed_rows(top, bottom);
    if ((rows == 0 && columns == 0) || rows >= height || rows <= -height || columns >= width || columns <= -width) {
        for (int32_t r = top; r <= bottom; r++) {
            cut_edges(r, left, right);
            fill(at(r, left), (size_t)width, attr);
        }
        return;
    }
    /* Halves whose other half lies outside the rectangle do not move. */
    for (int32_t r = top; r <= bottom; r++) {
        if (at(r, left)->part == COB_CELL_WIDE_SECOND)
            *at(r, left) = blank(at(r, left)->attr);
        if (at(r, right)->part == COB_CELL_WIDE_FIRST)
            *at(r, right) = blank(at(r, right)->attr);
        cut_edges(r, left, right);
    }
    /* In place: each cell comes from one not yet overwritten when the rows
     * are walked against the move and the columns too. */
    for (int32_t i = 0; i < height; i++) {
        int32_t r = rows >= 0 ? top + i : bottom - i;
        for (int32_t j = 0; j < width; j++) {
            int32_t c = columns >= 0 ? left + j : right - j;
            int32_t source_row = r + rows;
            int32_t source_column = c + columns;
            bool inside = source_row >= top && source_row <= bottom && source_column >= left && source_column <= right;
            *at(r, c) = inside ? *at(source_row, source_column) : blank(attr);
        }
    }
    for (int32_t r = top; r <= bottom; r++)
        repair_span(r, left, right);
}

void cob_term_clear(int32_t top, int32_t left, int32_t bottom, int32_t right, uint16_t attr)
{
    cob_term_scroll(top, left, bottom, right, 0, 0, attr);
}

void cob_term_cursor(int32_t *row, int32_t *column)
{
    *row = screen.row;
    *column = screen.column;
}

void cob_term_set_cursor(int32_t row, int32_t column)
{
    screen.row = row;
    screen.column = column;
}

int cob_term_cursor_shape(int shape)
{
    int was = screen.shape;
    if (shape >= 0)
        screen.shape = shape;
    return was;
}

int32_t cob_term_hold(int32_t by)
{
    int64_t held = (int64_t)screen.held + by;
    screen.held = held < 0 ? 0 : held > INT32_MAX ? INT32_MAX : (int32_t)held;
    return screen.held;
}

const cob_term_cell *cob_term_row(int32_t row)
{
    ensure();
    return row_cells(row);
}

void cob_term_take_changes(uint8_t *changed, int32_t rows)
{
    ensure();
    for (int32_t r = 0; r < rows && r < screen.rows; r++) {
        int32_t stored = stored_row(r);
        changed[r] = screen.dirty[stored];
        screen.dirty[stored] = 0;
    }
}

int64_t cob_term_scrolled(void)
{
    return screen.scrolled;
}

void cob_term_reset_model(void)
{
    ensure();
    if (screen.rows != COB_TERM_ROWS || screen.columns != COB_TERM_COLUMNS)
        cob_term_set_size(COB_TERM_ROWS, COB_TERM_COLUMNS);
    cob_term_clear(0, 0, screen.rows - 1, screen.columns - 1, COB_ATTR_STANDARD);
    screen.row = 0;
    screen.column = 0;
    screen.shape = COB_CURSOR_NORMAL;
    screen.held = 0;
}

static void put_text(cob_term_writer write, void *context, const char *text)
{
    write(context, text, cob_strlen(text));
}

/* A number right-aligned in `digits` columns. */
static void put_number(cob_term_writer write, void *context, int64_t value, int digits)
{
    char text[COB_INTEGER_TEXT];
    size_t length = cob_integer_text(value, text);
    for (size_t pad = length; pad < (size_t)digits; pad++)
        write(context, " ", 1);
    write(context, text, length);
}

/* A character as the dump shows it: a C0 control as its Unicode control
 * picture (U+2400 on), DEL as U+2421. */
static void dump_char(cob_term_writer write, void *context, uint32_t ch)
{
    if (ch < 0x20)
        ch += 0x2400;
    else if (ch == 0x7F)
        ch = 0x2421;
    char bytes[4];
    write(context, bytes, cob_utf8_encode(ch, bytes));
}

static void dump_attr(cob_term_writer write, void *context, uint16_t attr)
{
    static const char hex[] = "0123456789ABCDEF";
    static const struct {
        uint16_t bit;
        char letter;
    } renditions[] = {
        { COB_ATTR_BOLD, 'h' }, { COB_ATTR_DIM, 'l' }, { COB_ATTR_UNDERLINE, 'u' }, { COB_ATTR_BLINK, 'b' }, { COB_ATTR_REVERSE, 'r' },
    };
    char text[8];
    size_t length = 0;
    text[length++] = hex[(attr >> 4) & 0xF];
    text[length++] = hex[attr & 0xF];
    for (size_t i = 0; i < sizeof renditions / sizeof renditions[0]; i++)
        if (attr & renditions[i].bit)
            text[length++] = renditions[i].letter;
    write(context, text, length);
}

void cob_term_dump(cob_term_writer write, void *context)
{
    ensure();
    put_text(write, context, "screen ");
    put_number(write, context, screen.rows, 0);
    put_text(write, context, " x ");
    put_number(write, context, screen.columns, 0);
    put_text(write, context, ", cursor ");
    put_number(write, context, screen.row, 0);
    put_text(write, context, ", ");
    put_number(write, context, screen.column, 0);
    put_text(write, context, "\n");
    int digits = 2;
    for (int32_t n = screen.rows - 1; n >= 100; n /= 10)
        digits++;
    for (int32_t r = 0; r < screen.rows; r++) {
        int32_t end = screen.columns;
        while (end > 0 && at(r, end - 1)->ch == ' ' && !at(r, end - 1)->mark)
            end--;
        put_number(write, context, r, digits);
        put_text(write, context, "|");
        for (int32_t c = 0; c < end; c++) {
            const cell *x = at(r, c);
            if (x->part == COB_CELL_WIDE_SECOND)
                continue;
            dump_char(write, context, x->ch);
            if (x->mark)
                dump_char(write, context, x->mark);
        }
        put_text(write, context, "\n");
    }
    bool header = false;
    for (int32_t r = 0; r < screen.rows; r++) {
        bool plain = true;
        for (int32_t c = 0; c < screen.columns && plain; c++)
            plain = at(r, c)->attr == COB_ATTR_STANDARD;
        if (plain)
            continue;
        if (!header)
            put_text(write, context, "colors\n");
        header = true;
        put_number(write, context, r, digits);
        put_text(write, context, "|");
        for (int32_t c = 0; c < screen.columns;) {
            int32_t run = c;
            while (run < screen.columns && at(r, run)->attr == at(r, c)->attr)
                run++;
            if (c)
                put_text(write, context, " ");
            dump_attr(write, context, at(r, c)->attr);
            put_text(write, context, "*");
            put_number(write, context, run - c, 0);
            c = run;
        }
        put_text(write, context, "\n");
    }
}
