/* Releases are GitHub releases tagged vX.Y.Z with Nexus-Setup-X.Y.Z.exe attached. The main PC reads
 * the latest one over HTTPS (WinHTTP), downloads its installer into %TEMP%\ProtagonistLabs\Nexus, keeps it
 * only when its size and SHA-256 are what GitHub published (checked again before every use), so a controlled
 * PC with an older Nexus can be sent the same file when the user says so: UPDATE_BEGIN [size u32][version], UPDATE_DATA chunks, UPDATE_END. The controlled PC only
 * runs a newer version, and only a complete file that starts like a Windows program. */

#include "link.h" /* winsock2.h before windows.h */
#include <winhttp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "log.h"
#include "update.h"
#include "version.h"

#define WIDEN2(s) L##s
#define WIDEN(s) WIDEN2(s)
#ifdef UPDATE_TEST /* tests/feed_test.c: a fake feed on 127.0.0.1 */
static wchar_t LATEST[128];
static char ASSETS[128];
#define SCHEME INTERNET_SCHEME_HTTP
#define SECURE 0
#else
#define LATEST L"https://api.github.com/repos/limburatorul/nexus/releases/latest"
#define ASSETS "https://github.com/limburatorul/nexus/releases/download/"
#define SCHEME INTERNET_SCHEME_HTTPS
#define SECURE WINHTTP_FLAG_SECURE
#endif
#ifndef CALG_SHA_256 /* XP SP3 has it, its headers do not */
#define CALG_SHA_256 0x800c
#endif
#define MAX_INSTALLER (20 * 1024 * 1024)
#define CHUNK 32768

static HWND ui;

int version_cmp(const char *a, const char *b)
{
    for (int i = 0; i < 3; i++) {
        char *ea, *eb;
        long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
        if (x != y) return x < y ? -1 : 1;
        a = *ea == '.' ? ea + 1 : ea;
        b = *eb == '.' ? eb + 1 : eb;
    }
    return 0;
}

static BOOL valid_version(const char *v)
{
    int dots = 0, n = 0;
    for (; v[n]; n++)
        if (v[n] == '.') dots++;
        else if (v[n] < '0' || v[n] > '9') return FALSE;
    return dots == 2 && n >= 5 && n <= 15;
}

/* %TEMP%\ProtagonistLabs\Nexus, not the data folder, which Backup Labs backs up. */
static BOOL folder(wchar_t dir[MAX_PATH], BOOL create)
{
    DWORD n = GetTempPathW(MAX_PATH, dir);
    if (!n || n > MAX_PATH - 80) return FALSE;
    wcscat(dir, L"ProtagonistLabs");
    if (create) CreateDirectoryW(dir, NULL);
    wcscat(dir, L"\\Nexus");
    if (create) CreateDirectoryW(dir, NULL);
    return TRUE;
}

static BOOL installer_path(const char *version, wchar_t path[MAX_PATH], BOOL create)
{
    wchar_t dir[MAX_PATH];
    if (!valid_version(version) || !folder(dir, create)) return FALSE;
    _snwprintf(path, MAX_PATH, L"%ls\\Nexus-Setup-%hs.exe", dir, version);
    path[MAX_PATH - 1] = 0;
    return TRUE;
}

/* The setups in dir, all but keep. */
static void clean(const wchar_t *dir, const wchar_t *keep)
{
    wchar_t path[MAX_PATH];
    WIN32_FIND_DATAW d;
    _snwprintf(path, MAX_PATH, L"%ls\\Nexus-Setup-*", dir);
    path[MAX_PATH - 1] = 0;
    HANDLE f = FindFirstFileW(path, &d);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        _snwprintf(path, MAX_PATH, L"%ls\\%ls", dir, d.cFileName);
        path[MAX_PATH - 1] = 0;
        if (!keep || lstrcmpiW(path, keep)) DeleteFileW(path); /* one still running stays until the next time */
    } while (FindNextFileW(f, &d));
    FindClose(f);
}

/* Whether the open file has this size and SHA-256 (hex). CryptoAPI, as XP has no other. */
static BOOL matches(HANDLE f, DWORD size, const char *sha)
{
    static const char digits[] = "0123456789abcdef";
    HCRYPTPROV p;
    HCRYPTHASH hash = 0;
    BYTE buf[CHUNK], out[32];
    char hex[65];
    DWORD got, n = sizeof out;
    if (GetFileSize(f, NULL) != size || !CryptAcquireContextW(&p, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
        return FALSE;
    BOOL ok = CryptCreateHash(p, CALG_SHA_256, 0, 0, &hash);
    while (ok && (ok = ReadFile(f, buf, sizeof buf, &got, NULL)) && got) ok = CryptHashData(hash, buf, got, 0);
    ok = ok && CryptGetHashParam(hash, HP_HASHVAL, out, &n, 0) && n == sizeof out;
    if (hash) CryptDestroyHash(hash);
    CryptReleaseContext(p, 0);
    for (int i = 0; i < 32; i++) hex[2 * i] = digits[out[i] >> 4], hex[2 * i + 1] = digits[out[i] & 15];
    hex[64] = 0;
    return ok && !lstrcmpiA(hex, sha);
}

/* The file, open for reading with no one else able to write, if it is the published one; else deleted. */
static HANDLE verified(const wchar_t *path, DWORD size, const char *sha)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return f;
    if (matches(f, size, sha)) {
        SetFilePointer(f, 0, NULL, FILE_BEGIN);
        return f;
    }
    CloseHandle(f);
    DeleteFileW(path);
    log_line("update: a downloaded setup did not match its published checksum; deleted");
    return INVALID_HANDLE_VALUE;
}

HANDLE update_open(const Installer *i, wchar_t path[MAX_PATH])
{
    if (!installer_path(i->version, path, FALSE)) return INVALID_HANDLE_VALUE;
    return verified(path, i->size, i->sha);
}

/* ---- GitHub ---- */

/* The body of an HTTPS GET, at most max bytes, NUL-terminated; NULL on any failure. */
static char *https_get(const wchar_t *url, DWORD max, DWORD *len)
{
    wchar_t host[256], path[2048];
    URL_COMPONENTS u;
    memset(&u, 0, sizeof u);
    u.dwStructSize = sizeof u;
    u.lpszHostName = host, u.dwHostNameLength = 256;
    u.lpszUrlPath = path, u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url, 0, 0, &u) || u.nScheme != SCHEME) return NULL;
    HINTERNET s = WinHttpOpen(L"Nexus/" WIDEN(NEXUS_VERSION), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return NULL;
    DWORD tls12 = 0x800; /* WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2: GitHub's minimum; Windows 7 needs KB3140245 */
    WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls12, sizeof tls12);
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         SECURE)
                    : NULL;
    char *body = NULL;
    DWORD status = 0, size = sizeof status, n = 0, got = 0;
    BOOL ok = r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json", (DWORD)-1, NULL, 0, 0, 0) &&
              WinHttpReceiveResponse(r, NULL) &&
              WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size,
                                  NULL) &&
              status == 200 && (body = malloc(max + 1));
    while (ok && (ok = WinHttpReadData(r, body + n, max - n, &got)) && got)
        if ((n += got) == max) ok = FALSE; /* bigger than anything we expect */
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    if (!ok) {
        free(body);
        return NULL;
    }
    body[n] = 0;
    *len = n;
    return body;
}

/* The string value after "key": at or after from, without escapes (none of ours have any). */
static const char *json_string(const char *from, const char *key, char *out, int cap)
{
    const char *k = strstr(from, key), *p;
    if (!k) return NULL;
    for (p = k + strlen(key); *p == ' ' || *p == ':' || *p == '\n' || *p == '\r' || *p == '\t'; p++) {}
    if (*p != '"') return NULL;
    int i = 0;
    for (p++; *p && *p != '"' && *p != '\\' && i < cap - 1; p++) out[i++] = *p;
    out[i] = 0;
    return *p == '"' ? p : NULL;
}

/* The first line of the release notes that says something, without its Markdown. */
static void release_line(const char *json, wchar_t *out, int cap)
{
    const char *p = strstr(json, "\"body\"");
    lstrcpynW(out, L"A new version of Nexus is out.", cap);
    if (!p) return;
    for (p += 6; *p == ' ' || *p == ':'; p++) {}
    if (*p++ != '"') return;
    while (*p && *p != '"') {
        char line[400];
        int n = 0;
        for (; *p && *p != '"'; p++) {
            char ch = *p;
            if (ch == '\\' && p[1]) {
                ch = *++p;
                if (ch == 'n') { p++; break; }
                if (ch == 'r') continue;
                if (ch == 't') ch = ' ';
                if (ch == 'u') continue; /* ponytail: an escaped character stays as its digits; GitHub sends UTF-8 */
            }
            if (ch != '*' && ch != '`' && n < (int)sizeof line - 1) line[n++] = ch;
        }
        line[n] = 0;
        const char *s = line;
        while (*s == ' ' || *s == '-') s++;
        if (*s && *s != '#' && !strstr(s, "Full Changelog") && !strstr(s, "sha256:")) {
            wchar_t w[400];
            if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 400)) return;
            if (lstrlenW(w) > 160) { /* whole words */
                int cut = 160;
                while (cut > 80 && w[cut] != L' ') cut--;
                lstrcpyW(w + cut, L"\x2026");
            }
            lstrcpynW(out, w, cap);
            return;
        }
    }
}

/* The latest release's installer, on the disk and checked: downloaded now unless it is there already. This
 * version's too, for a controlled PC that is behind. NULL: nothing newer, or it did not work; next time. */
static Installer *check(void)
{
    DWORD n;
    char *json = https_get(LATEST, 1 << 20, &n), tag[32], url[512], want[64], digest[80];
    if (!json) return NULL;
    Installer *r = calloc(1, sizeof *r);
    const char *v = json_string(json, "\"tag_name\"", tag, sizeof tag) ? tag + (tag[0] == 'v') : "";
    const char *asset, *size;
    BOOL have = FALSE;
    wchar_t path[MAX_PATH], part[MAX_PATH], dir[MAX_PATH], wurl[512];
    if (r && valid_version(v) && version_cmp(v, NEXUS_VERSION) >= 0) {
        _snprintf(want, sizeof want, "\"Nexus-Setup-%s.exe\"", v);
        want[63] = 0;
        /* GitHub lists an asset's name, then its size, digest and address. No digest: nothing to check it
         * against, so it is never downloaded. */
        if ((asset = strstr(json, want)) && (size = strstr(asset, "\"size\":")) &&
            json_string(asset, "\"digest\"", digest, sizeof digest) && !strncmp(digest, "sha256:", 7) &&
            strlen(digest + 7) == 64 && json_string(asset, "\"browser_download_url\"", url, sizeof url) &&
            !strncmp(url, ASSETS, strlen(ASSETS)) && installer_path(v, path, TRUE) && folder(dir, FALSE)) {
            lstrcpynA(r->version, v, sizeof r->version);
            r->size = strtoul(size + 7, NULL, 10);
            lstrcpynA(r->sha, digest + 7, sizeof r->sha);
            release_line(json, r->note, 200);
            clean(dir, path);
            HANDLE f = verified(path, r->size, r->sha);
            if (f == INVALID_HANDLE_VALUE) {
                DWORD got = 0, wrote = 0;
                MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 512);
                char *exe = https_get(wurl, MAX_INSTALLER, &got);
                _snwprintf(part, MAX_PATH, L"%ls.part", path);
                part[MAX_PATH - 1] = 0;
                if (exe && got == r->size) {
                    f = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
                    BOOL written = f != INVALID_HANDLE_VALUE && WriteFile(f, exe, got, &wrote, NULL) && wrote == got;
                    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
                    f = written ? verified(part, r->size, r->sha) : INVALID_HANDLE_VALUE;
                    if (f != INVALID_HANDLE_VALUE) {
                        CloseHandle(f);
                        have = MoveFileExW(part, path, MOVEFILE_REPLACE_EXISTING);
                    }
                    if (!have) DeleteFileW(part);
                } else log_line("update: the download of %s did not finish; tried again at the next check", v);
                free(exe);
            } else {
                CloseHandle(f);
                have = TRUE;
            }
        }
    }
    free(json);
    if (!have) free(r), r = NULL;
    return r;
}

static BOOL (*main_pc)(void);
static HANDLE again;

static DWORD WINAPI check_thread(void *unused)
{
    (void)unused;
    Sleep(60 * 1000); /* let the network come up after sign-in */
    wchar_t old[MAX_PATH]; /* before 0.8.2 setups piled up in the data folder */
    if (SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, old) == S_OK && lstrlenW(old) < MAX_PATH - 64) {
        wcscat(old, L"\\ProtagonistLabs\\Nexus\\updates");
        clean(old, NULL);
        RemoveDirectoryW(old);
    }
    for (;;) {
        Installer *r = main_pc() ? check() : NULL;
        if (r && !PostMessageW(ui, WM_UPDATE_READY, 0, (LPARAM)r)) free(r);
        WaitForSingleObject(again, 6 * 60 * 60 * 1000);
    }
    return 0;
}

void update_start(HWND w, BOOL (*is_main)(void))
{
    ui = w;
    main_pc = is_main;
    again = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE t = CreateThread(NULL, 0, check_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

void update_check_again(void)
{
    if (again) SetEvent(again);
}

static struct {
    HANDLE process;
    HWND ui;
} setup;

/* A successful installer closes Nexus before it ends, so getting past the wait means nothing was installed. */
static DWORD WINAPI wait_thread(void *unused)
{
    (void)unused;
    HANDLE process = setup.process;
    HWND w = setup.ui;
    WaitForSingleObject(process, INFINITE);
    CloseHandle(process);
    Sleep(2000); /* the close it asked for may still be on its way */
    PostMessageW(w, WM_UPDATE_KEPT, 0, 0);
    return 0;
}

void update_run(HWND w, const wchar_t *installer)
{
    SHELLEXECUTEINFOW x = {0};
    x.cbSize = sizeof x;
    x.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    x.lpVerb = L"open"; /* never "runas": the installer's manifest asks, and it restarts Nexus as the user */
    x.lpFile = installer;
    x.lpParameters = L"/S";
    x.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&x) && x.hProcess) {
        setup.process = x.hProcess, setup.ui = w;
        HANDLE t = CreateThread(NULL, 0, wait_thread, NULL, 0, NULL);
        if (t) {
            CloseHandle(t);
            return;
        }
        CloseHandle(x.hProcess);
    }
    PostMessageW(w, WM_UPDATE_KEPT, 0, 0);
}

/* ---- main PC -> controlled PC ---- */

static struct {
    Installer i;
    BOOL (*send)(int, const unsigned char *, int);
    int to;
} push;
static volatile LONG pushing;

static DWORD WINAPI push_thread(void *unused)
{
    (void)unused;
    static unsigned char m[1 + CHUNK];
    wchar_t path[MAX_PATH];
    BOOL ok = FALSE;
    HANDLE f = update_open(&push.i, path);
    DWORD size = f != INVALID_HANDLE_VALUE ? GetFileSize(f, NULL) : 0;
    if (size && size <= MAX_INSTALLER) {
        int v = (int)strlen(push.i.version);
        m[0] = MSG_UPDATE_BEGIN;
        for (int i = 0; i < 4; i++) m[1 + i] = (unsigned char)(size >> (8 * i));
        memcpy(m + 5, push.i.version, v);
        ok = push.send(push.to, m, 5 + v);
        DWORD got;
        while (ok && ReadFile(f, m + 1, CHUNK, &got, NULL) && got) {
            m[0] = MSG_UPDATE_DATA;
            ok = push.send(push.to, m, 1 + (int)got);
        }
        m[0] = MSG_UPDATE_END;
        ok = ok && push.send(push.to, m, 1);
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    PostMessageW(ui, WM_UPDATE_PUSHED, ok, push.to);
    InterlockedExchange(&pushing, 0);
    return 0;
}

BOOL update_push(const Installer *i, BOOL (*send)(int, const unsigned char *, int), int to)
{
    if (InterlockedCompareExchange(&pushing, 1, 0)) return FALSE;
    push.i = *i;
    push.send = send;
    push.to = to;
    HANDLE t = CreateThread(NULL, 0, push_thread, NULL, 0, NULL);
    if (!t) InterlockedExchange(&pushing, 0);
    else CloseHandle(t);
    return t != NULL;
}

/* ---- controlled PC: receiving ---- */

static struct {
    HANDLE f;
    DWORD size, got;
    wchar_t path[MAX_PATH];
} rx = {.f = INVALID_HANDLE_VALUE};

void update_abort(void)
{
    if (rx.f == INVALID_HANDLE_VALUE) return;
    CloseHandle(rx.f);
    rx.f = INVALID_HANDLE_VALUE;
    DeleteFileW(rx.path);
}

void update_receive(const unsigned char *m, int len)
{
    if (m[0] == MSG_UPDATE_BEGIN && len > 5 && len < 5 + 16) {
        char version[16];
        update_abort();
        memcpy(version, m + 5, len - 5);
        version[len - 5] = 0;
        rx.size = m[1] | m[2] << 8 | m[3] << 16 | (DWORD)m[4] << 24;
        rx.got = 0;
        wchar_t dir[MAX_PATH];
        /* Only ever forward: an older or equal version is never installed over this one. */
        if (!valid_version(version) || version_cmp(version, NEXUS_VERSION) <= 0 || !rx.size ||
            rx.size > MAX_INSTALLER || !GetTempPathW(MAX_PATH, dir))
            return;
        _snwprintf(rx.path, MAX_PATH, L"%lsNexus-Setup-%hs.exe", dir, version);
        rx.path[MAX_PATH - 1] = 0;
        rx.f = CreateFileW(rx.path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    } else if (rx.f == INVALID_HANDLE_VALUE) {
        return; /* nothing being received, or it was refused */
    } else if (m[0] == MSG_UPDATE_DATA && len > 1) {
        DWORD wrote;
        if (rx.got + (DWORD)(len - 1) > rx.size || !WriteFile(rx.f, m + 1, len - 1, &wrote, NULL)) return update_abort();
        rx.got += len - 1;
    } else if (m[0] == MSG_UPDATE_END && len == 1) {
        char mz[2] = {0};
        DWORD n = 0;
        CloseHandle(rx.f);
        rx.f = INVALID_HANDLE_VALUE;
        HANDLE f = CreateFileW(rx.path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) ReadFile(f, mz, 2, &n, NULL), CloseHandle(f);
        if (rx.got != rx.size || n != 2 || mz[0] != 'M' || mz[1] != 'Z') {
            DeleteFileW(rx.path);
            return;
        }
        wchar_t *run = _wcsdup(rx.path); /* started from the UI thread */
        if (!PostMessageW(ui, WM_UPDATE_RUN, 0, (LPARAM)run)) free(run);
    }
}
