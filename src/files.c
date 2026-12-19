/* Wire: FILE_BEGIN [count u32][total u64] (0.8: [batch id u32] after it), then per item FILE [is_dir u8][size u64]
 * [relative path, UTF-8] followed by FILE_DATA chunks for a file's bytes, then FILE_END. Items arrive parents first.
 * The receiver writes into Desktop\Nexus Received\<date time>\ and puts the top-level items on
 * the clipboard, so Ctrl+V in Explorer copies them where wanted.
 *
 * 0.8, between two 0.8 PCs: either end can send FILE_CANCEL. A batch cut off by a dropped link waits on
 * both ends; once the files connection is back the sender asks FILE_RESUME [id] and the receiver answers
 * FILE_RESUME_AT [id u32][state u8][offset u64][relative path, UTF-8]: carry on after that item (state 1; no path:
 * from the first), or inside it from offset (state 2). State 0: the receiver lost the batch, start it again.
 * Items are found again by path, so a file that was locked the first time and is not now changes nothing.
 * There is no checksum: every frame of the link is authenticated (Poly1305), so a byte that changed on the
 * way would end the link instead of reaching the disk. */

#include "link.h" /* winsock2.h before windows.h */
#include <shellapi.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "files.h"

#define CHUNK 32768
#define RESUME_WAIT_S 120 /* how long a sender waits for the link to come back */
enum { AT_LOST, AT_AFTER, AT_INSIDE };

static HWND ui;
static BOOL (*link_out)(int to, const unsigned char *, int);
static BOOL (*own_channel)(int to);

static void note(const wchar_t *fmt, ...)
{
    wchar_t *s = malloc(256 * sizeof(wchar_t));
    va_list a;
    va_start(a, fmt);
    _vsnwprintf(s, 256, fmt, a);
    va_end(a);
    s[255] = 0;
    if (!PostMessageW(ui, WM_FILES_NOTE, 0, (LPARAM)s)) free(s);
}

static void size_text(wchar_t out[32], LONGLONG b)
{
    if (b < 1024 * 1024) _snwprintf(out, 32, L"%d KB", (int)((b + 1023) / 1024));
    else if (b < 1024LL * 1048576) _snwprintf(out, 32, L"%d.%d MB", (int)(b / 1048576), (int)(b % 1048576 * 10 / 1048576));
    else _snwprintf(out, 32, L"%d.%d GB", (int)(b >> 30), (int)((b & ((1LL << 30) - 1)) * 10 >> 30));
    out[31] = 0;
}

static void put32(unsigned char *o, DWORD v)
{
    for (int i = 0; i < 4; i++) o[i] = (unsigned char)(v >> (8 * i));
}

static void put64(unsigned char *o, LONGLONG v)
{
    for (int i = 0; i < 8; i++) o[i] = (unsigned char)(v >> (8 * i));
}

static DWORD get32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (DWORD)p[3] << 24; }

static LONGLONG get64(const unsigned char *p)
{
    LONGLONG v = 0;
    for (int i = 7; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

static volatile LONG tx_pct = -1, rx_pct = -1; /* the progress bar's, -1 while idle */

int files_progress(void) { return tx_pct >= 0 ? tx_pct : rx_pct; }

/* ---- sending ---- */

typedef struct {
    wchar_t **paths;
    int n;
    wchar_t peer[64];
    int to, count;
    LONGLONG total, sent;
    int last_pct;
    BOOL ok, v8;
    DWORD id;
    BOOL seeking;        /* resuming: items are passed over until the one named in at */
    int state;           /* AT_AFTER or AT_INSIDE that one */
    wchar_t at[MAX_PATH];
    LONGLONG offset;
} Batch;

static volatile LONG sending;
/* What the receiver says, read by the sending thread. cancel: 1 here, 2 by the other PC. */
static struct {
    volatile LONG cancel, answered;
    HANDLE answer;
    DWORD id;
    int state;
    wchar_t at[MAX_PATH];
    LONGLONG offset;
} tx;

/* Visits path and, for a folder, everything under it, parents first. rel starts at rel_from. */
typedef void (*Visit)(Batch *, const wchar_t *path, int rel_from, BOOL dir, LONGLONG size);

static void walk(Batch *b, const wchar_t *path, int rel_from, Visit visit)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!b->ok || !GetFileAttributesExW(path, GetFileExInfoStandard, &a)) return;
    BOOL dir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    visit(b, path, rel_from, dir, (LONGLONG)a.nFileSizeHigh << 32 | a.nFileSizeLow);
    if (!dir || (a.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return; /* never follow junctions */
    wchar_t pattern[MAX_PATH];
    if (_snwprintf(pattern, MAX_PATH, L"%ls\\*", path) < 0) return;
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW(pattern, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
        wchar_t child[MAX_PATH];
        if (_snwprintf(child, MAX_PATH, L"%ls\\%ls", path, f.cFileName) > 0) walk(b, child, rel_from, visit);
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

static void count(Batch *b, const wchar_t *path, int rel_from, BOOL dir, LONGLONG size)
{
    (void)path, (void)rel_from;
    b->count++;
    if (!dir) b->total += size;
}

static void send_item(Batch *b, const wchar_t *path, int rel_from, BOOL dir, LONGLONG size)
{
    static unsigned char m[1 + CHUNK]; /* the one sending thread at a time */
    BOOL header = TRUE;
    if (b->seeking) { /* already over there, up to the item the receiver named */
        BOOL named = !lstrcmpiW(path + rel_from, b->at);
        if (named) b->seeking = FALSE;
        if (!named || b->state == AT_AFTER) {
            if (!dir) b->sent += size;
            return;
        }
        header = FALSE;
    }
    HANDLE f = INVALID_HANDLE_VALUE;
    if (!dir && (f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0,
                                 NULL)) == INVALID_HANDLE_VALUE) {
        if (!header) b->ok = FALSE; /* the receiver waits for this one's bytes */
        return;                     /* locked or gone: skipped */
    }
    LONGLONG left = dir ? 0 : size;
    if (!header) {
        LARGE_INTEGER at;
        at.QuadPart = b->offset;
        if (b->offset > size || !SetFilePointerEx(f, at, NULL, FILE_BEGIN)) b->ok = FALSE;
        left -= b->offset, b->sent += b->offset;
    } else {
        m[0] = MSG_FILE;
        m[1] = (unsigned char)dir;
        put64(m + 2, dir ? 0 : size);
        int n = WideCharToMultiByte(CP_UTF8, 0, path + rel_from, -1, (char *)m + 10, 1024, NULL, NULL);
        b->ok = n > 1 && link_out(b->to, m, 10 + n - 1);
    }
    while (b->ok && left > 0) {
        DWORD got = 0;
        if (tx.cancel) {
            b->ok = FALSE;
            break;
        }
        if (!ReadFile(f, m + 1, (DWORD)(left < CHUNK ? left : CHUNK), &got, NULL) || !got) {
            b->ok = FALSE; /* the file shrank or failed: the receiver keeps what came */
            break;
        }
        m[0] = MSG_FILE_DATA;
        b->ok = link_out(b->to, m, 1 + (int)got);
        left -= got, b->sent += got;
        int pct = b->total ? (int)(b->sent * 100 / b->total) : 100;
        InterlockedExchange(&tx_pct, pct);
        if (pct / 10 != b->last_pct / 10) note(L"Sending to %ls\x2026 %d%%", b->peer, pct), b->last_pct = pct;
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}

/* Sends the batch from where the receiver has it (all of it on the first go). */
static void send_batch(Batch *b)
{
    unsigned char begin[17] = {MSG_FILE_BEGIN};
    put32(begin + 1, (DWORD)b->count);
    put64(begin + 5, b->total);
    put32(begin + 13, b->id);
    b->ok = TRUE, b->sent = 0;
    if (!b->seeking) b->ok = link_out(b->to, begin, b->v8 ? 17 : 13);
    for (int i = 0; i < b->n && b->ok; i++) {
        const wchar_t *slash = wcsrchr(b->paths[i], L'\\');
        walk(b, b->paths[i], slash ? (int)(slash - b->paths[i]) + 1 : 0, send_item);
    }
    if (b->ok && b->seeking) b->seeking = FALSE, b->ok = FALSE; /* that item is gone here: next time, all of it */
    unsigned char end = MSG_FILE_END;
    if (b->ok && !tx.cancel) b->ok = link_out(b->to, &end, 1);
}

/* After a dropped link: asks the receiver, once the files connection is back, where to carry on. */
static BOOL resume_point(Batch *b)
{
    unsigned char ask[5] = {MSG_FILE_RESUME};
    put32(ask + 1, b->id);
    for (int s = 0; s < RESUME_WAIT_S && !tx.cancel; s++) {
        WaitForSingleObject(tx.answer, 1000); /* cancel wakes it */
        if (tx.cancel || !own_channel(b->to)) continue;
        InterlockedExchange(&tx.answered, 0);
        ResetEvent(tx.answer);
        if (!link_out(b->to, ask, 5)) continue;
        for (int w = 0; w < 20 && !tx.answered && !tx.cancel; w++) WaitForSingleObject(tx.answer, 500);
        if (!tx.answered || tx.id != b->id) continue;
        b->seeking = tx.state != AT_LOST && (tx.state == AT_INSIDE || tx.at[0]); /* else all of it, or from the start */
        b->state = tx.state, b->offset = tx.offset;
        lstrcpynW(b->at, tx.at, MAX_PATH);
        if (tx.state == AT_AFTER && !tx.at[0]) b->seeking = FALSE, b->state = AT_LOST; /* nothing arrived */
        return TRUE;
    }
    return FALSE;
}

static DWORD WINAPI send_thread(void *p)
{
    Batch *b = p;
    b->ok = TRUE;
    for (int i = 0; i < b->n; i++) walk(b, b->paths[i], 0, count);
    wchar_t size[32];
    size_text(size, b->total);
    note(L"Sending %d item%ls (%ls) to %ls\x2026", b->count, b->count == 1 ? L"" : L"s", size, b->peer);
    InterlockedExchange(&tx_pct, 0);
    send_batch(b);
    while (!b->ok && b->v8 && !tx.cancel) { /* the link dropped: wait for it, then carry on */
        note(L"The link to %ls dropped at %d%%. The copy carries on when it is back.", b->peer,
             b->total ? (int)(b->sent * 100 / b->total) : 0);
        if (!resume_point(b)) break;
        note(L"Carrying on with the copy to %ls\x2026", b->peer);
        send_batch(b);
    }
    unsigned char cancel = MSG_FILE_CANCEL;
    if (tx.cancel == 1) link_out(b->to, &cancel, 1), note(L"Copy to %ls cancelled. It keeps what arrived.", b->peer);
    else if (tx.cancel == 2) note(L"%ls cancelled the copy.", b->peer);
    else if (b->ok) note(L"Sent %d item%ls (%ls) to %ls.", b->count, b->count == 1 ? L"" : L"s", size, b->peer);
    else note(L"Sending to %ls stopped part way; copy the files again to retry.", b->peer);
    for (int i = 0; i < b->n; i++) free(b->paths[i]);
    free(b->paths);
    free(b);
    InterlockedExchange(&tx_pct, -1);
    InterlockedExchange(&sending, 0);
    return 0;
}

BOOL files_send(HDROP drop, const wchar_t *peer, int to, BOOL v8)
{
    if (InterlockedCompareExchange(&sending, 1, 0)) return FALSE;
    Batch *b = calloc(1, sizeof *b);
    b->n = (int)DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    b->paths = calloc(b->n ? b->n : 1, sizeof *b->paths);
    for (int i = 0; i < b->n; i++) {
        b->paths[i] = malloc(MAX_PATH * sizeof(wchar_t));
        DragQueryFileW(drop, i, b->paths[i], MAX_PATH);
    }
    lstrcpynW(b->peer, peer, 64);
    b->to = to;
    b->v8 = v8;
    b->id = (GetTickCount() ^ GetCurrentThreadId() << 16) | 1; /* any nonzero number this receiver has not just seen */
    b->last_pct = -10;
    InterlockedExchange(&tx.cancel, 0);
    ResetEvent(tx.answer);
    HANDLE t = CreateThread(NULL, 0, send_thread, b, 0, NULL);
    if (t) CloseHandle(t);
    else InterlockedExchange(&sending, 0); /* ponytail: the batch leaks if no thread could start */
    return t != NULL;
}

/* ---- receiving (network threads; the UI thread cancels) ---- */

static CRITICAL_SECTION rx_cs;
static struct {
    BOOL active, paused; /* paused: the link dropped mid-way and the sender (0.8) will ask to resume */
    int pc;              /* the sender */
    DWORD id;            /* 0 from a sender before 0.8: nothing to resume */
    wchar_t dir[MAX_PATH], path[MAX_PATH]; /* path: the last item's, file or folder */
    HANDLE file;
    LONGLONG left, size, total, got;
    int count, last_pct;
    wchar_t *tops; /* top-level paths, NUL-separated */
    int tops_len;
} rx;

/* A relative path we are willing to create: plain names only, nothing absolute, no "..". */
static BOOL safe_relative(const wchar_t *p)
{
    const wchar_t *seg = p;
    if (!*p) return FALSE;
    for (const wchar_t *c = p;; c++) {
        if (*c == L'\\' || !*c) {
            int n = (int)(c - seg);
            if (!n || (n == 1 && seg[0] == L'.') || (n == 2 && seg[0] == L'.' && seg[1] == L'.')) return FALSE;
            if (!*c) return TRUE;
            seg = c + 1;
        } else if (*c < 32 || wcschr(L"/:*?\"<>|", *c)) {
            return FALSE;
        }
    }
}

static void close_file(void)
{
    if (rx.file != INVALID_HANDLE_VALUE) CloseHandle(rx.file);
    rx.file = INVALID_HANDLE_VALUE;
}

/* The batch ends here, what arrived stays. why: a note with %ls for the folder. */
static void drop(const wchar_t *why)
{
    if (!rx.active) return;
    close_file();
    free(rx.tops);
    rx.tops = NULL;
    rx.active = rx.paused = FALSE;
    InterlockedExchange(&rx_pct, -1);
    if (RemoveDirectoryW(rx.dir)) note(L"A transfer was refused or stopped before anything arrived."); /* empty */
    else note(why, rx.dir);
}

void files_abort(void)
{
    EnterCriticalSection(&rx_cs);
    if (rx.active && !rx.paused && rx.id) { /* a 0.8 sender asks to carry on once the link is back */
        close_file();
        rx.paused = TRUE;
        note(L"The link dropped at %d%%. The copy carries on when it is back.", rx.last_pct < 0 ? 0 : rx.last_pct);
    } else if (!rx.paused) {
        drop(L"The transfer stopped part way. What arrived is in %ls.");
    }
    LeaveCriticalSection(&rx_cs);
}

static void begin(int pc, const unsigned char *m, int len)
{
    if (len != 13 && len != 17) return;
    drop(L"A new copy replaced one that stopped part way. What arrived of that one is in %ls.");
    rx.count = (int)get32(m + 1);
    rx.total = get64(m + 5);
    rx.id = len == 17 ? get32(m + 13) : 0;
    rx.pc = pc;
    if (rx.total < 0) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t desk[MAX_PATH], size[32], room[32];
    if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk) != S_OK) return;
    ULARGE_INTEGER free_bytes;
    /* No size limit, only the disk's: a copy that cannot fit is refused before it fills the disk. */
    if (GetDiskFreeSpaceExW(desk, &free_bytes, NULL, NULL) && (ULONGLONG)rx.total > free_bytes.QuadPart) {
        unsigned char cancel = MSG_FILE_CANCEL; /* a 0.8 sender stops; an older one sends what this PC drops */
        size_text(size, rx.total);
        size_text(room, (LONGLONG)free_bytes.QuadPart);
        note(L"The copied files are %ls and this PC's disk has %ls free, so they were not received.", size, room);
        link_out(pc, &cancel, 1);
        return;
    }
    _snwprintf(rx.dir, MAX_PATH, L"%ls\\Nexus Received", desk);
    CreateDirectoryW(rx.dir, NULL);
    _snwprintf(rx.dir, MAX_PATH, L"%ls\\Nexus Received\\%04d-%02d-%02d %02d-%02d-%02d", desk, t.wYear, t.wMonth,
               t.wDay, t.wHour, t.wMinute, t.wSecond);
    rx.dir[MAX_PATH - 1] = 0;
    for (int i = 2; !CreateDirectoryW(rx.dir, NULL); i++) { /* two batches within one second */
        if (GetLastError() != ERROR_ALREADY_EXISTS || i > 9) return;
        size_t n = wcslen(rx.dir);
        if (i > 2) n -= 2;
        _snwprintf(rx.dir + n, MAX_PATH - n, L" %d", i);
    }
    rx.active = TRUE;
    rx.paused = FALSE;
    rx.file = INVALID_HANDLE_VALUE;
    rx.left = rx.got = 0;
    rx.path[0] = 0;
    rx.last_pct = -10;
    rx.tops = calloc(1, sizeof(wchar_t));
    rx.tops_len = 0;
    InterlockedExchange(&rx_pct, 0);
    size_text(size, rx.total);
    note(L"Receiving %d item%ls (%ls)\x2026", rx.count, rx.count == 1 ? L"" : L"s", size);
}

static void item(const unsigned char *m, int len)
{
    wchar_t rel[MAX_PATH], path[MAX_PATH];
    if (len < 11 || rx.left) return drop(L"The transfer stopped part way. What arrived is in %ls."); /* a new item early */
    close_file();
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)m + 10, len - 10, rel, MAX_PATH - 1);
    if (n <= 0) return drop(L"The transfer stopped part way. What arrived is in %ls.");
    rel[n] = 0;
    LONGLONG size = get64(m + 2);
    if (!safe_relative(rel) || size < 0 || rx.got + size > rx.total ||
        _snwprintf(path, MAX_PATH, L"%ls\\%ls", rx.dir, rel) < 0 || wcslen(rx.dir) + 1 + n >= MAX_PATH - 1)
        return drop(L"The transfer stopped part way. What arrived is in %ls.");
    lstrcpynW(rx.path, path, MAX_PATH);
    if (!wcschr(rel, L'\\')) { /* top level: goes on the clipboard */
        wchar_t *t = realloc(rx.tops, (rx.tops_len + wcslen(path) + 2) * sizeof(wchar_t));
        if (!t) return drop(L"The transfer stopped part way. What arrived is in %ls.");
        rx.tops = t;
        wcscpy(rx.tops + rx.tops_len, path);
        rx.tops_len += (int)wcslen(path) + 1;
        rx.tops[rx.tops_len] = 0;
    }
    if (m[1]) {
        CreateDirectoryW(path, NULL);
        return;
    }
    rx.file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (rx.file == INVALID_HANDLE_VALUE) return drop(L"The transfer stopped part way. What arrived is in %ls.");
    rx.left = rx.size = size;
    if (!size) close_file();
}

static void data(const unsigned char *m, int len)
{
    DWORD wrote;
    if (rx.file == INVALID_HANDLE_VALUE || len - 1 > rx.left)
        return drop(L"The transfer stopped part way. What arrived is in %ls.");
    if (!WriteFile(rx.file, m + 1, len - 1, &wrote, NULL) || wrote != (DWORD)(len - 1)) {
        unsigned char cancel = MSG_FILE_CANCEL;
        link_out(rx.pc, &cancel, 1);
        return drop(L"Writing a received file failed. Is the disk full? What arrived is in %ls.");
    }
    rx.left -= len - 1, rx.got += len - 1;
    if (!rx.left) close_file();
    int pct = rx.total ? (int)(rx.got * 100 / rx.total) : 100;
    InterlockedExchange(&rx_pct, pct);
    if (pct / 10 != rx.last_pct / 10) note(L"Receiving\x2026 %d%%", pct), rx.last_pct = pct;
}

static void end(void)
{
    close_file();
    rx.active = rx.paused = FALSE;
    InterlockedExchange(&rx_pct, -1);
    if (rx.tops_len && PostMessageW(ui, WM_FILES_DONE, 0, (LPARAM)rx.tops)) rx.tops = NULL;
    free(rx.tops);
    rx.tops = NULL;
    note(L"Received %d item%ls into %ls. They are on the clipboard: paste them with Ctrl+V.", rx.count,
         rx.count == 1 ? L"" : L"s", rx.dir);
}

/* The sender is back after a dropped link and asks where to carry on. */
static void resume(int pc, const unsigned char *m, int len)
{
    unsigned char at[14 + 3 * MAX_PATH] = {MSG_FILE_RESUME_AT};
    int state = AT_LOST, n = 0;
    LONGLONG offset = 0;
    if (len != 5) return;
    if (rx.active && rx.paused && rx.id == get32(m + 1)) {
        state = AT_AFTER;
        if (rx.left > 0) { /* stopped inside a file: its bytes carry on where the disk has them */
            LARGE_INTEGER to;
            to.QuadPart = offset = rx.size - rx.left;
            rx.file = CreateFileW(rx.path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            state = rx.file != INVALID_HANDLE_VALUE && SetFilePointerEx(rx.file, to, NULL, FILE_BEGIN) &&
                    SetEndOfFile(rx.file) ? AT_INSIDE : AT_LOST;
        }
        if (state == AT_LOST) drop(L"The copy could not carry on, so it starts again. What arrived of it is in %ls.");
        else rx.paused = FALSE, rx.pc = pc, note(L"Carrying on with the copy\x2026");
        if (state != AT_LOST && rx.path[0]) /* its path as the sender knows it: after the batch's folder */
            n = WideCharToMultiByte(CP_UTF8, 0, rx.path + wcslen(rx.dir) + 1, -1, (char *)at + 14, 3 * MAX_PATH, NULL, NULL) - 1;
    }
    memcpy(at + 1, m + 1, 4);
    at[5] = (unsigned char)state;
    put64(at + 6, offset);
    link_out(pc, at, 14 + max(0, n));
}

void files_receive(int pc, const unsigned char *m, int len)
{
    if (m[0] == MSG_FILE_RESUME_AT && len >= 14 && m[5] <= AT_INSIDE) { /* to the sender */
        int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)m + 14, len - 14, tx.at, MAX_PATH - 1);
        tx.at[max(0, n)] = 0;
        tx.id = get32(m + 1), tx.state = m[5], tx.offset = get64(m + 6);
        InterlockedExchange(&tx.answered, 1);
        SetEvent(tx.answer);
        return;
    }
    EnterCriticalSection(&rx_cs);
    if (m[0] == MSG_FILE_CANCEL && len == 1) {
        if (sending) InterlockedCompareExchange(&tx.cancel, 2, 0), SetEvent(tx.answer);
        if (rx.active && rx.pc == pc) drop(L"The other PC cancelled the copy. What arrived is in %ls.");
    } else if (m[0] == MSG_FILE_BEGIN) begin(pc, m, len);
    else if (m[0] == MSG_FILE_RESUME) resume(pc, m, len);
    else if (!rx.active || rx.paused) ; /* the rest of a batch that was refused, cancelled or cut off */
    else if (m[0] == MSG_FILE) item(m, len);
    else if (m[0] == MSG_FILE_DATA) data(m, len);
    else if (m[0] == MSG_FILE_END && len == 1) end();
    LeaveCriticalSection(&rx_cs);
}

void files_cancel(void)
{
    if (sending) InterlockedCompareExchange(&tx.cancel, 1, 0), SetEvent(tx.answer);
    EnterCriticalSection(&rx_cs);
    if (rx.active) {
        unsigned char cancel = MSG_FILE_CANCEL;
        link_out(rx.pc, &cancel, 1); /* a sender before 0.8 does not know it and sends the rest, dropped here */
        drop(L"Copy cancelled. What arrived is in %ls.");
    }
    LeaveCriticalSection(&rx_cs);
}

void files_init(HWND w, BOOL (*send)(int, const unsigned char *, int), BOOL (*channel)(int))
{
    ui = w;
    link_out = send;
    own_channel = channel;
    rx.file = INVALID_HANDLE_VALUE;
    InitializeCriticalSection(&rx_cs);
    tx.answer = CreateEventW(NULL, TRUE, FALSE, NULL);
}
