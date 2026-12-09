/* The screen runtime for the code cobcy generates (docs/SCREEN.md): the
 * SCREEN SECTION's DISPLAY and ACCEPT, and the extended DISPLAY and ACCEPT
 * of literals and fields at a LINE and COLUMN (X/Open, COBOL 2002).
 *
 * As cob.h's, every entry point takes fixed-width types and pointers.  A
 * screen is a table of cob_screen_item the compiler emits, one entry per
 * screen item in the order of its description (group items included), in
 * writable storage: a clause whose value is an identifier (LINE NUMBER IS
 * identifier, FOREGROUND-COLOR IS identifier, ...) is stored into its entry
 * by the generated code before the DISPLAY or ACCEPT.  An extended DISPLAY
 * or ACCEPT is a table of the statement's operands, one entry each. */
#ifndef COB_SCREEN_H
#define COB_SCREEN_H

#include "cob.h"

#include <stdint.h>

/* The driver (cob_screen_driver): VT is the terminal's, through ECMA-48 and
 * xterm sequences; Dump keeps the screen in memory and writes it as text at
 * the end and at each form feed of its input, for tests; Stream writes the
 * rows a program changed as plain text before it reads keys; Console is
 * the Windows console's, through its cells and input records.  AUTO:
 * Console when the standard input and output are such a console, else VT
 * when they are a terminal, Stream otherwise. */
enum cob_screen_driver_kind {
    COB_SCREEN_DRIVER_AUTO = 0,
    COB_SCREEN_DRIVER_VT = 1,
    COB_SCREEN_DRIVER_DUMP = 2,
    COB_SCREEN_DRIVER_STREAM = 3,
    COB_SCREEN_DRIVER_CONSOLE = 4
};

enum cob_screen_item_kind {
    COB_SCREEN_GROUP = 0,
    COB_SCREEN_LITERAL = 1,
    COB_SCREEN_FIELD = 2
};

/* The longest screen field, in bytes. */
enum { COB_SCREEN_FIELD_MAX = 4096 };

/* The clauses of an item.  A group's HIGHLIGHT, LOWLIGHT, REVERSE-VIDEO,
 * UNDERLINE, BLINK, AUTO, SECURE, REQUIRED, FULL, PROMPT and colors hold
 * for the items it contains unless they give their own; BLANK SCREEN,
 * BLANK LINE, ERASE EOL, ERASE EOS and BELL act where the item stands, when
 * it is displayed. */
enum cob_screen_flag {
    COB_SCREEN_HIGHLIGHT = 0x1,
    COB_SCREEN_LOWLIGHT = 0x2,
    COB_SCREEN_REVERSE = 0x4,
    COB_SCREEN_UNDERLINE = 0x8,
    COB_SCREEN_BLINK = 0x10,
    COB_SCREEN_BLANK_SCREEN = 0x20,
    COB_SCREEN_BLANK_LINE = 0x40,
    COB_SCREEN_ERASE_EOL = 0x80,
    COB_SCREEN_ERASE_EOS = 0x100,
    COB_SCREEN_BELL = 0x200,
    COB_SCREEN_AUTO = 0x400,
    COB_SCREEN_SECURE = 0x800,
    COB_SCREEN_REQUIRED = 0x1000,
    COB_SCREEN_FULL = 0x2000,
    COB_SCREEN_PROMPT = 0x4000,
    COB_SCREEN_JUSTIFIED = 0x8000,
    COB_SCREEN_BLANK_ZERO = 0x10000,
    COB_SCREEN_LINE_PLUS = 0x20000,
    COB_SCREEN_COLUMN_PLUS = 0x40000,
    COB_SCREEN_UPPER = 0x80000,
    COB_SCREEN_LOWER = 0x100000
};
/* The flags a group gives the items it contains (PROMPT with its character, and the colors, too). */
enum {
    COB_SCREEN_INHERITED = COB_SCREEN_HIGHLIGHT | COB_SCREEN_LOWLIGHT | COB_SCREEN_REVERSE | COB_SCREEN_UNDERLINE | COB_SCREEN_BLINK |
                           COB_SCREEN_AUTO | COB_SCREEN_SECURE | COB_SCREEN_REQUIRED | COB_SCREEN_FULL | COB_SCREEN_UPPER |
                           COB_SCREEN_LOWER
};

/* A screen item.
 *
 * Position: `line` and `column` count from 1; 0 is not given.  With
 * COB_SCREEN_LINE_PLUS the value is an offset from the line of the item
 * before, with COB_SCREEN_COLUMN_PLUS from its last column (PLUS 1 follows
 * it directly).  An item without LINE is
 * on the line of the item before; without COLUMN it follows that item
 * directly, or starts at column 1 when it gives a LINE.  A group's position
 * is where its first item starts.  The positions of a screen DISPLAYed or
 * ACCEPTed AT a line and column count from there.
 *
 * A literal shows `text`, `length` bytes of UTF-8.  A field is an item of
 * its own picture: `attr`, `length` bytes (at most COB_SCREEN_FIELD_MAX),
 * taking `length` columns.  It shows a MOVE of `from` (FROM, or USING with
 * `to` the same) into it, its bytes as UTF-8 up to a NUL byte, and an
 * ACCEPT stores what is typed into it and MOVEs it to `to` (TO, or USING):
 * a numeric field edits and de-edits by its picture as any item does.  A
 * field without `from` shows blanks (the PROMPT character while it is
 * ACCEPTed); one without `to` is not entered.
 *
 * `foreground` and `background` are COBOL's colors 0 to 7 (black, blue,
 * green, cyan, red, magenta, brown, white), -1 when not given; HIGHLIGHT
 * shows the bright form of the foreground.  `prompt` is the PROMPT
 * character's code point, 0 for the default '_'.  `parent` is the index of
 * the group the item is in, -1 at the top. */
typedef struct cob_screen_item {
    const char *text;
    const cob_attr *attr;
    cob_field *from;
    cob_field *to;
    int32_t kind;
    int32_t parent;
    int32_t flags;
    int32_t line;
    int32_t column;
    int32_t foreground;
    int32_t background;
    int32_t length;
    int32_t prompt;
} cob_screen_item;

/* CRT STATUS: GnuCOBOL's four-digit codes (COB-CRT-STATUS), docs/SCREEN.md. */
enum cob_crt_status {
    COB_CRT_ENTER = 0,
    COB_CRT_F1 = 1001,
    COB_CRT_F64 = 1064,
    COB_CRT_PAGE_UP = 2001,
    COB_CRT_PAGE_DOWN = 2002,
    COB_CRT_UP = 2003,
    COB_CRT_DOWN = 2004,
    COB_CRT_ESCAPE = 2005,
    COB_CRT_TAB = 2007,
    COB_CRT_BACK_TAB = 2008,
    COB_CRT_LEFT = 2009,
    COB_CRT_RIGHT = 2010,
    COB_CRT_INSERT = 2011,
    COB_CRT_DELETE = 2012,
    COB_CRT_BACKSPACE = 2013,
    COB_CRT_HOME = 2014,
    COB_CRT_END = 2015,
    COB_CRT_NO_FIELD = 8000,
    COB_CRT_TIMEOUT = 8001,
    COB_CRT_INPUT_ENDED = 8002,
    COB_CRT_RESIZED = 8003
};

/* The driver the screen uses (enum cob_screen_driver_kind), from the
 * program option -screen=; it takes effect when the screen is first used,
 * and again after cob_finish.  The default is COB_SCREEN_DRIVER_AUTO. */
void cob_screen_driver(int32_t kind);

/* DISPLAY of `count` items (a screen, or an extended DISPLAY's operands);
 * with `line` and `column` not 0, the screen's positions count from there
 * (DISPLAY screen AT). */
void cob_screen_display(const cob_screen_item *items, int32_t count, int32_t line, int32_t column);

/* The milliseconds of TIMEOUT's units: seconds, or hundredths (BEFORE TIME). */
enum { COB_TIMEOUT_MS_PER_SECOND = 1000, COB_TIMEOUT_MS_PER_HUNDREDTH = 10 };
/* ACCEPT of `count` items: the items displayed, then the fields with `to`
 * entered one after the other until a key ends it; the CRT STATUS returned
 * and the fields stored.  `timeout_ms` is the longest wait for a key
 * (negative: no limit).  `cursor_line` and `cursor_column` (NULL when the
 * program has no CURSOR IS item) give where the cursor starts when they
 * are not 0, and receive where it was at the end. */
int32_t cob_screen_accept(const cob_screen_item *items, int32_t count, int32_t line, int32_t column, int32_t timeout_ms,
                          int32_t *cursor_line, int32_t *cursor_column);

/* A key waited for (ACCEPT OMITTED): its CRT STATUS (0 for Enter and the
 * keys that type a character). */
int32_t cob_screen_key(int32_t timeout_ms);

/* The CRT STATUS of the last ACCEPT. */
int32_t cob_screen_status(void);

/* The screen's size (ACCEPT ... FROM LINES, FROM COLUMNS). */
int32_t cob_screen_lines(void);
int32_t cob_screen_columns(void);

/* Whether a change of the terminal's size ends an ACCEPT (with
 * COB_CRT_RESIZED, the fields stored) so that the program can lay its
 * screen out again; off at the start, when the screen keeps its cells and
 * the ACCEPT goes on. */
void cob_screen_report_resize(int32_t on);

#endif
