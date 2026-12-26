/* The window's side of the updater and everything Nexus draws itself: offered, noticed once, kept when the
 * notice is missed, held while a game runs, never run when the file is wrong. Nothing is shown on a monitor,
 * nothing goes in the tray, no hooks, no network, and the settings are a file in %TEMP%.
 * "ui_test <folder>" also saves a picture of each window and menu there. */
#include "../src/link.h" /* winsock2.h before windows.h */
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>

static BOOL light_mode, free_now = TRUE;

/* Off every monitor, never activated, and out of the tray. */
static BOOL test_spi(UINT what, UINT a, void *p, UINT b)
{
    if (what != SPI_GETWORKAREA) return SystemParametersInfoW(what, a, p, b);
    SetRect((RECT *)p, -32000, -32000, -30000, -30600);
    return TRUE;
}
static LONG test_query(HKEY k, const wchar_t *name, DWORD *r, DWORD *type, BYTE *data, DWORD *n)
{
    if (wcsstr(name, L"LightTheme")) return *(DWORD *)data = light_mode, ERROR_SUCCESS;
    return RegQueryValueExW(k, name, r, type, data, n);
}
static BOOL test_monitor(HMONITOR m, MONITORINFO *mi) { return (void)m, (void)mi, FALSE; }
static BOOL test_tray(DWORD what, NOTIFYICONDATAW *d) { return (void)what, (void)d, TRUE; }
static BOOL test_front(HWND w) { return (void)w, TRUE; }
#define SystemParametersInfoW test_spi
#define RegQueryValueExW test_query
#define GetMonitorInfoW test_monitor
#define Shell_NotifyIconW test_tray
#define SetForegroundWindow test_front
#define ShowWindow(w, how) ShowWindow(w, (how) == SW_SHOW || (how) == SW_RESTORE ? SW_SHOWNA : (how))
#define wWinMain nexus_main
#include "../src/nexus.c"

#undef NDEBUG
#include <assert.h>

static BOOL answer(void) { return free_now; }

/* ---- pictures ---- */

int WINAPI GdipCreateBitmapFromHBITMAP(HBITMAP b, HPALETTE p, void **out);
int WINAPI GdipSaveImageToFile(void *image, const wchar_t *path, const CLSID *encoder, const void *params);
int WINAPI GdipDisposeImage(void *image);

static wchar_t folder_out[MAX_PATH];

static void save(HBITMAP b, const wchar_t *name)
{
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    wchar_t path[MAX_PATH];
    void *image = NULL;
    _snwprintf(path, MAX_PATH, L"%ls\\%ls.png", folder_out, name);
    GdipCreateBitmapFromHBITMAP(b, NULL, &image);
    assert(!GdipSaveImageToFile(image, path, &png, NULL));
    GdipDisposeImage(image);
}

static void pump(void)
{
    MSG msg;
    for (int i = 0; i < 20; i++) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) TranslateMessage(&msg), DispatchMessageW(&msg);
        Sleep(10);
    }
}

static void shoot(HWND w, const wchar_t *name)
{
    if (!folder_out[0]) return;
    pump();
    RedrawWindow(w, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Sleep(250);
    pump();
    RECT r, window;
    POINT client = {0, 0}; /* where WM_PRINT puts the client area: under the title bar, which DWM draws */
    GetWindowRect(w, &window);
    ClientToScreen(w, &client);
    r = window;
    if (w != g.wnd) GetClientRect(w, &r); /* popups paint themselves into ours; DWM skips them off screen */
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    HBITMAP b = CreateCompatibleBitmap(screen, r.right - r.left, r.bottom - r.top);
    HGDIOBJ old = SelectObject(dc, b);
    RECT whole = {0, 0, r.right - r.left, r.bottom - r.top};
    fill(dc, &whole, g.p->panel);
    if (w == g.wnd) PrintWindow(w, dc, 2 /* PW_RENDERFULLCONTENT */);
    else SetViewportOrgEx(dc, window.left - client.x, window.top - client.y, NULL),
         SendMessageW(w, WM_PRINT, (WPARAM)dc, PRF_ERASEBKGND | PRF_CLIENT | PRF_CHILDREN);
    SetViewportOrgEx(dc, 0, 0, NULL);
    SelectObject(dc, old);
    save(b, name);
    DeleteObject(b);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
}

/* A menu's items drawn as Windows asks Nexus to draw them; the second one as if hovered. */
static void shoot_menu(HMENU m, const wchar_t *name)
{
    int n = GetMenuItemCount(m), w = 0, h = 0, at = 0;
    for (int i = 0; folder_out[0] && i < n; i++) {
        MENUITEMINFOW mi = {sizeof mi, MIIM_DATA, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        GetMenuItemInfoW(m, i, TRUE, &mi);
        MEASUREITEMSTRUCT s = {ODT_MENU, 0, 0, 0, 0, mi.dwItemData};
        menu_measure(&s);
        w = max(w, (int)s.itemWidth + S(20)), h += (int)s.itemHeight;
    }
    if (h) {
        HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
        HBITMAP b = CreateCompatibleBitmap(screen, w, h);
        HGDIOBJ old = SelectObject(dc, b);
        for (int i = 0; i < n; i++) {
            MENUITEMINFOW mi = {sizeof mi, MIIM_DATA | MIIM_STATE, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            GetMenuItemInfoW(m, i, TRUE, &mi);
            MEASUREITEMSTRUCT s = {ODT_MENU, 0, 0, 0, 0, mi.dwItemData};
            menu_measure(&s);
            DRAWITEMSTRUCT d = {ODT_MENU, 0, 0, 0, 0, NULL, dc, {0, at, w, at + (int)s.itemHeight}, mi.dwItemData};
            if (mi.fState & MFS_GRAYED) d.itemState |= ODS_GRAYED;
            if (mi.fState & MFS_CHECKED) d.itemState |= ODS_CHECKED;
            if (i == 2) d.itemState |= ODS_SELECTED;
            menu_draw(&d);
            at += (int)s.itemHeight;
        }
        SelectObject(dc, old);
        save(b, name);
        DeleteObject(b);
        DeleteDC(dc);
        ReleaseDC(NULL, screen);
    }
    DestroyMenu(m);
}

/* ---- tests ---- */

static int count_notices(void) { return !!notices[0] + !!notices[1] + !!notices[2]; }

static void close_notices(void)
{
    for (int i = 0; i < 3; i++)
        if (notices[i]) DestroyWindow(notices[i]);
}

static void ready(const char *version)
{
    Installer *r = calloc(1, sizeof *r);
    lstrcpynA(r->version, version, 16);
    r->size = 3;
    memset(r->sha, '0', 64);
    lstrcpynW(r->note, L"A new version downloads by itself, then Nexus tells you once.", 200);
    SendMessageW(g.wnd, WM_UPDATE_READY, 0, (LPARAM)r);
}

static BOOL in_menu(UINT id)
{
    HMENU m = tray_build();
    BOOL there = GetMenuState(m, id, MF_BYCOMMAND) != (UINT)-1;
    DestroyMenu(m);
    return there;
}

/* The bar at the bottom of the sidebar: whole, in the place of the extras. */
static BOOL bar(void)
{
    return IsWindowVisible(g.bar_install) && IsWindowVisible(g.bar_later) && !IsWindowVisible(g.pizza);
}

static BOOL offered(const wchar_t *label)
{
    wchar_t t[64];
    GetWindowTextW(g.update, t, 64);
    return IsWindowVisible(g.update) && !wcscmp(t, label) && in_menu(ID_UPDATE);
}

int main(int argc, char **argv)
{
    if (argc > 1) MultiByteToWideChar(CP_ACP, 0, argv[1], -1, folder_out, MAX_PATH);
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wcscat(temp, L"nexus-ui-test\\");
    CreateDirectoryW(temp, NULL);
    SetEnvironmentVariableW(L"TMP", temp);
    SetEnvironmentVariableW(L"TEMP", temp);

    g.inst = GetModuleHandleW(NULL);
    GpStartup gp = {1, NULL, FALSE, FALSE};
    ULONG_PTR token;
    GdiplusStartup(&token, &gp, NULL);
    g.dpi = 96;
    load_fonts();
    can_interrupt = answer;
    InitializeCriticalSection(&g.cs);
    g.target = g.last = g.drag = g.files_pct = -1;
    g.bar_grab = -1;
    g.test = TRUE;
    for (int i = 0; i < MAX_PEERS; i++) InitializeCriticalSection(&g.peer[i].send_cs), g.peer[i].rtt = -1;
    wcscpy(g.my_name_w, L"DESKTOP");
    _snwprintf(g.ini, MAX_PATH, L"%lstest.ini", temp);
    g.cfg.has_key = TRUE;
    wcscpy(g.peer[0].addr, L"192.168.1.20");
    wcscpy(g.peer[0].name, L"LAPTOP");
    g.peer[0].x = 1;
    g.peer[0].status = NS_CONNECTED;
    strcpy(g.peer[0].version, NEXUS_VERSION);

    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = g.inst;
    wc.lpszClassName = g.app_class = L"NexusUiTestWnd";
    RegisterClassExW(&wc);
    CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_TOOLWINDOW, g.app_class, L"Nexus (test)",
                    WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, -32000, -32000, 1000, 800, NULL, NULL, g.inst, NULL);
    KillTimer(g.wnd, TIMER_BEAT);
    KillTimer(g.wnd, TIMER_PING);
    ShowWindow(g.wnd, SW_SHOWNOACTIVATE);
    refresh();

    /* found and downloaded with the window open: the bar, nothing floating */
    ready("9.9.9");
    assert(!count_notices() && !nheld && bar());
    assert(in_menu(ID_UPDATE) && !IsWindowVisible(g.update));
    shoot(g.wnd, L"window-update-bar-dark");
    shoot_menu(tray_build(), L"tray-menu-dark");

    /* Later: folded into the one line, and it stays */
    SendMessageW(g.wnd, WM_COMMAND, ID_BAR_LATER, 0);
    assert(!bar() && offered(L"Install Nexus 9.9.9"));
    ready("9.9.9"); /* the next check says the same */
    assert(!bar() && !count_notices());
    shoot(g.wnd, L"window-update-later-dark");

    /* a newer one with the window hidden: nothing floats, the tray menu has it, the bar waits in the window */
    ShowWindow(g.wnd, SW_HIDE);
    ready("9.9.10");
    assert(!count_notices() && !nheld && in_menu(ID_UPDATE));
    ShowWindow(g.wnd, SW_SHOWNOACTIVATE);
    refresh();
    assert(bar());

    /* a full-screen game: held, then shown once */
    free_now = FALSE;
    notify(L"Input came home", L"Windows on LAPTOP is locked, so input is back here. Unlock it at that PC.");
    assert(!count_notices() && nheld == 1);
    free_now = TRUE;
    SendMessageW(g.wnd, WM_TIMER, TIMER_NOTICE, 0);
    assert(count_notices() == 1 && !nheld && GetDlgItem(notices[0], ID_NOTE_OK));
    shoot(notices[0], L"notice-message-dark");

    /* any other notice can be dragged, without opening the window, and not past the screen */
    RECT before, after;
    ShowWindow(g.wnd, SW_HIDE);
    GetWindowRect(notices[0], &before);
    SendMessageW(notices[0], WM_LBUTTONDOWN, 0, MAKELPARAM(10, 10));
    SendMessageW(notices[0], WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((WORD)(short)-5000, (WORD)(short)-5000));
    SendMessageW(notices[0], WM_TIMER, 1, 0); /* not dismissed while dragged */
    SendMessageW(notices[0], WM_LBUTTONUP, 0, MAKELPARAM(10, 10));
    assert(count_notices() == 1 && !IsWindowVisible(g.wnd));
    GetWindowRect(notices[0], &after);
    assert(after.left == -32000 && after.top == -32000 && before.left != after.left);
    ShowWindow(g.wnd, SW_SHOWNOACTIVATE);
    close_notices();

    /* the file is not the published one any more: never run, said, and the offer goes until it is downloaded again */
    g.peer[0].status = 0;
    install_update();
    assert(!g.installing && !g.offer.version[0] && wcsstr(g.update_note, L"was not run"));
    assert(!IsWindowVisible(g.update) && !in_menu(ID_UPDATE));
    g.peer[0].status = NS_CONNECTED;

    /* a controlled PC behind this one: connecting sends nothing; the button does, and offers it again later */
    strcpy(g.peer[0].version, "0.1.0"); /* older than any label this is built with */
    update_peer(0);
    assert(!g.pushed && wcsstr(g.update_note, L"older than this PC"));
    ready(NEXUS_VERSION);
    assert(!count_notices() && offered(L"Update the other PC"));
    g.pushed = 1;
    refresh();
    assert(!offer_label());
    SendMessageW(g.wnd, WM_TIMER, TIMER_AGAIN, 0);
    assert(offered(L"Update the other PC"));
    strcpy(g.peer[0].version, NEXUS_VERSION);

    /* the setup ended and Nexus is still here: said in the bar, with or without the window, never floating */
    ready("9.9.12");
    SendMessageW(g.wnd, WM_COMMAND, ID_BAR_LATER, 0);
    g.installing = TRUE;
    refresh();
    assert(!offer_label());
    SendMessageW(g.wnd, WM_UPDATE_KEPT, 0, 0);
    wchar_t said[64];
    GetWindowTextW(g.bar_title, said, 64);
    assert(bar() && !wcscmp(said, L"Update not installed") && !count_notices());
    shoot(g.wnd, L"window-not-installed-dark");
    ShowWindow(g.wnd, SW_HIDE);
    SendMessageW(g.wnd, WM_UPDATE_KEPT, 0, 0);
    assert(!count_notices() && !nheld);
    ShowWindow(g.wnd, SW_SHOWNOACTIVATE);
    refresh();

    /* About: Nexus's own dialog; Esc and Enter close it */
    about();
    assert(g.about && GetDlgItem(g.about, IDOK));
    shoot(g.about, L"about-dark");
    SendMessageW(g.about, WM_COMMAND, IDCANCEL, 0);
    assert(!g.about);

    /* a password is never copied from the field's menu */
    SetWindowTextW(g.pw, L"secret");
    SendMessageW(g.pw, EM_SETSEL, 0, -1);
    HMENU m = edit_menu(g.pw);
    assert(GetMenuState(m, WM_COPY, MF_BYCOMMAND) & MF_GRAYED && GetMenuState(m, WM_CUT, MF_BYCOMMAND) & MF_GRAYED);
    shoot_menu(m, L"textbox-menu-dark");
    SetWindowTextW(g.pw, L"");

    if (folder_out[0]) { /* the pizza's tooltip, and light */
        TOOLINFOW t = {0};
        t.cbSize = TTTOOLINFOW_V1_SIZE;
        t.uFlags = TTF_TRACK | TTF_ABSOLUTE;
        t.hwnd = g.wnd;
        t.uId = 7;
        t.lpszText = L"Optional. It goes toward code signing and a Steam listing.";
        SendMessageW(g.tips, TTM_ADDTOOLW, 0, (LPARAM)&t);
        SendMessageW(g.tips, TTM_TRACKPOSITION, 0, MAKELPARAM(-31000, -31000));
        SendMessageW(g.tips, TTM_TRACKACTIVATE, TRUE, (LPARAM)&t);
        SetWindowPos(g.tips, NULL, -31000, -31000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        shoot(g.tips, L"tooltip-dark");
        SendMessageW(g.tips, TTM_TRACKACTIVATE, FALSE, (LPARAM)&t);

        light_mode = TRUE;
        apply_theme();
        refresh();
        g.kept = FALSE;
        ready("9.9.13");
        shoot(g.wnd, L"window-update-bar-light");
        about();
        shoot(g.about, L"about-light");
        DestroyWindow(g.about);
        shoot_menu(tray_build(), L"tray-menu-light");
    }

    DeleteFileW(g.ini);
    RemoveDirectoryW(temp);
    puts("window tests: all pass");
    return 0;
}
