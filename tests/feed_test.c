/* The updater against a fake release feed on 127.0.0.1, in a temporary %TEMP%: found, downloaded, checked,
 * reused, refused and retried. No installer is ever run: update_run gets a copy of this test program, which
 * ends at once when started with /S. */
#include "../src/update.c"

#undef NDEBUG
#include <assert.h>

/* update.c logs; the test has no log file */
void log_line(const char *format, ...) { (void)format; }

static const char NEW[] = "MZ the new setup, long enough to be a file of its own";
/* sha256 of NEW, worked out by this test with the same CryptoAPI and checked against Python's hashlib */
static char sha[65];
static char tag[16] = "v9.9.9", served[sizeof NEW], digest[96];
static int status = 200, feeds, files, port;

static DWORD WINAPI serve(void *listener)
{
    for (;;) {
        SOCKET s = accept((SOCKET)listener, NULL, NULL);
        char in[2048] = "", head[256], json[1024];
        const char *body = served;
        int n = recv(s, in, sizeof in - 1, 0), len = (int)sizeof NEW - 1, code = status;
        if (n <= 0) { closesocket(s); continue; }
        if (strstr(in, "/latest")) {
            feeds++;
            len = sprintf(json, "{\"tag_name\":\"%s\",\"name\":\"Nexus\",\"assets\":[{\"name\":\"Nexus-Setup-%s.exe\","
                          "\"uploader\":{},\"size\":%d,%s\"browser_download_url\":\"http://127.0.0.1:%d/dl/Nexus-Setup-%s.exe\"}],"
                          "\"body\":\"## %s\\n\\n- **Faster** `crossing`, \\\"really\\\".\\n\"}",
                          tag, tag + 1, (int)sizeof NEW - 1, digest, port, tag + 1, tag + 1);
            body = json, code = 200;
        } else files++;
        int h = sprintf(head, "HTTP/1.1 %d X\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", code, len);
        send(s, head, h, 0);
        send(s, body, len, 0);
        closesocket(s);
    }
    return 0;
}

static void fresh(void)
{
    wchar_t dir[MAX_PATH];
    folder(dir, TRUE);
    clean(dir, NULL);
    memcpy(served, NEW, sizeof NEW);
    sprintf(digest, "\"digest\":\"sha256:%s\",", sha);
    strcpy(tag, "v9.9.9");
    status = 200, feeds = files = 0;
}

static BOOL exists(const wchar_t *name)
{
    wchar_t path[MAX_PATH];
    folder(path, FALSE);
    wcscat(path, L"\\");
    wcscat(path, name);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static void write_to(const wchar_t *path, const char *s)
{
    DWORD n;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    assert(f != INVALID_HANDLE_VALUE);
    WriteFile(f, s, (DWORD)strlen(s), &n, NULL);
    CloseHandle(f);
}

static BOOL kept(HWND w, DWORD ms)
{
    MSG msg;
    for (DWORD end = GetTickCount() + ms; GetTickCount() < end; Sleep(50))
        if (PeekMessageW(&msg, w, WM_UPDATE_KEPT, WM_UPDATE_KEPT, PM_REMOVE)) return TRUE;
    return FALSE;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "/S")) return 0; /* the stand-in installer of update_run */
    wchar_t temp[MAX_PATH], path[MAX_PATH], other[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wcscat(temp, L"nexus-update-test\\");
    CreateDirectoryW(temp, NULL);
    SetEnvironmentVariableW(L"TMP", temp);
    SetEnvironmentVariableW(L"TEMP", temp);

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int al = sizeof a;
    SOCKET ls = socket(AF_INET, SOCK_STREAM, 0);
    assert(!bind(ls, (struct sockaddr *)&a, sizeof a) && !listen(ls, 4) && !getsockname(ls, (struct sockaddr *)&a, &al));
    port = ntohs(a.sin_port);
    CreateThread(NULL, 0, serve, (void *)ls, 0, NULL);
    _snwprintf(LATEST, 128, L"http://127.0.0.1:%d/latest", port);
    sprintf(ASSETS, "http://127.0.0.1:%d/dl/", port);

    /* NEW's SHA-256, as sha256sum prints it */
    wchar_t probe[MAX_PATH];
    _snwprintf(probe, MAX_PATH, L"%lsprobe", temp);
    write_to(probe, NEW);
    FILE *p;
    {
        HCRYPTPROV prov;
        HCRYPTHASH h;
        BYTE out[32];
        DWORD n = 32;
        assert(CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT));
        assert(CryptCreateHash(prov, CALG_SHA_256, 0, 0, &h) && CryptHashData(h, (const BYTE *)NEW, sizeof NEW - 1, 0));
        assert(CryptGetHashParam(h, HP_HASHVAL, out, &n, 0));
        for (int i = 0; i < 32; i++) sprintf(sha + 2 * i, "%02x", out[i]);
        CryptDestroyHash(h);
        CryptReleaseContext(prov, 0);
        p = fopen("build\\feed_test.sha", "w"); /* so it can be compared with another tool's */
        if (p) fputs(sha, p), fclose(p);
    }
    DeleteFileW(probe);

    /* found: downloaded without a question, checked, older setups deleted */
    fresh();
    installer_path("1.0.0", other, TRUE);
    write_to(other, "MZ old");
    Installer *r = check();
    assert(r && !strcmp(r->version, "9.9.9") && r->size == sizeof NEW - 1 && !strcmp(r->sha, sha));
    assert(!wcscmp(r->note, L"Faster crossing, \"really\"."));
    assert(files == 1 && exists(L"Nexus-Setup-9.9.9.exe") && !exists(L"Nexus-Setup-1.0.0.exe"));
    assert(!exists(L"Nexus-Setup-9.9.9.exe.part"));
    free(r);
    /* a second check, or the first after a restart: the file there is used, not fetched again */
    r = check();
    assert(r && files == 1 && feeds == 2);
    /* checked again before use, and nobody can write to it while it is held */
    HANDLE f = update_open(r, path);
    assert(f != INVALID_HANDLE_VALUE);
    assert(CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)
           == INVALID_HANDLE_VALUE);
    CloseHandle(f);
    /* changed after the download: deleted, never handed out */
    write_to(path, "MZ someone else's program, long enough to be a file of its o");
    assert(update_open(r, path) == INVALID_HANDLE_VALUE && !exists(L"Nexus-Setup-9.9.9.exe"));
    free(r);
    r = check();
    assert(r && files == 2); /* and downloaded again */
    free(r);

    /* wrong checksum, cut off, server error: nothing kept, nothing offered, tried again next time */
    for (int k = 0; k < 3; k++) {
        fresh();
        if (k == 0) served[5] ^= 1;
        if (k == 1) served[0] = 0, sprintf(digest, "\"digest\":\"sha256:%064d\",", 0);
        if (k == 2) status = 500;
        assert(!check() && !exists(L"Nexus-Setup-9.9.9.exe") && !exists(L"Nexus-Setup-9.9.9.exe.part"));
        memcpy(served, NEW, sizeof NEW);
        sprintf(digest, "\"digest\":\"sha256:%s\",", sha);
        status = 200;
        r = check();
        assert(r);
        free(r);
    }
    /* no published checksum: never downloaded */
    fresh();
    digest[0] = 0;
    assert(!check() && files == 0);
    /* an older release than this Nexus: nothing */
    fresh();
    strcpy(tag, "v0.1.0");
    assert(!check() && files == 0);

    /* the installer did not install (declined, cancelled, failed): this Nexus says so and stays */
    HWND w = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    update_run(w, self);
    assert(kept(w, 10000));
    update_run(w, L"C:\\no\\such\\setup.exe");
    assert(kept(w, 1000));

    fresh();
    folder(path, FALSE);
    RemoveDirectoryW(path);
    wcsrchr(path, L'\\')[0] = 0;
    RemoveDirectoryW(path);
    RemoveDirectoryW(temp);
    puts("update tests: all pass");
    return 0;
}
