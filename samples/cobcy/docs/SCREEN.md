# The screen runtime

coblib's terminal library: the screen a COBOL program shows with the SCREEN SECTION and the
extended DISPLAY and ACCEPT (X/Open, COBOL 2002), the keys it reads, and the drivers that show the
screen on a terminal, on the Windows console, in a test's text or as plain text. Its design follows
the terminal system of the xbase project (the screen model, the decoder of a terminal's keys, the
VT, Console and Dump drivers), rewritten in coblib's freestanding C: single-threaded, no allocation but
`cob_os_alloc`, no C library outside the `os_*.c` layers. The compiler emits its calls for the
SCREEN SECTION and the extended DISPLAY and ACCEPT (MAPPING.md, "Screen section").

| File | Contents |
|------|----------|
| `cob_screen.h` | the interface the generated code calls: screen item descriptors, DISPLAY, ACCEPT, CRT STATUS |
| `term.h` | the terminal layer inside coblib: the model, keys and events, drivers, the device's I/O |
| `term_screen.c` | the screen model and its text dump |
| `term_width.c` | UTF-8, and the width of characters on a terminal (Unicode 18.0.0 data) |
| `term_keys.c` | the decoder of a device's bytes, the event queue, the wait for a key |
| `term_driver.c` | which driver is in use, when it opens and ends, the device's I/O, the Dump and Stream drivers |
| `term_vt.c` | the VT driver |
| `term_console.c` | the Console driver (the Windows console) |
| `term_cobol.c` | the COBOL screen runtime: layout, DISPLAY, ACCEPT, CRT STATUS |
| `term_field.c` | fields: what a field shows of its FROM item, what is typed stored into its TO item, through coblib's MOVE |

## Layers

1. **The screen model** (`term_screen.c`): a grid of cells, each a Unicode character with its
   width (1, or 2 for a wide character, whose second cell continues the first), a combining mark
   that goes on it, and an attribute; the cursor and its shape (hidden, normal, insert); the
   depth of held updates. Every screen operation works on the model only, so every driver shows
   the same thing.
2. **Keys and events** (`term_keys.c`): one queue of events, filled by decoding the driver's input
   while the program waits for a key.
3. **Drivers** (`term_driver.c`, `term_vt.c`, `term_console.c`): the only code that does terminal
   I/O, through the device's I/O functions (`cob_term_io`: the standard input and output by
   default, a test's fake device with `cob_term_set_io`) or a console of cells (`cob_os_console`:
   the system's by default, a test's fake console with `cob_term_set_console`).
4. **The COBOL runtime** (`term_cobol.c`, `term_field.c`): screen items laid out, displayed on
   the model, and entered field by field; the console's plain DISPLAY and ACCEPT while the screen
   holds the terminal.

## The screen model

* The model is 24 rows by 80 columns until a driver tells the terminal's size. Positions count
  from 0; the cursor may stand outside the screen, and a write shows only what falls within it.
* An attribute is 16 bits: the foreground color in bits 0 to 3 and the background in bits 4 to 7,
  each one of 16 (blue 1, green 2, red 4, bright 8: COBOL's colors 0 to 7 and their bright forms),
  then bold (0x100), dim (0x200), underline (0x400), blink (0x800) and reverse video (0x1000).
  The default is white on black (0x07).
* Text is UTF-8; an invalid byte is U+FFFD. A character of width 0 (a combining mark) goes on the
  character before it. A wide character that does not fit at the right edge is not shown;
  writing over either half of one, or a clear or a scroll that cuts it, blanks its other half.
* The rows are a ring in storage: a scroll of the whole screen turns the ring and blanks the rows
  that come in, instead of moving every row. A resize keeps the cells that still fit, from the
  top left, and fills the new ones with blanks.
* `cob_term_scroll` moves a rectangle up, down, left or right (or clears it).
* `cob_term_hold(1)` and `cob_term_hold(-1)` hold updates: a DISPLAY of a whole screen is shown
  once, when the depth is 0 again.
* The model marks the rows each operation changes and counts the whole-screen scrolls; a driver
  reads both (`cob_term_take_changes`, `cob_term_scrolled`) to send only what changed.

## Keys and events

A key is a character's code point, or a named key (`COB_KEY_UP` ... `COB_KEY_F12`, from
`COB_KEY_NAMED` = 0x110000, past every code point), with the modifier bits `COB_KEY_SHIFT`,
`COB_KEY_ALT` and `COB_KEY_CTRL`. A control byte typed is Ctrl with its letter (0x01 is
Ctrl+A). The other events are `COB_KEY_MOUSE` (with the cell, the button and press, release or
move), `COB_KEY_RESIZE`, and `COB_KEY_ENDED` once the input has ended.

The decoder reads the sequences of ECMA-48 as xterm and the terminals that follow it send them:

| Bytes | Keys |
|-------|------|
| `CSI A` to `D`, `SS3 A` to `D` | arrows |
| `CSI H`, `CSI F`, `CSI 1 ~`, `CSI 4 ~`, `CSI 7 ~`, `CSI 8 ~`, `SS3 H`, `SS3 F` | Home, End (VT220's and rxvt's too) |
| `CSI 2 ~`, `CSI 3 ~`, `CSI 5 ~`, `CSI 6 ~` | Ins, Del, PgUp, PgDn |
| `SS3 P` to `S`, `CSI 11 ~` to `CSI 24 ~`, `CSI [ A` to `E` | F1 to F12 (the Linux console's F1 to F5) |
| `CSI 1 ; m X`, `CSI n ; m ~`, `SS3 1 ; m X`, `SS3 m X` | the same with modifiers: m is 1 + Shift 1, Alt 2, Ctrl 4, Meta 8 (Meta is Alt) |
| `CSI Z` | Shift+Tab |
| `CSI code ; m u`, `CSI 27 ; m ; code ~` | a key named by its code (Ctrl+letter, Alt+key, Enter, Tab, Backspace, Escape) |
| Escape and an ASCII key | Alt with that key, from a terminal |
| `CSI < b ; x ; y M` or `m`, `CSI M b x y` | mouse reports (SGR, mode 1006; X10) |
| `CSI 200 ~` ... `CSI 201 ~` | bracketed paste: the text as typed, its line ends as Enter, an Escape in it dropped |

From a terminal a carriage return is Enter and a line feed Ctrl+Enter; the terminal's erase
character (its Backspace, DEL by default) is Backspace and the other of DEL and BS Ctrl+Backspace.
From a stream (the Dump and Stream drivers: a pipe, a file) the end of a line (CR, LF or both) is
Enter, both DEL and BS are Backspace, and Escape followed by a byte is both keys (but `ESC [` and
`ESC O` still start sequences). A sequence of no key is dropped whole (also one longer than 48
bytes); a control byte inside one ends it and is a key itself. An Escape (or an Escape and one
byte) or the start of a UTF-8 character waits 50 ms for the rest, and what the device holds then
is read before the wait ends: a lone Escape is the Escape key after it. Escape and two bytes or
more are a sequence's start, which waits for its end however long that takes.

`cob_term_wait(milliseconds, &event)` takes the next event; while the queue is empty it shows the
model, asks the driver what the device tells besides its bytes (the VT driver's size), and reads
the device for at most the time left (in slices of 100 ms for the VT driver, so that a resize is
seen while the program waits). It reads the device at least once, so a key typed ahead comes
even with a wait of 0 ms; it returns `COB_KEY_NONE` when no key came in time.

## Drivers

`cob_screen_driver(kind)` chooses the driver (meant for a program option such as `-screen=`):
`COB_SCREEN_DRIVER_VT`, `COB_SCREEN_DRIVER_CONSOLE`, `COB_SCREEN_DRIVER_DUMP`,
`COB_SCREEN_DRIVER_STREAM`, or `COB_SCREEN_DRIVER_AUTO` (the default): Console when the standard
input and output are a console of cells (Windows), else VT when they are a terminal, Stream
otherwise. The driver opens when the screen is first used (a program that never uses the screen
never touches the terminal); the VT and Console drivers fall back to Stream when the device is
not theirs (and AUTO's Console to VT first). The console's buffered output is written out before the driver opens and before each
of its writes, so plain DISPLAY output and the screen keep their order. `cob_finish` ends the
driver (also `STOP RUN`, and a run-time error before its report), and a later screen operation
opens the driver chosen then. No environment variable is read.

### VT

The terminals that follow xterm's sequences (xterm, VTE terminals, Konsole, kitty, Alacritty,
WezTerm, foot, tmux, GNU screen, the Linux console, Windows Terminal through WSL or SSH).

* **Taking the terminal.** Its modes are saved and its input made raw: each byte at once, no echo,
  no line editing, no signals from Ctrl+C, Ctrl+Z or Ctrl+\ (they are keys), no flow control, the
  carriage return untranslated; the output's processing is kept. Then `CSI ?1049h` (the alternate
  screen), `CSI ?7l` (no wrap at the right edge), `CSI ?1000h CSI ?1002h CSI ?1006h` (mouse
  buttons and drags in SGR's form) and `CSI ?2004h` (bracketed paste).
* **Drawing.** It keeps what the terminal shows (its front) and sends only what changed: in each
  changed row the cells from the first that differs to the last, a run of cells of one attribute
  after its SGR, a cursor move after a wide character (the terminal may count it otherwise). A
  whole-screen scroll is the terminal's own: `CSI H` and `CSI n M` (lines deleted at the top) or
  `CSI n L`, after which only the rows that came in are drawn. A new size, or a scroll by the
  screen's height or more, draws everything anew after `CSI 0m CSI H CSI 2J`.
* **Colors.** `CSI 0 ; renditions ; fore ; back m`: bold 1, dim 2, underline 4, blink 5, reverse 7;
  the foreground 30 to 37 (bright 90 to 97), the background 40 to 47 (bright 100 to 107), in the
  terminal's 16-color palette (blue and red trade places between the model's order and ANSI's).
* **The cursor.** Shown at the model's cursor while its shape is not hidden and it lies on the
  screen (one past the last column: on the last), hidden otherwise (`CSI ?25l`, `CSI ?25h`); its
  shape by DECSCUSR: `CSI 4 q` (an underline) for the normal cursor, `CSI 2 q` (a block) for
  insertion.
* **Size.** The terminal's size (`TIOCGWINSZ`) when it opens and before each wait for input; a
  new one resizes the model, queues `COB_KEY_RESIZE` and draws the screen anew. No signal handler
  is needed (SIGWINCH is not used), so the freestanding build behaves the same.
* **Bell.** BEL, at once.
* **Giving the terminal back.** The last changes shown, then `CSI 0m CSI ?2004l CSI ?1006l
  CSI ?1002l CSI ?1000l CSI ?7h CSI 0 q CSI ?25h CSI ?1049l`, then the saved modes once the
  output has drained: at `cob_finish` (the generated main's end, `STOP RUN`) and before a run-time
  error's report, which then shows on the terminal's own screen.

### Console

The Windows console, through its own functions (`cob_os_console`, implemented by `os_windows.c`;
the other layers have none): cells and input records, so it works on every Windows console,
the old ones without xterm's sequences included. Its design is xbase's Console driver.

* **Taking the console.** Its modes, cursor and what its window shows are saved; the input
  reports keys, the mouse and the buffer's resizes, with Ctrl+C a key and quick edit off; the
  window's top left is the screen's origin. There is no alternate screen: giving the console back
  writes back the cells saved and puts the cursor where it was, as the VT driver's alternate
  screen does.
* **Drawing.** It keeps what the console shows (its front) and writes only what changed: in each
  changed row the cells from the first that differs to the last, in one `WriteConsoleOutputW`.
  The console's cells stay where they are when the model scrolls, so a scroll compares every row.
  A cell holds one UTF-16 unit: a character past the Basic Multilingual Plane shows as U+FFFD, a
  wide character fills its two cells (the leading and the trailing one,
  `COMMON_LVB_LEADING_BYTE` and `COMMON_LVB_TRAILING_BYTE`), a combining mark is not shown; a
  control character shows as DOS showed it (`cob_term_shown`).
* **Colors.** The console's attribute is the PC's: the model's colors as they are; bold the bright
  foreground, dim the plain one, blink the bright background (as the PC's text modes showed
  them), reverse the two colors traded, underline `COMMON_LVB_UNDERSCORE`.
* **The cursor.** Shown at the model's cursor as the VT driver shows it, a quarter of the cell
  for the normal cursor and the whole cell for insertion; hidden otherwise.
* **Keys.** Each key press as the decoder makes a terminal's bytes (Keys and events): the named
  keys by their virtual-key codes with Shift, Alt and Ctrl; a control character as Ctrl with its
  letter; a character with Alt as Alt with it, but AltGr's (Ctrl with the right Alt) as the
  character; the others as themselves, repeated as the record counts; a character an Alt+keypad
  entry makes; the halves of a surrogate pair joined.
* **Mouse.** A button pressed or let go (each that changed since the last record), a move with a
  button down, the wheel (away from the user: up).
* **Size.** The window's size when it opens, before each wait for input and on a buffer resize
  record; a new one resizes the model, queues `COB_KEY_RESIZE` and draws the screen anew.
* **Bell.** BEL written to the console.
* **Signals.** The console's events that end the program (Ctrl+Break, the window closed, the
  session ending) give the console back, as the C run time's fatal signals do (The
  operating-system layer).

### Dump

For tests: the screen in memory, written as text when the program ends and when the program asks
for a key after a form feed (Ctrl+L) of the input, which is no key. The keys come from the
standard input as a stream's, mouse reports too. The format is the xbase Dump driver's:

```
screen 3 x 12, cursor 1, 4
 0|Hello
 1|  ab中c
 2|ok        xy
colors
 0|1F*5 07*7
 1|07*2 07u*5 07*5
 2|07hr*2 07*10
```

`screen <rows> x <columns>, cursor <row>, <column>`, then each row's characters after its number
(right-aligned in two digits, more for more rows) and a bar: UTF-8, trailing blanks left out, a
control character as its Unicode picture (U+2400 on, DEL U+2421), a mark after its character.
Then, after `colors`, each row whose attributes are not all 07, as runs of attribute and count:
the colors as two hexadecimal digits (background, foreground) and, beyond xbase's format, a letter
for each rendition: `h` bold (HIGHLIGHT), `l` dim (LOWLIGHT), `u` underline, `b` blink, `r`
reverse video.

### Stream

When there is no terminal: before each wait for a key and at the end, the rows changed since,
those that are not blank, as lines of plain text (trailing blanks left out, a control character as
the VT driver shows it: the glyph DOS showed for it, `cob_term_shown`; the Dump driver keeps
xbase's format, Unicode's control pictures). The keys come from the standard input as a stream's: a line typed and Enter fills a
field.

## The COBOL interface (`cob_screen.h`)

### Screen descriptors

The compiler emits a table of `cob_screen_item`, one entry per screen item in the order of its
description, group items included, each with the index of its group (`parent`, -1 at the top). An
extended DISPLAY or ACCEPT (`DISPLAY "Total" amount AT LINE 5 COLUMN 10 WITH HIGHLIGHT`) is a
table of its operands. Tables live in writable storage: a clause whose value is an identifier
(`LINE NUMBER IS n`, `FOREGROUND-COLOR IS c`, `AT position-item`) is stored into its entry by the
generated code before the call.

| Member | Type | Meaning |
|--------|------|---------|
| `text` | `const char *` | a literal's text, `length` bytes of UTF-8 |
| `attr` | `const cob_attr *` | a field's own attributes, from its picture (`cob.h`) |
| `from` | `cob_field *` | what a field shows: FROM, or USING (then `to` is the same); NULL: blanks |
| `to` | `cob_field *` | where ACCEPT stores: TO, or USING; NULL: the field is not entered |
| `kind` | `int32_t` | `COB_SCREEN_GROUP`, `COB_SCREEN_LITERAL`, `COB_SCREEN_FIELD` |
| `parent` | `int32_t` | the index of the item's group, -1 at the top; a group comes before its items |
| `flags` | `int32_t` | the clauses (below) |
| `line`, `column` | `int32_t` | from 1, 0 when not given; with `LINE_PLUS` (`COLUMN_PLUS`) an offset |
| `foreground`, `background` | `int32_t` | COBOL's colors 0 to 7, -1 when not given |
| `length` | `int32_t` | a literal's bytes; a field's bytes (and columns), at most `COB_SCREEN_FIELD_MAX` (4096) |
| `prompt` | `int32_t` | the PROMPT character's code point, 0 for `_` |

Flags: `COB_SCREEN_HIGHLIGHT`, `LOWLIGHT`, `REVERSE`, `UNDERLINE`, `BLINK`, `BLANK_SCREEN`,
`BLANK_LINE`, `ERASE_EOL`, `ERASE_EOS`, `BELL`, `AUTO`, `SECURE`, `REQUIRED`, `FULL`, `PROMPT`,
`JUSTIFIED` (JUSTIFIED RIGHT), `BLANK_ZERO` (BLANK WHEN ZERO), `LINE_PLUS`, `COLUMN_PLUS`, and
GnuCOBOL's `UPPER` and `LOWER`. A group's HIGHLIGHT, LOWLIGHT, REVERSE-VIDEO, UNDERLINE, BLINK,
AUTO, SECURE, REQUIRED, FULL, UPPER, LOWER, PROMPT and colors hold for the items it contains
unless they give their own, also when a DISPLAY or ACCEPT names an item inside a screen (the
compiler gives it its groups' clauses); BLANK SCREEN, BLANK LINE, ERASE EOL, ERASE EOS and BELL act
where the item stands, when it is displayed, in its colors.

Layout: an item without LINE is on the line of the item before; without COLUMN it follows that
item directly, or starts at column 1 when it gives a LINE. `LINE PLUS n` is n lines below the item
before, `COLUMN PLUS n` n columns after its last (`COLUMN PLUS 1` follows it directly). A group's
place is where its first item starts. The first item starts at line 1, column 1, or at the
position the DISPLAY or ACCEPT gives (`AT LINE l COLUMN c`), from which the screen's positions
then count.

Attributes: the foreground (white by default) and background (black by default) are COBOL's
colors, the model's 0 to 7; HIGHLIGHT shows the foreground's bright form, in bold; LOWLIGHT dim,
UNDERLINE, BLINK and REVERSE-VIDEO the renditions of their names. A field is an item of its own
picture (`attr`, `length` bytes): it shows a MOVE of its FROM item into it (coblib's MOVE: a
numeric edited field edits, an alphanumeric one takes the bytes), as UTF-8 up to a NUL byte
(blanks for zero with BLANK WHEN ZERO); SECURE shows `*` for every character that is not a blank.

### Functions

```c
void cob_screen_driver(int32_t kind);
void cob_screen_display(const cob_screen_item *items, int32_t count, int32_t line, int32_t column);
int32_t cob_screen_accept(const cob_screen_item *items, int32_t count, int32_t line, int32_t column,
                          int32_t timeout_ms, int32_t *cursor_line, int32_t *cursor_column);
int32_t cob_screen_key(int32_t timeout_ms);
int32_t cob_screen_status(void);
int32_t cob_screen_lines(void);
int32_t cob_screen_columns(void);
void cob_screen_report_resize(int32_t on);
```

* `cob_screen_display`: DISPLAY of a screen, or of an extended DISPLAY's operands; `line` and
  `column` (from 1, 0 for none) are the AT position. The cursor stays after the last item.
* `cob_screen_accept`: ACCEPT of a screen or of an extended ACCEPT's operands. The items are
  displayed, then the fields with a `to` are entered (below); when the ACCEPT ends every field is
  stored and shown again from its data (a numeric field edited). It returns the CRT STATUS.
  `timeout_ms` is the longest wait for each key (negative: no limit; TIMEOUT AFTER n seconds is
  n * 1000, held at the largest `int32_t` for a time past it, 0 for a negative one). `cursor_line` and `cursor_column` are the CURSOR IS item's line and column (NULL when
  the program has none): when not 0 the cursor starts on the field and character there; at the end
  they receive the cursor's position.
* `cob_screen_key`: ACCEPT OMITTED, a key waited for: its CRT STATUS (0 for Enter and a
  character).
* `cob_screen_status`: the CRT STATUS of the last ACCEPT.
* `cob_screen_lines`, `cob_screen_columns`: the screen's size (ACCEPT ... FROM LINES, COLUMNS),
  without opening it: the open screen's, else the terminal's it would open on, else 24 by 80.
* `cob_screen_report_resize(1)`: a change of the terminal's size ends an ACCEPT with 8003 (the
  fields stored), so that the program lays its screen out again from LINES and COLUMNS; by default
  the screen keeps its cells and the ACCEPT goes on.

### Entering fields

The fields are entered in the order of the items. A field's text starts as its FROM or USING
value (blanks for TO alone); a blank shows the PROMPT character while the field is entered.

| Key | What it does |
|-----|--------------|
| a character | over the character at the cursor, or before it in insert mode; the cursor moves right |
| | (an insertion into a full field is refused, with the bell; the cursor stays on the last position) |
| | AUTO: filling the last position goes to the next field, from the last field ends as Enter |
| Ins | insert mode on or off (the cursor a block while it is on) |
| Backspace, Del | the character before the cursor, or at it, taken out, the rest moved left |
| Left, Right | a character; past the field's start or end, the previous or next field |
| Home, End | the field's start; after its last character that is not a blank |
| Tab, Shift+Tab | the next or previous field (round) |
| Down, Up | the next or previous field |
| a left click | the field and character clicked |
| Enter | ends the ACCEPT (status 0) once every field passes its checks |
| Esc, PgUp, PgDn, F1 to F12 with Shift, Ctrl, Alt | end the ACCEPT with their CRT STATUS |

A numeric field accepts digits, `+`, `-`, `.`, `,`, blanks and the letters of CR and DB; the first
character typed after the cursor entered the field replaces its text (unless the cursor moved within
it first). The text is read as NUMVAL reads text (`cob_decimal_from_text`): the number of its
digits with the decimal point (`,` with DECIMAL-POINT IS COMMA), negative with a minus sign, CR or
DB anywhere; it is stored into the field (fitted to its picture as a store does) and the field
MOVEd to the TO item (`term_field.c`, through `numeric.c` and `move.c`; that file is the one place
where the screen meets the items' storage). A field nothing was typed into keeps its value (USING),
or takes its FROM item's (an item or a literal) by a MOVE of it to the TO item: its edited text need
not read back as the same number (`9990` shows an inserted zero). An item of an implied decimal
point (`PIC 9(3)V99`, of any usage) is shown with its point, as GnuCOBOL shows it: the compiler
(`cg_screen.c`) edits the field by the picture of its digits and point (`999.99`, and `-999.99`
for `PIC S9(3)V99`: a column for the sign first; the point a comma with DECIMAL-POINT IS COMMA,
for a binary, packed or signed DISPLAY item too), so text typed over it reads back with the item's
decimals: 123.45 with its second digit typed over as 9 is 193.45. An alphanumeric field is stored
as UTF-8 padded with blanks (JUSTIFIED: blanks before the text), then MOVEd to the TO item; a
character whose bytes do not fit is left out. UPPER and LOWER change the case of letters typed.

Checks: REQUIRED refuses a field of blanks, FULL a field filled in part (blanks at its end, but not
all blanks). Moving forward out of a field that fails (Tab, Down, Right, AUTO) rings the bell and
stays; Enter goes to the first field that fails and rings the bell. Moving back is always allowed,
and the keys that end the ACCEPT with another status do not check.

### CRT STATUS

The four-digit codes of GnuCOBOL's `COB-CRT-STATUS` (`screenio.cpy`), and two of cobcy's own:

| Code | Meaning |
|------|---------|
| 0000 | Enter (or AUTO past the last field) |
| 1001 to 1012 | F1 to F12 |
| 1013 to 1024 | Shift+F1 to F12 |
| 1025 to 1036 | Ctrl+F1 to F12 |
| 1037 to 1048 | Ctrl+Shift+F1 to F12 |
| 1049 to 1060 | Alt+F1 to F12 |
| 1061 to 1064 | Alt+Shift+F1 to F4 |
| 2001, 2002 | PgUp, PgDn |
| 2003, 2004 | Up, Down (ACCEPT OMITTED) |
| 2005 | Esc |
| 2007, 2008 | Tab, Shift+Tab (ACCEPT OMITTED) |
| 2009, 2010 | Left, Right (ACCEPT OMITTED) |
| 2011, 2012, 2013 | Ins, Del, Backspace (ACCEPT OMITTED) |
| 2014, 2015 | Home, End (ACCEPT OMITTED) |
| 8000 | no field to enter |
| 8001 | no key within the timeout |
| 8002 | the input ended (cobcy's: a stream or a test's input has no more keys) |
| 8003 | the terminal's size changed (cobcy's, with `cob_screen_report_resize(1)`) |

## The operating-system layer

`os.h` has the terminal's services the VT driver uses: `cob_os_is_terminal`,
`cob_os_terminal_raw` (the modes saved into an opaque `cob_os_terminal_modes` and the input made
raw, the erase character returned), `cob_os_terminal_restore`, `cob_os_terminal_size`,
`cob_os_read_wait` (read once input is there, with a timeout), `cob_os_monotonic_ms`, and
`cob_os_on_fatal_signal`: a function to run when a signal ends the program; and for the Console
driver `cob_os_console_device`, the system's console of cells (`cob_os_console`: taken and given
back, its size, input records read with a timeout, cells written, the cursor, the bell), NULL in
the layers of systems without one.

* `os_posix.c`: `isatty`, `tcgetattr`, `tcsetattr` (`TCSADRAIN`), `ioctl(TIOCGWINSZ)`, `poll`,
  `read`, `clock_gettime(CLOCK_MONOTONIC)`; `sigaction` for SIGHUP, SIGINT, SIGQUIT, SIGTERM,
  SIGILL, SIGABRT, SIGFPE, SIGSEGV and SIGBUS while the VT driver holds the terminal: the handler
  writes the sequences that give the terminal back and puts its modes back (`write` and
  `tcsetattr`, which a handler may call), then the signal acts as it would have: the action it had
  before is put back (a handler the program installed earlier, or the default) and the signal raised
  again, delivered once the handler returns (`SA_RESETHAND`, `sigaction`, `raise`). A signal the
  program inherited ignored stays ignored. The VT driver installs the handler before it makes the
  terminal raw and removes it after it puts the modes back, so a signal at any time leaves the
  terminal as it found it.
* `os_windows.c`: the console's modes (`GetConsoleMode`, `SetConsoleMode`), for the VT driver
  with `ENABLE_VIRTUAL_TERMINAL_INPUT` (keys as xterm's sequences, read from the key records'
  characters) and `ENABLE_VIRTUAL_TERMINAL_PROCESSING` (Windows 10 on; a console without them is
  no VT terminal), the window's size (`GetConsoleScreenBufferInfo`), a pipe looked at with
  `PeekNamedPipe` while it waits, `GetTickCount64`; the Console driver's console
  (`ReadConsoleInputW`, `WriteConsoleOutputW`, `ReadConsoleOutputW`, `SetConsoleCursorInfo`,
  `SetConsoleCursorPosition`). The fatal signals are the C run time's (`signal` for SIGINT,
  SIGTERM, SIGABRT, and SIGSEGV, SIGFPE and SIGILL, which MinGW-w64's run time raises for a fault
  the program does not handle), chained as `os_posix.c` chains them, and the console's events that
  end the program (`SetConsoleCtrlHandler`), which a thread of the system's reports: the handler
  runs once, by whichever comes first.
* `os_linux.c`: `ioctl` (`TCGETS`, `TCSETSW`, `TIOCGWINSZ`), `ppoll` (AArch64 has no `poll`; the
  signal set is NULL, so its size argument is not read), `read`, `clock_gettime(CLOCK_MONOTONIC)`.
  The kernel's `struct termios` and ioctl numbers are asm-generic's on AArch64 and s390x and
  PowerPC's own there: `c_cc` before `c_line`, the two speeds added (44 bytes), other flag values
  and `VMIN` 5, `VTIME` 7, and ioctl numbers that encode the size (`0x402c7413`, `0x802c7415`,
  `0x40087468`). The system-call numbers, the structures' layouts and every constant were checked
  against the kernel's uapi headers of each target (`asm/unistd.h`, `asm/termbits.h`,
  `asm/ioctls.h`, `asm/termios.h`, `asm/poll.h`). The same signals as the hosted layer, through
  `rt_sigaction` with the kernel's `struct sigaction` (handler, flags, restorer, a 64-signal mask in
  longs: signal n at bit n - 1 from the first long, so two words on 32-bit PowerPC) and no restorer
  (the kernel returns through its own trampoline): the handler runs, the action the signal had is
  put back, and the signal is sent again (`kill` to `getpid`) and unblocked (`rt_sigprocmask`), so
  it acts at once. The signal numbers are the same on AArch64, PowerPC and s390x.

## Tests

`tests/unit/term_test.c` (`make test-unit`, and on every target `tests/run_tests.sh` runs it as it
runs coblib's checks) drives the API with a fake device: scripted input bytes (form feeds for the
Dump driver's snapshots, pauses for timeouts) and captured output. It checks the model's text and
attributes, wide characters and marks, scrolls of the whole screen and of rectangles and resizes; the decoder for every class of sequence above, split reads and the
Escape's wait; the key wait, its timeout, the input's end and a resize; the Dump and Stream
drivers' output; DISPLAY of a screen with groups, positions, colors and every rendition, BLANK
SCREEN, ERASE EOL and EOS, BELL; ACCEPT of several fields with editing keys, insert mode, AUTO,
SECURE, PROMPT, REQUIRED, FULL, JUSTIFIED, UPPER, LOWER, clicks, numeric fields typed into and
left as they are, CURSOR IS, every CRT STATUS class, a timeout and a resize; plain DISPLAY and
ACCEPT through the screen; the
VT driver's exact bytes for a known screen, a one-cell change, held updates, a whole-screen scroll,
a new size and the bell, and the modes given back; and the operating-system functions on a file.
The Console driver runs against a fake console of cells and input records (`cob_term_set_console`),
on every target: the cells written whole, then only those that change, the attributes, wide
characters, the cursor, a scroll, the keys with their modifiers, the mouse, a resize, the bell
and the console given back. `tests/unit/fatal_signal.c` waits until `tests/run_tests.sh` ends it
with SIGTERM from outside, on every target that runs, hosted and freestanding but Windows (Wine
turns no signal from outside into the console's events): its handler must run and the signal end
it.

## The console on the screen

Once a screen operation has taken the terminal, the console goes through the screen until it ends
(`cob_terminal` in `cob_internal.h`, which `file.c` calls): a plain DISPLAY writes at the screen's
cursor (on a line of its own after a screen's DISPLAY or ACCEPT; a line past the right edge goes on
below, and the screen scrolls past its last line), and a plain ACCEPT reads a line from the
screen's keys, echoed there as a plain DISPLAY writes (past the right edge on the line below, the
screen scrolling past its last line); Backspace and Ctrl+Backspace (a terminal's BS, 0x08, when
its erase character is DEL) take out the last character, across the lines, and Enter ends it. The input the
console read ahead before the screen opened is the screen's first keys (`cob_console_take_input`),
so the two never lose each other's keys. DISPLAY UPON SYSERR still writes to the standard error.

## Not done yet

* The Console driver shows no combining mark and no character past the Basic Multilingual Plane
  (a console cell holds one UTF-16 unit).
* Signals: SIGTSTP and SIGCONT (Ctrl+Z is a key while the screen is taken) are not handled, and Ctrl+C is a key from the first screen operation until the end, so a
  program that computes cannot be interrupted from the keyboard meanwhile.
* A plain DISPLAY's UTF-8 character split between two DISPLAY operands shows as U+FFFD.
* Escape followed by a character past ASCII is that character, not Alt with it; Escape followed by
  NUL or one of 0x1C to 0x1F makes no key; a bracketed paste whose end never comes keeps the decoder
  in the paste until the driver ends.
* X/Open's three-byte CRT STATUS form, Up and Down by the fields' places on the screen rather than
  their order, double clicks, and a program title.
