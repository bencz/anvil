/* The COBOL screen runtime (cob_screen.h, docs/SCREEN.md): screen items laid
 * out, displayed on the model and entered field by field. */
#include "term.h"
#include "cob_screen.h"

enum {
    DEFAULT_PROMPT = '_',
    COLOR_WHITE = 7
};

static struct {
    int32_t status;
    bool report_resize;
    /* The console wrote last: its text goes on where it stopped; after a
     * screen's DISPLAY or ACCEPT it starts on a line of its own. */
    bool console;
} screen_state;

/* An item's clauses with those of its groups. */
typedef struct style {
    int32_t flags;
    int32_t foreground;
    int32_t background;
    uint32_t prompt;
    bool prompted;
} style;

static style resolve(const cob_screen_item *items, int32_t index)
{
    const cob_screen_item *item = &items[index];
    style s = { item->flags, item->foreground, item->background, 0, false };
    if (item->flags & COB_SCREEN_PROMPT) {
        s.prompt = item->prompt ? (uint32_t)item->prompt : DEFAULT_PROMPT;
        s.prompted = true;
    }
    /* A group comes before the items it contains. */
    for (int32_t p = item->parent, below = index; p >= 0 && p < below; below = p, p = items[p].parent) {
        s.flags |= items[p].flags & COB_SCREEN_INHERITED;
        if (s.foreground < 0)
            s.foreground = items[p].foreground;
        if (s.background < 0)
            s.background = items[p].background;
        if (!s.prompted && (items[p].flags & COB_SCREEN_PROMPT)) {
            s.prompt = items[p].prompt ? (uint32_t)items[p].prompt : DEFAULT_PROMPT;
            s.prompted = true;
        }
    }
    return s;
}

/* COBOL's colors 0 to 7 are the model's (blue 1, green 2, red 4); HIGHLIGHT
 * shows the bright foreground, in bold. */
static uint16_t attr_of(const style *s)
{
    unsigned fore = s->foreground >= 0 ? (unsigned)s->foreground & 7 : COLOR_WHITE;
    unsigned back = s->background >= 0 ? (unsigned)s->background & 7 : 0;
    uint16_t attr = (uint16_t)(fore | back << COB_ATTR_BACK_SHIFT);
    if (s->flags & COB_SCREEN_HIGHLIGHT)
        attr |= COB_ATTR_BRIGHT | COB_ATTR_BOLD;
    if (s->flags & COB_SCREEN_LOWLIGHT)
        attr |= COB_ATTR_DIM;
    if (s->flags & COB_SCREEN_UNDERLINE)
        attr |= COB_ATTR_UNDERLINE;
    if (s->flags & COB_SCREEN_BLINK)
        attr |= COB_ATTR_BLINK;
    if (s->flags & COB_SCREEN_REVERSE)
        attr |= COB_ATTR_REVERSE;
    return attr;
}

static bool numeric(const cob_screen_item *item)
{
    return cob_screen_field_numeric(item);
}

static int32_t text_width(const char *text, int32_t length)
{
    int32_t width = 0;
    for (int32_t i = 0; i < length;) {
        size_t used;
        width += cob_char_width(cob_utf8_decode(text + i, (size_t)(length - i), &used));
        i += (int32_t)used;
    }
    return width;
}

static int32_t item_width(const cob_screen_item *item)
{
    if (item->kind == COB_SCREEN_LITERAL)
        return text_width(item->text, item->length);
    return item->kind == COB_SCREEN_FIELD ? item->length : 0;
}

/* Where the items go: the origin (from 1), the line of the item before and
 * the column after its end. */
typedef struct layout {
    int32_t origin_line;
    int32_t origin_column;
    int32_t line;
    int32_t next_column;
} layout;

static layout layout_start(int32_t line, int32_t column)
{
    layout l = { line > 0 ? line : 1, column > 0 ? column : 1, 0, 0 };
    l.line = l.origin_line;
    l.next_column = l.origin_column;
    return l;
}

/* The item's place (row and column from 0), the layout moved past it. */
static void place(layout *l, const cob_screen_item *item, int32_t width, int32_t *row, int32_t *column)
{
    bool line_given = item->line != 0 || (item->flags & COB_SCREEN_LINE_PLUS);
    bool column_given = item->column != 0 || (item->flags & COB_SCREEN_COLUMN_PLUS);
    int32_t line = l->line;
    if (item->flags & COB_SCREEN_LINE_PLUS)
        line = cob_term_add(l->line, item->line);
    else if (line_given)
        line = cob_term_add(l->origin_line, cob_term_add(item->line, -1));
    int32_t at = line_given ? l->origin_column : l->next_column;
    if (item->flags & COB_SCREEN_COLUMN_PLUS)
        at = cob_term_add(cob_term_add(l->next_column, -1), item->column);
    else if (column_given)
        at = cob_term_add(l->origin_column, cob_term_add(item->column, -1));
    l->line = line;
    l->next_column = cob_term_add(at, width);
    *row = cob_term_add(line, -1);
    *column = cob_term_add(at, -1);
}

/* The characters of a field's data, `width` columns of them (blanks after
 * the text), into `chars`: their count. */
static int32_t field_chars(const cob_screen_item *item, const cob_field *data, int32_t width, uint32_t *chars)
{
    int32_t count = 0;
    int32_t used_width = 0;
    char text[COB_SCREEN_FIELD_MAX];
    int32_t length = cob_screen_field_text(item, data, text);
    for (int32_t i = 0; i < length;) {
        size_t used;
        uint32_t ch = cob_utf8_decode(text + i, (size_t)(length - i), &used);
        i += (int32_t)used;
        int w = cob_char_width(ch);
        if (w == 0 || used_width + w > width)
            continue;
        chars[count++] = ch;
        used_width += w;
    }
    for (; used_width < width; used_width++)
        chars[count++] = ' ';
    return count;
}

/* A field's characters on the model: SECURE shows '*' for each character
 * that is not a blank, and while it is entered a blank shows the prompt. */
static void show_chars(int32_t row, int32_t column, int32_t width, const uint32_t *chars, int32_t count, uint16_t attr, int32_t flags,
                       uint32_t blank)
{
    int32_t end = cob_term_add(column, width);
    for (int32_t i = 0; i < count && column < end; i++) {
        uint32_t ch = chars[i];
        if (ch == ' ')
            ch = blank;
        else if (flags & COB_SCREEN_SECURE)
            ch = '*';
        if (cob_term_add(column, cob_char_width(ch)) > end)
            break;
        column += cob_term_put(row, column, ch, attr);
    }
}

/* BLANK SCREEN, BLANK LINE, ERASE EOL and ERASE EOS where the item stands
 * (in its colors), and BELL. */
static void erase(int32_t flags, int32_t row, int32_t column, uint16_t attr)
{
    int32_t rows;
    int32_t columns;
    cob_term_size(&rows, &columns);
    uint16_t blank = attr & (COB_ATTR_FORE | COB_ATTR_BACK);
    if (flags & COB_SCREEN_BLANK_SCREEN)
        cob_term_clear(0, 0, rows - 1, columns - 1, blank);
    if (flags & COB_SCREEN_BLANK_LINE)
        cob_term_clear(row, 0, row, columns - 1, blank);
    if (flags & COB_SCREEN_ERASE_EOL)
        cob_term_clear(row, column, row, columns - 1, blank);
    if (flags & COB_SCREEN_ERASE_EOS) {
        cob_term_clear(row, column, row, columns - 1, blank);
        cob_term_clear(row + 1, 0, rows - 1, columns - 1, blank);
    }
    if (flags & COB_SCREEN_BELL)
        cob_term_bell();
}

/* One item displayed at its place: the cursor after it. */
static void display_item(const cob_screen_item *items, int32_t index, int32_t row, int32_t column, int32_t width, uint32_t *chars)
{
    const cob_screen_item *item = &items[index];
    style s = resolve(items, index);
    uint16_t attr = attr_of(&s);
    erase(item->flags, row, column, attr);
    if (item->kind == COB_SCREEN_LITERAL)
        cob_term_write(row, column, item->text, (size_t)item->length, attr);
    else if (item->kind == COB_SCREEN_FIELD)
        show_chars(row, column, width, chars, field_chars(item, item->from, width, chars), attr, s.flags, ' ');
    cob_term_set_cursor(row, cob_term_add(column, width));
}

/* The widest field of the items, for the characters of one. */
static int32_t widest(const cob_screen_item *items, int32_t count)
{
    int32_t most = 1;
    for (int32_t i = 0; i < count; i++) {
        int32_t width = item_width(&items[i]);
        if (width > most)
            most = width;
    }
    return most;
}

void cob_screen_display(const cob_screen_item *items, int32_t count, int32_t line, int32_t column)
{
    cob_term_open();
    screen_state.console = false;
    int32_t most = widest(items, count);
    uint32_t *chars = cob_alloc((size_t)most * sizeof(uint32_t));
    cob_term_hold(1);
    layout l = layout_start(line, column);
    for (int32_t i = 0; i < count; i++) {
        int32_t width = item_width(&items[i]);
        int32_t row;
        int32_t at;
        place(&l, &items[i], width, &row, &at);
        display_item(items, i, row, at, width, chars);
    }
    cob_term_hold(-1);
    cob_free(chars);
    cob_term_refresh(false);
}

/* A field being entered: its place, its characters (as many as take its
 * width, blanks at the end), the cursor's index among them. */
typedef struct field {
    const cob_screen_item *item;
    style style;
    uint16_t attr;
    int32_t row;
    int32_t column;
    int32_t width;
    uint32_t *chars;
    int32_t count;
    /* A numeric field's next character typed replaces what it holds. */
    bool fresh;
    /* Something was typed or taken out. */
    bool changed;
} field;

typedef struct entry {
    field *fields;
    int32_t count;
    int32_t current;
    int32_t position;
    bool insert;
    /* A field's width and one more of slots, for an edit tried before it
     * is kept. */
    uint32_t *scratch;
} entry;

static int32_t chars_width(const uint32_t *chars, int32_t count)
{
    int32_t width = 0;
    for (int32_t i = 0; i < count; i++)
        width += cob_char_width(chars[i]);
    return width;
}

/* The edit in `scratch` (`count` characters) made the field's when its
 * characters take its width once blanks are added or dropped at the end;
 * false when characters that are not blanks would be dropped. */
static bool keep_edit(entry *e, field *f, int32_t count)
{
    int32_t width = chars_width(e->scratch, count);
    while (width > f->width && count > 0 && e->scratch[count - 1] == ' ') {
        count--;
        width--;
    }
    if (width > f->width)
        return false;
    for (; width < f->width; width++)
        e->scratch[count++] = ' ';
    cob_copy(f->chars, e->scratch, (size_t)count * sizeof(uint32_t));
    f->count = count;
    f->changed = true;
    return true;
}

static void show_field(const field *f)
{
    uint32_t blank = f->style.prompted && f->item->to ? f->style.prompt : ' ';
    cob_term_clear(f->row, f->column, f->row, cob_term_add(f->column, f->width - 1), f->attr);
    show_chars(f->row, f->column, f->width, f->chars, f->count, f->attr, f->style.flags, blank);
}

static void place_cursor(const entry *e)
{
    const field *f = &e->fields[e->current];
    cob_term_set_cursor(f->row, cob_term_add(f->column, chars_width(f->chars, e->position)));
    cob_term_cursor_shape(e->insert ? COB_CURSOR_INSERT : COB_CURSOR_NORMAL);
}

/* The index after the last character that is not a blank, within the
 * field. */
static int32_t end_position(const field *f)
{
    int32_t end = f->count;
    while (end > 0 && f->chars[end - 1] == ' ')
        end--;
    return end < f->count ? end : f->count - 1;
}

static void enter_field(entry *e, int32_t index, bool at_end)
{
    e->current = index;
    field *f = &e->fields[index];
    e->position = at_end ? end_position(f) : 0;
    f->fresh = numeric(f->item);
}

/* REQUIRED: something other than blanks; FULL: no blank at the end unless
 * the field is all blanks. */
static bool field_complete(const field *f)
{
    int32_t end = f->count;
    while (end > 0 && f->chars[end - 1] == ' ')
        end--;
    if ((f->style.flags & COB_SCREEN_REQUIRED) && end == 0)
        return false;
    if ((f->style.flags & COB_SCREEN_FULL) && end != 0 && end != f->count)
        return false;
    return true;
}

/* Leaving the field forward: refused (the bell rings) while it is not
 * complete. */
static bool leave_forward(entry *e)
{
    if (field_complete(&e->fields[e->current]))
        return true;
    cob_term_bell();
    return false;
}

static void next_field(entry *e, bool wrap)
{
    if (!leave_forward(e))
        return;
    if (e->current + 1 < e->count)
        enter_field(e, e->current + 1, false);
    else if (wrap)
        enter_field(e, 0, false);
}

static void previous_field(entry *e, bool wrap, bool at_end)
{
    if (e->current > 0)
        enter_field(e, e->current - 1, at_end);
    else if (wrap)
        enter_field(e, e->count - 1, at_end);
}

/* Enter: every field complete, else the cursor goes to the first that is
 * not and the bell rings. */
static bool all_complete(entry *e)
{
    for (int32_t i = 0; i < e->count; i++) {
        if (!field_complete(&e->fields[i])) {
            enter_field(e, i, true);
            cob_term_bell();
            return false;
        }
    }
    return true;
}

static bool accepts(const field *f, uint32_t ch)
{
    if (cob_char_width(ch) == 0 || ch < 0x20)
        return false;
    /* A number's characters: digits, signs, the points, blanks, and the letters of CR and DB. */
    if (numeric(f->item))
        return ch < 0x80 && cob_in_set((char)ch, "0123456789+-.,CRDBcrdb ");
    return true;
}

/* A character typed: in the field, over the one at the cursor or inserted
 * before it; past the last position AUTO goes on to the next field (from
 * the last one the ACCEPT ends); whether the ACCEPT ends. */
static bool type_char(entry *e, uint32_t ch)
{
    field *f = &e->fields[e->current];
    if ((f->style.flags & COB_SCREEN_UPPER) && ch >= 'a' && ch <= 'z')
        ch -= 'a' - 'A';
    if ((f->style.flags & COB_SCREEN_LOWER) && ch >= 'A' && ch <= 'Z')
        ch += 'a' - 'A';
    if (!accepts(f, ch)) {
        cob_term_bell();
        return false;
    }
    if (f->fresh) {
        for (int32_t i = 0; i < f->count; i++)
            f->chars[i] = ' ';
        e->position = 0;
    }
    f->fresh = false;
    int32_t count = 0;
    for (int32_t i = 0; i < e->position; i++)
        e->scratch[count++] = f->chars[i];
    e->scratch[count++] = ch;
    for (int32_t i = e->position + (e->insert ? 0 : 1); i < f->count; i++)
        e->scratch[count++] = f->chars[i];
    if (!keep_edit(e, f, count)) {
        cob_term_bell();
        return false;
    }
    e->position++;
    if (e->position < f->count)
        return false;
    e->position = f->count - 1;
    if (!(f->style.flags & COB_SCREEN_AUTO))
        return false;
    if (e->current + 1 < e->count) {
        next_field(e, false);
        return false;
    }
    return all_complete(e);
}

/* The character at `index` taken out, the rest moved left. */
static void delete_at(entry *e, int32_t index)
{
    field *f = &e->fields[e->current];
    int32_t count = 0;
    for (int32_t i = 0; i < f->count; i++)
        if (i != index)
            e->scratch[count++] = f->chars[i];
    keep_edit(e, f, count);
    f->fresh = false;
}

/* A mouse press on a field: the cursor to the character there. */
static void click(entry *e, int32_t row, int32_t column)
{
    for (int32_t i = 0; i < e->count; i++) {
        field *f = &e->fields[i];
        if (row != f->row || column < f->column || column >= cob_term_add(f->column, f->width))
            continue;
        e->current = i;
        int32_t at = f->column;
        int32_t index = 0;
        while (index + 1 < f->count && at + cob_char_width(f->chars[index]) <= column)
            at += cob_char_width(f->chars[index++]);
        e->position = index;
        f->fresh = false;
        return;
    }
}

/* The CRT STATUS of a key that ends an ACCEPT (-1 for none): F1 to F12
 * 1001 to 1012, with Shift 1013 to 1024, Ctrl 1025 to 1036, Ctrl+Shift
 * 1037 to 1048, Alt 1049 to 1060, Alt+Shift F1 to F4 1061 to 1064; the
 * other named keys 2001 on; Enter and the characters 0. */
static int32_t key_status(int32_t key)
{
    int32_t base = key & ~COB_KEY_MODIFIERS;
    int32_t mods = key & COB_KEY_MODIFIERS;
    if (base >= COB_KEY_F1 && base <= COB_KEY_F12) {
        static const int32_t groups[][2] = {
            { 0, 0 }, { COB_KEY_SHIFT, 1 }, { COB_KEY_CTRL, 2 }, { COB_KEY_CTRL | COB_KEY_SHIFT, 3 }, { COB_KEY_ALT, 4 }, { COB_KEY_ALT | COB_KEY_SHIFT, 5 },
        };
        int32_t number = base - COB_KEY_F1;
        int32_t keys = COB_KEY_F12 - COB_KEY_F1 + 1;
        for (size_t i = 0; i < sizeof groups / sizeof groups[0]; i++)
            if (groups[i][0] == mods && COB_CRT_F1 + groups[i][1] * keys + number <= COB_CRT_F64)
                return COB_CRT_F1 + groups[i][1] * keys + number;
        return -1;
    }
    switch (base) {
    case COB_KEY_ENTER:
        return COB_CRT_ENTER;
    case COB_KEY_PAGE_UP:
        return COB_CRT_PAGE_UP;
    case COB_KEY_PAGE_DOWN:
        return COB_CRT_PAGE_DOWN;
    case COB_KEY_UP:
        return COB_CRT_UP;
    case COB_KEY_DOWN:
        return COB_CRT_DOWN;
    case COB_KEY_ESCAPE:
        return COB_CRT_ESCAPE;
    case COB_KEY_TAB:
        return mods & COB_KEY_SHIFT ? COB_CRT_BACK_TAB : COB_CRT_TAB;
    case COB_KEY_LEFT:
        return COB_CRT_LEFT;
    case COB_KEY_RIGHT:
        return COB_CRT_RIGHT;
    case COB_KEY_INSERT:
        return COB_CRT_INSERT;
    case COB_KEY_DELETE:
        return COB_CRT_DELETE;
    case COB_KEY_BACKSPACE:
        return COB_CRT_BACKSPACE;
    case COB_KEY_HOME:
        return COB_CRT_HOME;
    case COB_KEY_END:
        return COB_CRT_END;
    default:
        return base >= COB_KEY_NAMED ? -1 : COB_CRT_ENTER;
    }
}

/* What the ACCEPT does with an event: -1 to go on, else the CRT STATUS it
 * ends with. */
static int32_t apply(entry *e, const cob_term_event *event)
{
    int32_t key = event->key;
    int32_t base = key & ~COB_KEY_MODIFIERS;
    bool plain = !(key & (COB_KEY_CTRL | COB_KEY_ALT));
    field *f = &e->fields[e->current];
    switch (base) {
    case COB_KEY_NONE:
        return COB_CRT_TIMEOUT;
    case COB_KEY_ENDED:
        return COB_CRT_INPUT_ENDED;
    case COB_KEY_RESIZE:
        return screen_state.report_resize ? COB_CRT_RESIZED : -1;
    case COB_KEY_MOUSE:
        if (event->action == COB_MOUSE_PRESS && event->button == COB_MOUSE_LEFT)
            click(e, event->row, event->column);
        return -1;
    case COB_KEY_ENTER:
        return all_complete(e) ? COB_CRT_ENTER : -1;
    case COB_KEY_TAB:
        if (key & COB_KEY_SHIFT)
            previous_field(e, true, false);
        else
            next_field(e, true);
        return -1;
    case COB_KEY_UP:
        previous_field(e, false, false);
        return -1;
    case COB_KEY_DOWN:
        next_field(e, false);
        return -1;
    case COB_KEY_LEFT:
        f->fresh = false;
        if (e->position > 0)
            e->position--;
        else
            previous_field(e, false, true);
        return -1;
    case COB_KEY_RIGHT:
        f->fresh = false;
        if (e->position + 1 < f->count)
            e->position++;
        else
            next_field(e, false);
        return -1;
    case COB_KEY_HOME:
        f->fresh = false;
        e->position = 0;
        return -1;
    case COB_KEY_END:
        f->fresh = false;
        e->position = end_position(f);
        return -1;
    case COB_KEY_INSERT:
        e->insert = !e->insert;
        return -1;
    case COB_KEY_DELETE:
        delete_at(e, e->position);
        return -1;
    case COB_KEY_BACKSPACE:
        if (e->position > 0) {
            e->position--;
            delete_at(e, e->position);
        }
        return -1;
    default:
        break;
    }
    if (base < COB_KEY_NAMED && plain)
        return type_char(e, (uint32_t)base) ? COB_CRT_ENTER : -1;
    return base >= COB_KEY_NAMED ? key_status(key) : -1;
}

/* The field's characters stored into its data: alphanumeric as UTF-8,
 * blanks after it (JUSTIFIED: before it), a character that does not fit
 * whole left out; numeric through the picture.  A field nothing was typed
 * into keeps its value (USING), or takes its FROM item's (a numeric value
 * as it is: its edited text need not read back as the same number). */
static void store(const field *f)
{
    const cob_screen_item *item = f->item;
    if (!f->changed) {
        cob_screen_field_take(item);
        return;
    }
    if (numeric(item)) {
        char text[COB_SCREEN_FIELD_MAX];
        int32_t length = 0;
        for (int32_t i = 0; i < f->count && length < COB_SCREEN_FIELD_MAX; i++)
            text[length++] = f->chars[i] < 0x80 ? (char)f->chars[i] : ' ';
        cob_screen_field_store(item, text, length);
        return;
    }
    int32_t count = f->count;
    if (item->flags & COB_SCREEN_JUSTIFIED)
        while (count > 0 && f->chars[count - 1] == ' ')
            count--;
    int32_t bytes = 0;
    for (int32_t i = 0; i < count; i++) {
        char encoded[4];
        size_t length = cob_utf8_encode(f->chars[i], encoded);
        if (bytes + (int32_t)length > item->length)
            break;
        bytes += (int32_t)length;
    }
    char to[COB_SCREEN_FIELD_MAX];
    int32_t start = (item->flags & COB_SCREEN_JUSTIFIED) ? item->length - bytes : 0;
    cob_fill(to, ' ', (size_t)item->length);
    for (int32_t i = 0, at = start; at < start + bytes; i++)
        at += (int32_t)cob_utf8_encode(f->chars[i], to + at);
    cob_screen_field_store(item, to, item->length);
}

static int32_t count_fields(const cob_screen_item *items, int32_t count)
{
    int32_t fields = 0;
    for (int32_t i = 0; i < count; i++)
        fields += items[i].kind == COB_SCREEN_FIELD && items[i].to;
    return fields;
}

/* The field and the character the cursor position (from 1) falls on. */
static void start_at(entry *e, int32_t line, int32_t column)
{
    if (line <= 0 || column <= 0)
        return;
    click(e, line - 1, column - 1);
}

int32_t cob_screen_accept(const cob_screen_item *items, int32_t count, int32_t line, int32_t column, int32_t timeout_ms,
                          int32_t *cursor_line, int32_t *cursor_column)
{
    cob_screen_display(items, count, line, column);
    int32_t fields = count_fields(items, count);
    if (fields == 0) {
        screen_state.status = COB_CRT_NO_FIELD;
        return screen_state.status;
    }
    int32_t slots = 0;
    for (int32_t i = 0; i < count; i++)
        if (items[i].kind == COB_SCREEN_FIELD && items[i].to)
            slots += item_width(&items[i]);
    int32_t most = widest(items, count);
    size_t size = (size_t)fields * sizeof(field) + ((size_t)slots + (size_t)most + 1) * sizeof(uint32_t);
    field *all = cob_alloc(size);
    entry e = { all, fields, 0, 0, false, (uint32_t *)(all + fields) };
    uint32_t *chars = e.scratch + most + 1;
    layout l = layout_start(line, column);
    int32_t n = 0;
    for (int32_t i = 0; i < count; i++) {
        int32_t width = item_width(&items[i]);
        int32_t row;
        int32_t at;
        place(&l, &items[i], width, &row, &at);
        if (items[i].kind != COB_SCREEN_FIELD || !items[i].to)
            continue;
        field *f = &all[n++];
        f->item = &items[i];
        f->style = resolve(items, i);
        f->attr = attr_of(&f->style);
        f->row = row;
        f->column = at;
        f->width = width;
        f->chars = chars;
        chars += width;
        f->count = field_chars(&items[i], items[i].from, width, f->chars);
    }
    cob_term_hold(1);
    for (int32_t i = 0; i < fields; i++)
        show_field(&all[i]);
    cob_term_hold(-1);
    int shape = cob_term_cursor_shape(-1);
    enter_field(&e, 0, false);
    if (cursor_line && cursor_column)
        start_at(&e, *cursor_line, *cursor_column);
    int32_t status = -1;
    while (status < 0) {
        place_cursor(&e);
        cob_term_event event;
        cob_term_wait(timeout_ms, &event);
        int32_t before = e.current;
        status = apply(&e, &event);
        show_field(&all[before]);
        if (e.current != before)
            show_field(&all[e.current]);
    }
    int32_t row;
    int32_t at;
    cob_term_cursor(&row, &at);
    cob_term_hold(1);
    for (int32_t i = 0; i < fields; i++) {
        store(&all[i]);
        all[i].count = field_chars(all[i].item, all[i].item->to, all[i].width, all[i].chars);
        cob_term_clear(all[i].row, all[i].column, all[i].row, cob_term_add(all[i].column, all[i].width - 1), all[i].attr);
        show_chars(all[i].row, all[i].column, all[i].width, all[i].chars, all[i].count, all[i].attr, all[i].style.flags, ' ');
    }
    cob_term_hold(-1);
    cob_term_set_cursor(row, at);
    cob_term_cursor_shape(shape);
    cob_term_refresh(false);
    cob_free(all);
    if (cursor_line && cursor_column) {
        *cursor_line = row + 1;
        *cursor_column = at + 1;
    }
    screen_state.status = status;
    return status;
}

int32_t cob_screen_key(int32_t timeout_ms)
{
    screen_state.console = false;
    for (;;) {
        cob_term_event event;
        int32_t key = cob_term_wait(timeout_ms, &event);
        int32_t status;
        if (key == COB_KEY_NONE)
            status = COB_CRT_TIMEOUT;
        else if (key == COB_KEY_ENDED)
            status = COB_CRT_INPUT_ENDED;
        else if (key == COB_KEY_RESIZE)
            status = screen_state.report_resize ? COB_CRT_RESIZED : -1;
        else if (key == COB_KEY_MOUSE)
            status = -1;
        else
            status = key_status(key);
        if (status >= 0) {
            screen_state.status = status;
            return status;
        }
    }
}

int32_t cob_screen_status(void)
{
    return screen_state.status;
}

int32_t cob_screen_lines(void)
{
    int32_t rows;
    int32_t columns;
    cob_term_extent(&rows, &columns);
    return rows;
}

int32_t cob_screen_columns(void)
{
    int32_t rows;
    int32_t columns;
    cob_term_extent(&rows, &columns);
    return columns;
}

void cob_screen_report_resize(int32_t on)
{
    screen_state.report_resize = on != 0;
}

/* Plain DISPLAY while the screen holds the terminal: the text at the
 * cursor, as a terminal shows it: a line past the right edge goes on below,
 * a '\n' starts the next line, and the screen scrolls up past its last. */
static void console_newline(int32_t *row, int32_t *column)
{
    int32_t rows;
    int32_t columns;
    cob_term_size(&rows, &columns);
    *column = 0;
    if (*row + 1 < rows) {
        (*row)++;
        return;
    }
    cob_term_scroll(0, 0, rows - 1, columns - 1, 1, 0, COB_ATTR_STANDARD);
    *row = rows - 1;
}

/* The console's place: the cursor, or the start of the line below it after
 * the screen's own operations. */
static void console_place(int32_t *row, int32_t *column)
{
    cob_term_cursor(row, column);
    if (!screen_state.console && *column != 0)
        console_newline(row, column);
    screen_state.console = true;
}

static void console_write(const char *text, size_t length)
{
    int32_t rows;
    int32_t columns;
    int32_t row;
    int32_t column;
    cob_term_size(&rows, &columns);
    console_place(&row, &column);
    for (size_t i = 0; i < length;) {
        if (text[i] == '\n') {
            console_newline(&row, &column);
            i++;
            continue;
        }
        size_t used;
        uint32_t ch = cob_utf8_decode(text + i, length - i, &used);
        i += used;
        if (column + cob_char_width(ch) > columns)
            console_newline(&row, &column);
        column += cob_term_put(row, column, ch, COB_ATTR_STANDARD);
    }
    cob_term_set_cursor(row, column);
    cob_term_refresh(false);
}

/* Plain ACCEPT while the screen holds the terminal: a line typed at the
 * cursor, each character shown as it comes and going on below past the
 * right edge as console_write's text does; Backspace (Ctrl+Backspace too,
 * the byte 0x08 of some terminals) takes out the last one.  Enter ends it
 * and moves to the next line.  The bytes (UTF-8) into `out`, at most
 * `size`; -1 once the input has ended with nothing typed. */
static int32_t console_read_line(unsigned char *out, int32_t size)
{
    int32_t rows;
    int32_t columns;
    int32_t row;
    int32_t column;
    int32_t length = 0;
    uint32_t typed[COB_SCREEN_FIELD_MAX];
    struct {
        int32_t row;
        int32_t column;
    } shown[COB_SCREEN_FIELD_MAX];
    int32_t count = 0;
    console_place(&row, &column);
    cob_term_set_cursor(row, column);
    for (;;) {
        cob_term_event event;
        int32_t key = cob_term_wait(-1, &event);
        if (key == COB_KEY_ENTER || (key == COB_KEY_ENDED && count > 0))
            break;
        if (key == COB_KEY_ENDED)
            return -1;
        if ((key & ~COB_KEY_CTRL) == COB_KEY_BACKSPACE && count > 0) {
            count--;
            row = shown[count].row;
            column = shown[count].column;
            if (row >= 0)
                cob_term_clear(row, column, row, column + cob_char_width(typed[count]) - 1, COB_ATTR_STANDARD);
            cob_term_set_cursor(row < 0 ? 0 : row, column);
            continue;
        }
        if (key <= 0 || key >= COB_KEY_NAMED || (key & COB_KEY_MODIFIERS) || count == COB_SCREEN_FIELD_MAX)
            continue;
        cob_term_size(&rows, &columns);
        if (column + cob_char_width((uint32_t)key) > columns) {
            bool scrolls = row + 1 >= rows;
            console_newline(&row, &column);
            for (int32_t i = 0; scrolls && i < count; i++)
                shown[i].row--;
        }
        typed[count] = (uint32_t)key;
        shown[count].row = row;
        shown[count].column = column;
        count++;
        column += cob_term_put(row, column, (uint32_t)key, COB_ATTR_STANDARD);
        cob_term_set_cursor(row, column);
    }
    for (int32_t i = 0; i < count; i++) {
        char bytes[4];
        size_t used = cob_utf8_encode(typed[i], bytes);
        if (length + (int32_t)used > size)
            break;
        cob_copy(out + length, bytes, used);
        length += (int32_t)used;
    }
    console_newline(&row, &column);
    cob_term_set_cursor(row, column);
    cob_term_refresh(false);
    return length;
}

const cob_terminal_console cob_term_console = { cob_term_end, console_write, console_read_line };
