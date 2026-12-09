/* Operating-system services for Windows (os.h), through the Win32 API and
 * the C run time's process functions (exit, _wsystem, signal).  Paths and
 * the console's text are UTF-8 to coblib and UTF-16 to the system.  A
 * descriptor is an index into a table of handles: 0 to 2 are the standard
 * handles.  A console's input and output are read and written as UTF-16
 * (ReadConsoleW, WriteConsoleW), so text shows the same whatever the
 * console's code page; a file or a pipe takes the bytes as they are. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0600
#include "os.h"

#include <windows.h>

#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

enum {
    STANDARD_HANDLES = 3,
    /* A pipe with no bytes yet is looked at again after this long. */
    PIPE_LOOK_MS = 10,
    /* UTF-16 units converted at once, and the UTF-8 bytes they make at most. */
    UNITS = 1024,
    UTF8_PER_UNIT = 3,
    CONSOLE_RECORDS = 64
};

typedef struct file_slot {
    HANDLE handle;
    bool used;
    bool append;
} file_slot;

static file_slot *files;
static size_t file_count;

/* The handle of a descriptor, or INVALID_HANDLE_VALUE. */
static HANDLE handle_of(int fd)
{
    static const DWORD standard[STANDARD_HANDLES] = { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
    if (fd >= 0 && fd < STANDARD_HANDLES) {
        HANDLE handle = GetStdHandle(standard[fd]);
        return handle ? handle : INVALID_HANDLE_VALUE;
    }
    if (fd < STANDARD_HANDLES || (size_t)fd >= file_count || !files[fd].used)
        return INVALID_HANDLE_VALUE;
    return files[fd].handle;
}

static bool is_console(HANDLE handle)
{
    DWORD mode;
    return handle != INVALID_HANDLE_VALUE && GetConsoleMode(handle, &mode);
}

/* UTF-8 as a UTF-16 string the caller frees, or NULL. */
static wchar_t *wide(const char *utf8)
{
    int units = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (units <= 0)
        return NULL;
    wchar_t *text = malloc((size_t)units * sizeof *text);
    if (text && MultiByteToWideChar(CP_UTF8, 0, utf8, -1, text, units) != units) {
        free(text);
        return NULL;
    }
    return text;
}

int cob_os_open(const char *path, int flags)
{
    DWORD access = 0;
    if (flags & COB_OS_READ)
        access |= GENERIC_READ;
    if (flags & COB_OS_WRITE)
        access |= GENERIC_WRITE;
    DWORD disposition = OPEN_EXISTING;
    if ((flags & COB_OS_CREATE) && (flags & COB_OS_EXCLUSIVE))
        disposition = CREATE_NEW;
    else if ((flags & COB_OS_CREATE) && (flags & COB_OS_TRUNCATE))
        disposition = CREATE_ALWAYS;
    else if (flags & COB_OS_CREATE)
        disposition = OPEN_ALWAYS;
    else if (flags & COB_OS_TRUNCATE)
        disposition = TRUNCATE_EXISTING;
    size_t fd = STANDARD_HANDLES;
    while (fd < file_count && files[fd].used)
        fd++;
    if (fd >= INT32_MAX)
        return -1;
    if (fd >= file_count) {
        size_t count = file_count ? file_count * 2 : 16;
        file_slot *grown = realloc(files, count * sizeof *grown);
        if (!grown)
            return -1;
        memset(grown + file_count, 0, (count - file_count) * sizeof *grown);
        files = grown;
        file_count = count;
    }
    wchar_t *name = wide(path);
    if (!name)
        return -1;
    /* Shared for deletion too, as a POSIX file is: a file may be removed while it is open.  Without
     * FILE_FLAG_BACKUP_SEMANTICS a directory does not open. */
    HANDLE handle = CreateFileW(name, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, disposition,
                                FILE_ATTRIBUTE_NORMAL, NULL);
    free(name);
    if (handle == INVALID_HANDLE_VALUE)
        return -1;
    files[fd].handle = handle;
    files[fd].used = true;
    files[fd].append = (flags & COB_OS_APPEND) != 0;
    return (int)fd;
}

int cob_os_file_id(const char *path, uint64_t *device, uint64_t *inode)
{
    wchar_t *name = wide(path);
    if (!name)
        return -1;
    HANDLE handle = CreateFileW(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(name);
    if (handle == INVALID_HANDLE_VALUE)
        return -1;
    BY_HANDLE_FILE_INFORMATION information;
    bool ok = GetFileInformationByHandle(handle, &information);
    CloseHandle(handle);
    if (!ok)
        return -1;
    *device = information.dwVolumeSerialNumber;
    *inode = (uint64_t)information.nFileIndexHigh << 32 | information.nFileIndexLow;
    return 0;
}

/* The console's typed text, read as UTF-16 and given as UTF-8: what a read
 * could not take waits for the next, and so does a high surrogate whose
 * pair has not come. */
static struct {
    char bytes[UNITS * UTF8_PER_UNIT];
    size_t start;
    size_t length;
    wchar_t high;
} typed;

/* UTF-16 units (a high surrogate at the end kept for the next) appended to `typed` as UTF-8. */
static void take_units(const wchar_t *units, size_t count)
{
    wchar_t joined[UNITS + 1];
    size_t n = 0;
    if (typed.high)
        joined[n++] = typed.high;
    typed.high = 0;
    for (size_t i = 0; i < count; i++)
        joined[n++] = units[i];
    if (n && joined[n - 1] >= 0xD800 && joined[n - 1] <= 0xDBFF)
        typed.high = joined[--n];
    if (typed.start == typed.length)
        typed.start = typed.length = 0;
    int room = (int)(sizeof typed.bytes - typed.length);
    int made = n ? WideCharToMultiByte(CP_UTF8, 0, joined, (int)n, typed.bytes + typed.length, room, NULL, NULL) : 0;
    if (made > 0)
        typed.length += (size_t)made;
}

static size_t give_typed(void *buffer, size_t size)
{
    size_t count = typed.length - typed.start < size ? typed.length - typed.start : size;
    memcpy(buffer, typed.bytes + typed.start, count);
    typed.start += count;
    return count;
}

/* A line typed on the console (its own editing and echo); Ctrl+Z at the start of a line ends the input. */
static int64_t read_console_line(HANDLE handle, void *buffer, size_t size)
{
    /* A read that brings only the high half of a surrogate pair reads on for the low half. */
    while (typed.start == typed.length) {
        wchar_t units[UNITS / 2];
        DWORD got = 0;
        if (!ReadConsoleW(handle, units, sizeof units / sizeof units[0], &got, NULL))
            return -1;
        if (got == 0 || units[0] == 0x1A)
            return 0;
        take_units(units, got);
    }
    return (int64_t)give_typed(buffer, size);
}

int64_t cob_os_read(int fd, void *buffer, size_t size)
{
    HANDLE handle = handle_of(fd);
    if (handle == INVALID_HANDLE_VALUE)
        return -1;
    if (is_console(handle))
        return read_console_line(handle, buffer, size);
    DWORD got = 0;
    DWORD want = size > MAXDWORD ? MAXDWORD : (DWORD)size;
    if (!ReadFile(handle, buffer, want, &got, NULL))
        return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
    return got;
}

/* The bytes of a UTF-8 character begun at the end of a console's output and not ended yet, written with the rest. */
static struct {
    char bytes[4];
    size_t length;
} unfinished[STANDARD_HANDLES];

static size_t utf8_length(unsigned char lead)
{
    return lead < 0xC0 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
}

static bool write_console_units(HANDLE handle, const char *bytes, size_t length)
{
    while (length) {
        wchar_t units[UNITS];
        size_t take = length < UNITS ? length : UNITS;
        /* A piece ends on a character's boundary. */
        while (take < length && take > 0 && ((unsigned char)bytes[take] & 0xC0) == 0x80)
            take--;
        if (take == 0)
            take = length < UNITS ? length : UNITS;
        int count = MultiByteToWideChar(CP_UTF8, 0, bytes, (int)take, units, UNITS);
        for (int written = 0; written < count;) {
            DWORD put = 0;
            if (!WriteConsoleW(handle, units + written, (DWORD)(count - written), &put, NULL) || put == 0)
                return false;
            written += (int)put;
        }
        bytes += take;
        length -= take;
    }
    return true;
}

/* UTF-8 to a console: a character split across two writes is held until
 * its last byte comes (a byte that cannot continue it writes it as it is). */
static int64_t write_console(int fd, HANDLE handle, const char *data, size_t size)
{
    size_t slot = fd >= 0 && fd < STANDARD_HANDLES ? (size_t)fd : 0;
    char *held = unfinished[slot].bytes;
    size_t *held_length = &unfinished[slot].length;
    size_t done = 0;
    while (*held_length && done < size && ((unsigned char)data[done] & 0xC0) == 0x80 && *held_length < utf8_length((unsigned char)held[0]))
        held[(*held_length)++] = data[done++];
    if (*held_length && (*held_length == utf8_length((unsigned char)held[0]) || done < size)) {
        size_t length = *held_length;
        *held_length = 0;
        if (!write_console_units(handle, held, length))
            return -1;
    }
    if (*held_length)
        return (int64_t)size;
    size_t end = size;
    size_t back = 0;
    while (back < 3 && back < end - done && ((unsigned char)data[end - 1 - back] & 0xC0) == 0x80)
        back++;
    if (back < end - done) {
        unsigned char lead = (unsigned char)data[end - 1 - back];
        if (lead >= 0xC0 && utf8_length(lead) > back + 1) {
            memcpy(held, data + end - 1 - back, back + 1);
            *held_length = back + 1;
            end -= back + 1;
        }
    }
    if (!write_console_units(handle, data + done, end - done))
        return -1;
    return (int64_t)size;
}

int64_t cob_os_write(int fd, const void *buffer, size_t size)
{
    HANDLE handle = handle_of(fd);
    if (handle == INVALID_HANDLE_VALUE)
        return -1;
    if (fd < STANDARD_HANDLES && is_console(handle))
        return write_console(fd, handle, buffer, size);
    if (fd >= STANDARD_HANDLES && files[fd].append) {
        LARGE_INTEGER zero = { 0 };
        if (!SetFilePointerEx(handle, zero, NULL, FILE_END))
            return -1;
    }
    const char *data = buffer;
    size_t done = 0;
    while (done < size) {
        DWORD put = 0;
        DWORD want = size - done > MAXDWORD ? MAXDWORD : (DWORD)(size - done);
        if (!WriteFile(handle, data + done, want, &put, NULL) || put == 0) {
            DWORD error = GetLastError();
            return error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL || error == ERROR_FILE_TOO_LARGE ? COB_OS_FULL : -1;
        }
        done += put;
    }
    return (int64_t)done;
}

int64_t cob_os_seek(int fd, int64_t offset, int origin)
{
    static const DWORD origins[] = { [COB_OS_SEEK_SET] = FILE_BEGIN, [COB_OS_SEEK_CUR] = FILE_CURRENT, [COB_OS_SEEK_END] = FILE_END };
    HANDLE handle = handle_of(fd);
    LARGE_INTEGER distance;
    LARGE_INTEGER position;
    distance.QuadPart = offset;
    if (handle == INVALID_HANDLE_VALUE || !SetFilePointerEx(handle, distance, &position, origins[origin]))
        return -1;
    return position.QuadPart;
}

int cob_os_close(int fd)
{
    if (fd < STANDARD_HANDLES || (size_t)fd >= file_count || !files[fd].used)
        return -1;
    files[fd].used = false;
    return CloseHandle(files[fd].handle) ? 0 : -1;
}

int cob_os_remove(const char *path)
{
    wchar_t *name = wide(path);
    bool ok = name && DeleteFileW(name);
    free(name);
    return ok ? 0 : -1;
}

int cob_os_exists(const char *path)
{
    wchar_t *name = wide(path);
    bool found = name && GetFileAttributesW(name) != INVALID_FILE_ATTRIBUTES;
    free(name);
    return found;
}

int cob_os_system(const char *command)
{
    wchar_t *text = wide(command);
    int status = text ? _wsystem(text) : -1;
    free(text);
    return status;
}

void *cob_os_alloc(size_t size)
{
    return calloc(1, size);
}

void cob_os_free(void *memory)
{
    free(memory);
}

void cob_os_local_time(cob_os_time *now)
{
    SYSTEMTIME local;
    GetLocalTime(&local);
    now->year = local.wYear;
    now->month = local.wMonth;
    now->day = local.wDay;
    now->hour = local.wHour;
    now->minute = local.wMinute;
    now->second = local.wSecond;
    now->centisecond = local.wMilliseconds / 10;
}

_Noreturn void cob_os_exit(int status)
{
    exit(status);
}

/* The VT driver on a console that reads and writes xterm's sequences
 * (Windows 10 on): the input's and the output's modes saved, the input
 * made raw with keys as sequences, the output reading sequences. */
enum { SAVED_INPUT, SAVED_OUTPUT, VT_ERASE = 0x7F };

int cob_os_is_terminal(int fd)
{
    return is_console(handle_of(fd));
}

int cob_os_terminal_raw(int fd, cob_os_terminal_modes *saved, int *erase)
{
    HANDLE in = handle_of(fd);
    HANDLE out = handle_of(COB_OS_STDOUT);
    DWORD in_mode;
    DWORD out_mode;
    if (in == INVALID_HANDLE_VALUE || out == INVALID_HANDLE_VALUE || !GetConsoleMode(in, &in_mode) || !GetConsoleMode(out, &out_mode))
        return -1;
    saved->words[SAVED_INPUT] = in_mode;
    saved->words[SAVED_OUTPUT] = out_mode;
    if (!SetConsoleMode(in, ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_EXTENDED_FLAGS))
        return -1;
    if (!SetConsoleMode(out, out_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN)) {
        SetConsoleMode(in, in_mode | ENABLE_EXTENDED_FLAGS);
        return -1;
    }
    *erase = VT_ERASE;
    return 0;
}

int cob_os_terminal_restore(int fd, const cob_os_terminal_modes *saved)
{
    bool in = SetConsoleMode(handle_of(fd), (DWORD)saved->words[SAVED_INPUT] | ENABLE_EXTENDED_FLAGS);
    bool out = SetConsoleMode(handle_of(COB_OS_STDOUT), (DWORD)saved->words[SAVED_OUTPUT]);
    return in && out ? 0 : -1;
}

static bool window_size(HANDLE out, int32_t *rows, int32_t *columns)
{
    CONSOLE_SCREEN_BUFFER_INFO information;
    if (out == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(out, &information))
        return false;
    *rows = information.srWindow.Bottom - information.srWindow.Top + 1;
    *columns = information.srWindow.Right - information.srWindow.Left + 1;
    return *rows > 0 && *columns > 0;
}

int cob_os_terminal_size(int fd, int32_t *rows, int32_t *columns)
{
    return window_size(handle_of(fd), rows, columns) ? 0 : -1;
}

static DWORD wait_ms(int64_t deadline)
{
    int64_t left = deadline - cob_os_monotonic_ms();
    return left <= 0 ? 0 : left >= INFINITE ? INFINITE - 1 : (DWORD)left;
}

/* A raw console's keys (sequences, with ENABLE_VIRTUAL_TERMINAL_INPUT) as
 * UTF-8: the characters of the key presses among its input records. */
static int64_t read_console_keys(HANDLE handle, void *buffer, size_t size, int32_t milliseconds)
{
    int64_t deadline = milliseconds < 0 ? -1 : cob_os_monotonic_ms() + milliseconds;
    for (;;) {
        if (typed.start < typed.length)
            return (int64_t)give_typed(buffer, size);
        DWORD waiting = 0;
        if (!GetNumberOfConsoleInputEvents(handle, &waiting))
            return -1;
        if (!waiting) {
            if (deadline >= 0 && cob_os_monotonic_ms() >= deadline)
                return 0;
            if (WaitForSingleObject(handle, deadline < 0 ? INFINITE : wait_ms(deadline)) == WAIT_FAILED)
                return -1;
            continue;
        }
        INPUT_RECORD records[CONSOLE_RECORDS];
        DWORD got = 0;
        if (!ReadConsoleInputW(handle, records, CONSOLE_RECORDS, &got))
            return -1;
        wchar_t units[UNITS / 2];
        size_t count = 0;
        for (DWORD i = 0; i < got; i++) {
            const KEY_EVENT_RECORD *key = &records[i].Event.KeyEvent;
            if (records[i].EventType != KEY_EVENT || !key->bKeyDown || !key->uChar.UnicodeChar)
                continue;
            for (WORD n = 0; n < (key->wRepeatCount ? key->wRepeatCount : 1) && count < sizeof units / sizeof units[0]; n++)
                units[count++] = key->uChar.UnicodeChar;
        }
        take_units(units, count);
    }
}

/* A pipe looked at every PIPE_LOOK_MS until it holds bytes or the time is
 * over (a broken one has ended); a pipe the system cannot look into is
 * read, which waits for bytes. */
static bool pipe_ready(HANDLE handle, int64_t deadline, bool *ended)
{
    for (;;) {
        DWORD held = 0;
        if (!PeekNamedPipe(handle, NULL, 0, NULL, &held, NULL)) {
            *ended = GetLastError() == ERROR_BROKEN_PIPE;
            return true;
        }
        if (held)
            return true;
        if (deadline >= 0 && cob_os_monotonic_ms() >= deadline)
            return false;
        DWORD ms = deadline < 0 ? PIPE_LOOK_MS : wait_ms(deadline);
        Sleep(ms < PIPE_LOOK_MS ? ms : PIPE_LOOK_MS);
    }
}

int64_t cob_os_read_wait(int fd, void *buffer, size_t size, int32_t milliseconds)
{
    HANDLE handle = handle_of(fd);
    if (handle == INVALID_HANDLE_VALUE)
        return -1;
    if (is_console(handle))
        return read_console_keys(handle, buffer, size, milliseconds);
    if (GetFileType(handle) == FILE_TYPE_PIPE) {
        bool ended = false;
        if (!pipe_ready(handle, milliseconds < 0 ? -1 : cob_os_monotonic_ms() + milliseconds, &ended))
            return 0;
        if (ended)
            return -1;
    }
    DWORD got = 0;
    DWORD want = size > MAXDWORD ? MAXDWORD : (DWORD)size;
    if (!ReadFile(handle, buffer, want, &got, NULL) || got == 0)
        return -1;
    return got;
}

int64_t cob_os_monotonic_ms(void)
{
    return (int64_t)GetTickCount64();
}

/* The fatal signals: the C run time's (SIGINT, SIGTERM, SIGABRT, and
 * SIGSEGV, SIGFPE, SIGILL, which MinGW's run time raises for a fault the
 * program does not handle), each chained as os_posix.c chains them; and
 * the console's events that end the program (Ctrl+C while the console
 * processes it, Ctrl+Break, the window closed, the session ending), which
 * a thread of the system's reports, the system ending the program after. */
static void (*volatile fatal_handler)(void);
/* Whether the handler ran since it was installed. */
static volatile LONG fatal_ran;

static const int fatal_signals[] = { SIGINT, SIGTERM, SIGABRT, SIGSEGV, SIGFPE, SIGILL };
enum { FATAL_SIGNALS = sizeof fatal_signals / sizeof fatal_signals[0] };

static void (*previous[FATAL_SIGNALS])(int);
static volatile sig_atomic_t taken[FATAL_SIGNALS];
static bool console_events_taken;

/* The handler once, by whichever comes first. */
static void run_handler(void)
{
    void (*handler)(void) = fatal_handler;
    if (handler && InterlockedExchange(&fatal_ran, 1) == 0)
        handler();
}

/* The run time puts the default action back before it calls this; the action the signal had before is put back
 * and the signal raised again. */
static void on_fatal(int signal_number)
{
    run_handler();
    for (size_t i = 0; i < FATAL_SIGNALS; i++)
        if (fatal_signals[i] == signal_number && taken[i]) {
            signal(signal_number, previous[i]);
            taken[i] = 0;
        }
    raise(signal_number);
}

static BOOL WINAPI on_console_event(DWORD event)
{
    (void)event;
    run_handler();
    return FALSE;
}

void cob_os_on_fatal_signal(void (*handler)(void))
{
    fatal_handler = handler;
    InterlockedExchange(&fatal_ran, 0);
    if (handler && !console_events_taken)
        console_events_taken = SetConsoleCtrlHandler(on_console_event, TRUE);
    else if (!handler && console_events_taken) {
        SetConsoleCtrlHandler(on_console_event, FALSE);
        console_events_taken = false;
    }
    for (size_t i = 0; i < FATAL_SIGNALS; i++) {
        if (!handler) {
            if (taken[i])
                signal(fatal_signals[i], previous[i]);
            taken[i] = 0;
            continue;
        }
        if (taken[i])
            continue;
        void (*was)(int) = signal(fatal_signals[i], on_fatal);
        if (was == SIG_ERR)
            continue;
        if (was == SIG_IGN) {
            signal(fatal_signals[i], SIG_IGN);
            continue;
        }
        previous[i] = was;
        taken[i] = 1;
    }
}

/* The Console driver's console: the standard input and output's; what the
 * window showed and the cursor, saved when it is taken and put back when it
 * is given back, as a terminal's alternate screen would. */
static struct {
    bool taken;
    HANDLE in;
    HANDLE out;
    DWORD in_mode;
    DWORD out_mode;
    CONSOLE_CURSOR_INFO cursor;
    COORD cursor_at;
    COORD origin;
    CHAR_INFO *shown;
    COORD shown_size;
    CHAR_INFO *cells;
    size_t cells_capacity;
    wchar_t high;
} console;

static void console_close(void *context)
{
    (void)context;
    if (!console.taken)
        return;
    console.taken = false;
    /* Row by row, as save_window read them: a call takes a limited number of cells. */
    for (SHORT r = 0; console.shown && r < console.shown_size.Y; r++) {
        SHORT y = (SHORT)(console.origin.Y + r);
        SMALL_RECT region = { console.origin.X, y, (SHORT)(console.origin.X + console.shown_size.X - 1), y };
        WriteConsoleOutputW(console.out, console.shown, console.shown_size, (COORD){ 0, r }, &region);
    }
    SetConsoleMode(console.in, console.in_mode | ENABLE_EXTENDED_FLAGS);
    SetConsoleMode(console.out, console.out_mode);
    SetConsoleCursorInfo(console.out, &console.cursor);
    SetConsoleCursorPosition(console.out, console.cursor_at);
}

/* What the window shows, row by row (a call reads a limited number of cells). */
static void save_window(int32_t rows, int32_t columns)
{
    free(console.shown);
    console.shown = malloc((size_t)rows * (size_t)columns * sizeof *console.shown);
    if (!console.shown)
        return;
    console.shown_size = (COORD){ (SHORT)columns, (SHORT)rows };
    for (int32_t r = 0; r < rows; r++) {
        SHORT y = (SHORT)(console.origin.Y + r);
        SMALL_RECT region = { console.origin.X, y, (SHORT)(console.origin.X + columns - 1), y };
        if (!ReadConsoleOutputW(console.out, console.shown, console.shown_size, (COORD){ 0, (SHORT)r }, &region)) {
            free(console.shown);
            console.shown = NULL;
            return;
        }
    }
}

static int console_open(void *context)
{
    (void)context;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO information;
    if (in == NULL || in == INVALID_HANDLE_VALUE || out == NULL || out == INVALID_HANDLE_VALUE || !GetConsoleMode(in, &console.in_mode) ||
        !GetConsoleMode(out, &console.out_mode) || !GetConsoleCursorInfo(out, &console.cursor) ||
        !GetConsoleScreenBufferInfo(out, &information))
        return -1;
    console.in = in;
    console.out = out;
    console.cursor_at = information.dwCursorPosition;
    console.origin = (COORD){ information.srWindow.Left, information.srWindow.Top };
    console.high = 0;
    save_window(information.srWindow.Bottom - information.srWindow.Top + 1, information.srWindow.Right - information.srWindow.Left + 1);
    if (!SetConsoleMode(in, ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT | ENABLE_EXTENDED_FLAGS)) {
        free(console.shown);
        console.shown = NULL;
        return -1;
    }
    console.taken = true;
    return 0;
}

/* The window's size, also before the console is taken (ACCEPT FROM LINES before the screen opens). */
static int console_size(void *context, int32_t *rows, int32_t *columns)
{
    (void)context;
    HANDLE out = console.taken ? console.out : GetStdHandle(STD_OUTPUT_HANDLE);
    return out && window_size(out, rows, columns) ? 0 : -1;
}

/* An input record as an event (false: none): a key pressed, or the
 * character an Alt+keypad entry makes when Alt is let go, the halves of a
 * surrogate pair joined; the mouse in the cells from the origin; the
 * buffer's new size. */
static bool console_event(const INPUT_RECORD *record, cob_os_console_event *event)
{
    memset(event, 0, sizeof *event);
    switch (record->EventType) {
    case KEY_EVENT: {
        const KEY_EVENT_RECORD *key = &record->Event.KeyEvent;
        wchar_t unit = key->uChar.UnicodeChar;
        if (!key->bKeyDown && !(key->wVirtualKeyCode == VK_MENU && unit))
            return false;
        uint32_t ch = unit;
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            console.high = unit;
            return false;
        }
        if (unit >= 0xDC00 && unit <= 0xDFFF) {
            if (!console.high)
                return false;
            ch = 0x10000 + (((uint32_t)console.high - 0xD800) << 10) + ((uint32_t)unit - 0xDC00);
        }
        console.high = 0;
        event->kind = COB_OS_CONSOLE_KEY;
        event->virtual_key = key->bKeyDown ? key->wVirtualKeyCode : 0;
        event->ch = ch;
        event->repeat = key->wRepeatCount ? key->wRepeatCount : 1;
        event->state = key->bKeyDown ? key->dwControlKeyState : 0;
        return true;
    }
    case MOUSE_EVENT: {
        const MOUSE_EVENT_RECORD *mouse = &record->Event.MouseEvent;
        event->kind = COB_OS_CONSOLE_MOUSE;
        event->row = mouse->dwMousePosition.Y - console.origin.Y;
        event->column = mouse->dwMousePosition.X - console.origin.X;
        event->buttons = mouse->dwButtonState;
        event->flags = mouse->dwEventFlags;
        event->state = mouse->dwControlKeyState;
        return true;
    }
    case WINDOW_BUFFER_SIZE_EVENT:
        event->kind = COB_OS_CONSOLE_SIZE;
        return true;
    default:
        return false;
    }
}

static int64_t console_read(void *context, cob_os_console_event *events, size_t count, int32_t milliseconds)
{
    (void)context;
    int64_t deadline = milliseconds < 0 ? -1 : cob_os_monotonic_ms() + milliseconds;
    for (;;) {
        DWORD waiting = 0;
        if (!GetNumberOfConsoleInputEvents(console.in, &waiting))
            return -1;
        if (!waiting) {
            if (deadline >= 0 && cob_os_monotonic_ms() >= deadline)
                return 0;
            if (WaitForSingleObject(console.in, deadline < 0 ? INFINITE : wait_ms(deadline)) == WAIT_FAILED)
                return -1;
            continue;
        }
        INPUT_RECORD records[CONSOLE_RECORDS];
        DWORD want = count < CONSOLE_RECORDS ? (DWORD)count : CONSOLE_RECORDS;
        DWORD got = 0;
        if (!ReadConsoleInputW(console.in, records, want, &got))
            return -1;
        size_t made = 0;
        for (DWORD i = 0; i < got; i++)
            made += console_event(&records[i], &events[made]);
        if (made)
            return (int64_t)made;
    }
}

static void console_cells(void *context, int32_t row, int32_t column, const uint16_t *chars, const uint16_t *attrs, int32_t count)
{
    (void)context;
    if (!console.taken || count <= 0 || count > SHRT_MAX)
        return;
    if (console.cells_capacity < (size_t)count) {
        CHAR_INFO *cells = realloc(console.cells, (size_t)count * sizeof *cells);
        if (!cells)
            return;
        console.cells = cells;
        console.cells_capacity = (size_t)count;
    }
    for (int32_t i = 0; i < count; i++) {
        console.cells[i].Char.UnicodeChar = chars[i];
        console.cells[i].Attributes = attrs[i];
    }
    SHORT left = (SHORT)(console.origin.X + column);
    SHORT top = (SHORT)(console.origin.Y + row);
    SMALL_RECT region = { left, top, (SHORT)(left + count - 1), top };
    WriteConsoleOutputW(console.out, console.cells, (COORD){ (SHORT)count, 1 }, (COORD){ 0, 0 }, &region);
}

static void console_cursor(void *context, int32_t row, int32_t column, int32_t size)
{
    (void)context;
    if (!console.taken)
        return;
    CONSOLE_CURSOR_INFO information = { size > 0 ? (DWORD)size : console.cursor.dwSize, size > 0 };
    SetConsoleCursorInfo(console.out, &information);
    if (size > 0)
        SetConsoleCursorPosition(console.out, (COORD){ (SHORT)(console.origin.X + column), (SHORT)(console.origin.Y + row) });
}

static void console_bell(void *context)
{
    (void)context;
    DWORD put = 0;
    if (console.taken)
        WriteConsoleW(console.out, L"\a", 1, &put, NULL);
}

static const cob_os_console windows_console = {
    console_open, console_close, console_size, console_read, console_cells, console_cursor, console_bell, NULL,
};

const cob_os_console *cob_os_console_device(void)
{
    return &windows_console;
}
