// Windows: the icon next to the clock that shows that this computer is shared in the background.
//
// A thread of its own looks after it, because its menu waits for the owner.
#include "../bd_tray.h"
#include "bd_canvas.h"
#include "bd_helper.h"
#include <shellapi.h>
#include <windowsx.h>
#include <stdio.h>
#include <wchar.h>

enum { TRAY_LOOK = WM_APP + 1, TRAY_GONE, TRAY_USED };
enum { PICK_OPEN = 1, PICK_SHARE };
#define WORDS_MAX 512

static SRWLOCK lock = SRWLOCK_INIT; // guards these two
static uint32_t state;
static WCHAR words[WORDS_MAX];

static volatile LONG flipped;
static HANDLE ready; // the thread has its window, or cannot have one
static HWND window;
static UINT reborn;  // the taskbar is new, and knows none of the icons

static uint32_t look(WCHAR out[WORDS_MAX]) {
    AcquireSRWLockShared(&lock);
    uint32_t now = state;
    wcscpy(out, words);
    ReleaseSRWLockShared(&lock);
    return now;
}

// ---------------------------------------------------------------- the icon

static HICON draw(uint32_t now) {
    int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem());
    BOOL busy = now == BD_TRAY_BUSY;
    uint32_t *px = malloc((size_t)size * size * 4);
    uint8_t *mask = calloc(1, (size_t)(size + 15) / 16 * 2 * size);
    HICON icon = NULL;
    if (px && mask) {
        bd_tray_paint(px, size, busy || now == BD_TRAY_ON ? BD_TRAY_RED : BD_TRAY_GREY, busy);
        // Icons are not multiplied by what they cover.
        for (int i = 0; i < size * size; i++) {
            uint32_t a = px[i] >> 24, c = a << 24;
            for (int k = 0; a && k < 24; k += 8) c |= (uint32_t)fmin((px[i] >> k & 255) * 255.0 / a + 0.5, 255) << k;
            px[i] = c;
        }
        ICONINFO info = {.fIcon = TRUE, .hbmMask = CreateBitmap(size, size, 1, 1, mask), .hbmColor = CreateBitmap(size, size, 1, 32, px)};
        if (info.hbmMask && info.hbmColor) icon = CreateIconIndirect(&info);
        if (info.hbmMask) DeleteObject(info.hbmMask);
        if (info.hbmColor) DeleteObject(info.hbmColor);
    }
    free(px);
    free(mask);
    return icon;
}

static void show(HWND w) {
    WCHAR text[WORDS_MAX];
    uint32_t now = look(text);
    if (now == BD_TRAY_NONE) return;
    NOTIFYICONDATAW n = {.cbSize = sizeof n, .hWnd = w, .uID = 1, .uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP, .uCallbackMessage = TRAY_USED, .hIcon = draw(now)};
    _snwprintf(n.szTip, ARRAYSIZE(n.szTip) - 1, L"BloodDesk: %ls", text);
    // One that Windows was too busy to confirm may be there all the same.
    BOOL there = Shell_NotifyIconW(NIM_MODIFY, &n) || Shell_NotifyIconW(NIM_ADD, &n);
    if (n.hIcon) DestroyIcon(n.hIcon);
    n.uVersion = NOTIFYICON_VERSION_4;
    if (there) Shell_NotifyIconW(NIM_SETVERSION, &n);
    // Right after the owner signed in there is no taskbar yet.
    if (there) KillTimer(w, 1);
    else SetTimer(w, 1, 3000, NULL);
}

// ---------------------------------------------------------------- what it does

static void open_window(void) {
    static HANDLE started;
    WCHAR program[MAX_PATH], line[MAX_PATH + 3];
    for (HWND w = NULL; (w = FindWindowExW(NULL, w, L"BloodUiWindowClass", L"BloodDesk"));) {
        if (!IsWindowVisible(w)) continue;
        if (IsIconic(w)) ShowWindowAsync(w, SW_RESTORE);
        SetForegroundWindow(w);
        return;
    }
    // The second half of a double click comes before the window does.
    if (started && WaitForSingleObject(started, 0) == WAIT_TIMEOUT) return;
    if (started) CloseHandle(started);
    started = NULL;
    // The owner's own copy can update itself. This one, in Program Files, does when that one is gone.
    if (!bd_service_origin(program) || GetFileAttributesW(program) == INVALID_FILE_ATTRIBUTES) {
        DWORD n = GetModuleFileNameW(NULL, program, MAX_PATH);
        if (!n || n == MAX_PATH) return;
    }
    swprintf(line, ARRAYSIZE(line), L"\"%ls\"", program);
    STARTUPINFOW how = {.cb = sizeof how};
    PROCESS_INFORMATION it = {0};
    if (!CreateProcessW(program, line, NULL, NULL, FALSE, 0, NULL, NULL, &how, &it)) return;
    AllowSetForegroundWindow(it.dwProcessId);
    CloseHandle(it.hThread);
    started = it.hProcess;
}

static void open_menu(HWND w, int x, int y) {
    WCHAR text[WORDS_MAX], plain[WORDS_MAX * 2];
    uint32_t now = look(text);
    size_t n = 0;
    // Alone, this sign underlines the letter after it.
    for (const WCHAR *c = text; *c; c++) {
        if (*c == '&') plain[n++] = '&';
        plain[n++] = *c;
    }
    plain[n] = 0;
    HMENU m = CreatePopupMenu();
    if (!m) return;
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, plain);
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, PICK_OPEN, L"Open BloodDesk");
    AppendMenuW(m, MF_STRING | (now == BD_TRAY_OFF ? MF_UNCHECKED : MF_CHECKED), PICK_SHARE, L"Share this computer");
    SetMenuDefaultItem(m, PICK_OPEN, FALSE);
    SetForegroundWindow(w); // otherwise a click elsewhere would not close it
    int pick = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : 0), x, y, w, NULL);
    PostMessageW(w, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (pick == PICK_OPEN) open_window();
    if (pick == PICK_SHARE) InterlockedExchange(&flipped, 1);
}

static LRESULT CALLBACK on_tray(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    static BOOL open;
    if (reborn && msg == reborn) msg = TRAY_LOOK;
    switch (msg) {
        case TRAY_LOOK:
        case WM_DISPLAYCHANGE: // it may need another size
        case WM_TIMER: show(w); return 0;
        case TRAY_GONE: {
            NOTIFYICONDATAW n = {.cbSize = sizeof n, .hWnd = w, .uID = 1};
            Shell_NotifyIconW(NIM_DELETE, &n);
            return 0;
        }
        case TRAY_USED:
            if (open) return 0;
            open = TRUE;
            if (LOWORD(lp) == NIN_SELECT || LOWORD(lp) == NIN_KEYSELECT) open_window();
            if (LOWORD(lp) == WM_CONTEXTMENU) open_menu(w, GET_X_LPARAM(wp), GET_Y_LPARAM(wp));
            open = FALSE;
            return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static DWORD WINAPI run(void *unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW c = {.lpfnWndProc = on_tray, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BloodDeskTray"};
    RegisterClassW(&c);
    reborn = RegisterWindowMessageW(L"TaskbarCreated");
    // Never shown. One that is only for messages would not hear of a new taskbar.
    window = CreateWindowExW(WS_EX_TOOLWINDOW, c.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, c.hInstance, NULL);
    SetEvent(ready);
    for (MSG m; window && GetMessageW(&m, NULL, 0, 0) > 0;) DispatchMessageW(&m);
    return 0;
}

int32_t bd_tray(uint32_t now, const uint8_t *text, size_t len, const uint8_t *home, size_t home_len) {
    static HANDLE thread;
    // Before the owner has signed in there is nobody to show it to, and what it opened would have every right.
    if (bd_is_system()) return 0;
    if (!thread) {
        if (now == BD_TRAY_NONE) return 0;
        // The window it opens should have the same settings.
        WCHAR path[MAX_PATH];
        int n = home_len ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)home, (int)home_len, path, MAX_PATH - 1) : 0;
        path[n] = 0;
        if (n) SetEnvironmentVariableW(L"BLOODDESK_HOME", path);
        if (!ready) ready = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (ready) thread = CreateThread(NULL, 0, run, NULL, 0, NULL);
        if (!thread) return 0;
        WaitForSingleObject(ready, INFINITE);
    }
    if (!window) return 0;
    WCHAR next[WORDS_MAX];
    int n = len && len < WORDS_MAX ? MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)len, next, WORDS_MAX - 1) : 0;
    next[n] = 0;
    AcquireSRWLockExclusive(&lock);
    BOOL same = state == now && !wcscmp(words, next);
    state = now;
    wcscpy(words, next);
    ReleaseSRWLockExclusive(&lock);
    // Without this it would stay there until the mouse touches it.
    if (now == BD_TRAY_NONE) SendMessageTimeoutW(window, TRAY_GONE, 0, 0, SMTO_NORMAL, 1000, NULL);
    else if (!same) PostMessageW(window, TRAY_LOOK, 0, 0);
    return InterlockedExchange(&flipped, 0);
}
