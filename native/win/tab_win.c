// Windows: the tab outside the band. bd_tab.h says how it looks and moves. How a window opens and closes the system
// shows by itself, so there it only fades.
//
// Its window takes neither clicks nor the keyboard. Only the main thread touches what is in here.
#include "../bd.h"
#include "../bd_tab.h"
#include "bd_canvas.h"
#include <shellscalingapi.h>

static HWND window;
static BOOL shows;
static Canvas picture, name;
static BdTab look;
static WCHAR title[256];
static double scale;        // of the picture. 0: it has to be drawn again
static uint32_t doing;      // one of BD_TAB_*
static BdTabAt at;
static BdTabMove move;
static double goal_x, goal_y; // where its top left corner belongs, on the screen, in pixels
static double k = 1;        // pixels in a point, there
static double up_at;        // when the button was first seen to be up. 0: it is down

static double now(void) {
    LARGE_INTEGER t, per_second;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&per_second);
    return (double)t.QuadPart / (double)per_second.QuadPart;
}

// ---------------------------------------------------------------- the picture

static HFONT open_font(double size) {
    return CreateFontW(-(int)lround(size * k), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
}

// Says in `look` where the time in it starts.
static BOOL draw_name(void) {
    if (!open_canvas(&name, look.wide - BD_TAB_TEXT_X - BD_TAB_TEXT_END, BD_TAB_H, k)) return FALSE;
    HFONT font = open_font(BD_TAB_SIZE), tiny = open_font(BD_TAB_TIME_SIZE);
    HGDIOBJ was = SelectObject(name.dc, tiny);
    RECT all = {0, 0, name.w, name.h};
    SetTextColor(name.dc, 0xFFFFFF);
    SetBkMode(name.dc, TRANSPARENT);
    look.time_x = name.w;
    if (look.minutes >= 0) {
        WCHAR time[16];
        SIZE size = {0};
        int len = wsprintfW(time, L"%02d:%02d", look.minutes / 60, look.minutes % 60);
        GetTextExtentPoint32W(name.dc, time, len, &size);
        look.time_x = name.w - size.cx;
        RECT end = {look.time_x, 0, name.w, name.h};
        DrawTextW(name.dc, time, len, &end, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        all.right = look.time_x - (int)lround(BD_TAB_TIME_GAP * k);
    }
    SelectObject(name.dc, font);
    DrawTextW(name.dc, title, -1, &all, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    GdiFlush();
    SelectObject(name.dc, was);
    DeleteObject(font);
    DeleteObject(tiny);
    return TRUE;
}

static BOOL draw(void) {
    if (k != scale && (!draw_name() || !open_canvas(&picture, look.wide + 2 * BD_TAB_AIR, BD_TAB_H + 2 * BD_TAB_AIR, k))) return FALSE;
    scale = k;
    look.lift = move.lift;
    look.name = name.bits, look.name_w = name.w, look.name_h = name.h;
    bd_tab_paint(picture.bits, picture.w, picture.h, k, &look);
    return TRUE;
}

// ---------------------------------------------------------------- where it is

// The left button, or the right one for whoever has swapped them.
static BOOL is_held(void) { return GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) < 0; }

// Whether the button has been up for so long that nobody can have missed it.
static BOOL is_late(double now) {
    if (is_held()) up_at = 0;
    else if (!up_at) up_at = now;
    return up_at && now - up_at > BD_TAB_LATE;
}

// Its place in the band.
static BOOL find_home(void) {
    HWND w = bd_window_at(at.window);
    POINT corner = {0, 0};
    if (at.w <= 0 || !w || !IsWindowVisible(w) || IsIconic(w) || !ClientToScreen(w, &corner)) return FALSE;
    k = GetDpiForWindow(w) / 96.0;
    goal_x = corner.x + at.x * k, goal_y = corner.y + at.y * k;
    return TRUE;
}

static BOOL find_mouse(void) {
    POINT p;
    UINT x_dpi = 96, y_dpi = 96;
    if (!GetCursorPos(&p)) return FALSE;
    GetDpiForMonitor(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x_dpi, &y_dpi);
    k = x_dpi / 96.0;
    goal_x = p.x - at.hold_x * k, goal_y = p.y - at.hold_y * k;
    return TRUE;
}

// Otherwise it belongs where it did.
static void aim(void) {
    if (doing == BD_TAB_HOME) find_home();
    if (doing == BD_TAB_HANGS && is_held()) find_mouse();
}

static void turn_to(uint32_t what) {
    double x = goal_x + move.x * k, y = goal_y + move.y * k;
    doing = what;
    aim();
    bd_tab_turn(&move, (x - goal_x) / k, (y - goal_y) / k);
}

static void hide(void) {
    if (!shows) return;
    shows = FALSE;
    KillTimer(window, 1);
    ShowWindow(window, SW_HIDE);
}

static void show(double before) {
    int x = (int)lround(goal_x + (move.x - BD_TAB_AIR) * k), y = (int)lround(goal_y + (move.y - BD_TAB_AIR) * k);
    BOOL fresh = (k != scale || look.lift != move.lift) && draw();
    if ((fresh || before != move.seen) && picture.dc) show_canvas(window, &picture, x, y, bd_tab_seen(&move));
    else SetWindowPos(window, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void go_on(void) {
    double t = now(), before = move.seen;
    // Nobody wants it any more.
    if (is_late(t) && doing == BD_TAB_HANGS) turn_to(BD_TAB_HOME);
    aim();
    bd_tab_step(&move, t, doing != BD_TAB_HOME, doing != BD_TAB_HANGS, bd_is_calm());
    if (move.seen > 0) show(before);
    else hide();
}

static LRESULT CALLBACK on_tab(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER) {
        go_on();
        return 0;
    }
    if (msg == WM_NCDESTROY) window = NULL, shows = FALSE;
    return DefWindowProcW(w, msg, wp, lp);
}

static BOOL open_window(void) {
    if (window) return TRUE;
    WNDCLASSW c = {.lpfnWndProc = on_tab, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BloodDeskTab"};
    RegisterClassW(&c);
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, c.hInstance, NULL);
    return window != NULL;
}

uint32_t bd_tab(uint32_t what, const BdTabAt *to, const uint8_t *text, size_t len) {
    WCHAR called[ARRAYSIZE(title)] = {0};
    // One that is too long for this is too long for the tab as well.
    MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)(len < 255 ? len : 255), called, ARRAYSIZE(called) - 1);
    double t = now(), wide = bd_tab_wide(to->w);
    BOOL late = is_late(t) && what == BD_TAB_HANGS, comes = what == BD_TAB_HANGS && !shows;
    // Where it leaves from is where it was seen last.
    if (comes) {
        if (!is_held() || !open_window()) return !late;
        doing = BD_TAB_HOME;
        move = (BdTabMove){.seen = 1, .at = t};
        if (!find_home()) {
            at = *to;
            find_mouse();
        }
        scale = 0;
    }
    if (wcscmp(title, called) || look.wide != wide || look.live != (to->live != 0) || look.shell != (to->shell != 0) || look.minutes != to->minutes) scale = 0;
    wcscpy(title, called);
    look.wide = wide, look.live = to->live != 0, look.shell = to->shell != 0, look.minutes = to->minutes, at = *to;
    if (what != doing) turn_to(what);
    if (comes) {
        shows = TRUE;
        show(0);
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetTimer(window, 1, 10, NULL);
    } else if (shows) go_on(); // more often than the timer
    return !late;
}
