// Windows: the tab outside the band, and the picture of the place where a window would become one again. bd_tab.h says
// how they look and move. How a window opens and closes the system shows by itself, so there it only fades.
//
// Their windows take neither clicks nor the keyboard. Only the main thread touches what is in here.
#include "../bd.h"
#include "../bd_tab.h"
#include "bd_canvas.h"
#include <shellscalingapi.h>

// A picture of a tab.
typedef struct {
    Canvas picture, name;
    BdTab look;
    WCHAR title[BD_TITLE_MAX];
    double scale; // of the picture. 0: it has to be drawn again
} Face;

static HWND window;
static BOOL shows;
static Face face;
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

// Has it look like that from now on.
static void dress(Face *f, const WCHAR *title, BdTab look) {
    const BdTab *was = &f->look;
    if (wcscmp(f->title, title) || was->wide != look.wide || was->live != look.live || was->shell != look.shell || was->hint != look.hint || was->minutes != look.minutes) f->scale = 0;
    lstrcpynW(f->title, title, BD_TITLE_MAX);
    f->look.wide = look.wide, f->look.live = look.live, f->look.shell = look.shell, f->look.hint = look.hint, f->look.minutes = look.minutes;
}

static HFONT open_font(double size, double k) {
    return CreateFontW(-(int)lround(size * k), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
}

// Says in `look` where the time in it starts.
static BOOL draw_name(Face *f, double k) {
    Canvas *name = &f->name;
    if (!open_canvas(name, bd_tab_room(&f->look), BD_TAB_H, k)) return FALSE;
    HFONT font = open_font(BD_TAB_SIZE, k), tiny = open_font(BD_TAB_TIME_SIZE, k);
    HGDIOBJ was = SelectObject(name->dc, tiny);
    RECT all = {0, 0, name->w, name->h};
    SetTextColor(name->dc, 0xFFFFFF);
    SetBkMode(name->dc, TRANSPARENT);
    f->look.time_x = name->w;
    if (f->look.minutes >= 0) {
        WCHAR time[16];
        SIZE size = {0};
        int len = wsprintfW(time, L"%02d:%02d", f->look.minutes / 60, f->look.minutes % 60);
        GetTextExtentPoint32W(name->dc, time, len, &size);
        f->look.time_x = name->w - size.cx;
        RECT end = {f->look.time_x, 0, name->w, name->h};
        DrawTextW(name->dc, time, len, &end, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        all.right = f->look.time_x - (int)lround(BD_TAB_TIME_GAP * k);
    }
    SelectObject(name->dc, font);
    DrawTextW(name->dc, f->title, -1, &all, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    GdiFlush();
    SelectObject(name->dc, was);
    DeleteObject(font);
    DeleteObject(tiny);
    return TRUE;
}

static BOOL draw(Face *f, double k, double lift) {
    if (k != f->scale && (!draw_name(f, k) || !open_canvas(&f->picture, f->look.wide + 2 * BD_TAB_AIR, BD_TAB_H + 2 * BD_TAB_AIR, k))) return FALSE;
    f->scale = k;
    f->look.lift = lift;
    f->look.name = f->name.bits, f->look.name_w = f->name.w, f->look.name_h = f->name.h;
    bd_tab_paint(f->picture.bits, f->picture.w, f->picture.h, k, &f->look);
    return TRUE;
}

// Shows it in its window, with its top left corner there. `before`: how much of it was seen until now.
static void show_face(Face *f, HWND w, double left, double top, double k, const BdTabMove *m, double before) {
    int x = (int)lround(left + (m->x - BD_TAB_AIR) * k), y = (int)lround(top + (m->y - BD_TAB_AIR) * k);
    BOOL fresh = (k != f->scale || f->look.lift != m->lift) && draw(f, k, m->lift);
    if ((fresh || before != m->seen) && f->picture.dc) show_canvas(w, &f->picture, x, y, bd_tab_seen(m));
    else SetWindowPos(w, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---------------------------------------------------------------- where it is

// The left button, or the right one for whoever has swapped them.
static BOOL is_held(void) { return GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) < 0; }

// Whether the button has been up for so long that nobody can have missed it. `since`: when that was first seen.
static BOOL is_late(double *since, double now) {
    if (is_held()) *since = 0;
    else if (!*since) *since = now;
    return *since && now - *since > BD_TAB_LATE;
}

// That place in a window, on the screen, and how many pixels a point has there.
static BOOL find_place(uint32_t in, double x, double y, double *out_x, double *out_y, double *out_k) {
    HWND w = bd_window_at(in);
    POINT corner = {0, 0};
    if (!w || !IsWindowVisible(w) || IsIconic(w) || !ClientToScreen(w, &corner)) return FALSE;
    *out_k = GetDpiForWindow(w) / 96.0;
    *out_x = corner.x + x * *out_k, *out_y = corner.y + y * *out_k;
    return TRUE;
}

// Its place in the band.
static BOOL find_home(void) { return at.w > 0 && find_place(at.window, at.x, at.y, &goal_x, &goal_y, &k); }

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

static void show(double before) { show_face(&face, window, goal_x, goal_y, k, &move, before); }

static void go_on(void) {
    double t = now(), before = move.seen;
    // Nobody wants it any more.
    if (is_late(&up_at, t) && doing == BD_TAB_HANGS) turn_to(BD_TAB_HOME);
    aim();
    bd_tab_step(&move, t, doing != BD_TAB_HOME, doing != BD_TAB_HANGS, bd_is_calm());
    if (move.seen > 0) show(before);
    else hide();
}

// ---------------------------------------------------------------- where a window would become one

static struct {
    HWND window;
    BOOL shows;
    Face face;
    BdTabMove move;
    BdHome home;
    int32_t place;           // which one of those there
    double goal_x, goal_y, k; // where that is, as above
    BOOL goes;               // nobody holds a window there any more
    double up_at;            // as above
    HWND strip;              // what comes up under it where there is none
    Canvas bar;
    double bar_k, bar_wide;  // pixels in a point of that, and how wide it is in points
} hint;

// The program draws its own, but not while the system moves a window. As much of it is there as the tab has come up.
static void show_strip(void) {
    const BdHome *h = &hint.home;
    HWND w = bd_window_at(h->home);
    double up = fmax(0, fmin(h->rise - hint.move.y, h->rise)), x, y, k;
    RECT r;
    if (!h->rise || !hint.strip || !w || !GetClientRect(w, &r) || !find_place(h->home, h->left, h->top + h->high - up, &x, &y, &k)) return;
    double wide = h->wide ? h->wide : r.right / k;
    if (!hint.bar.bits || hint.bar_k != k || hint.bar_wide != wide) {
        if (!open_canvas(&hint.bar, wide, h->rise, k)) return;
        bd_strip_paint(hint.bar.bits, hint.bar.w, hint.bar.h, k);
        hint.bar_k = k, hint.bar_wide = wide;
    }
    BLENDFUNCTION how = {.BlendOp = AC_SRC_OVER, .SourceConstantAlpha = (BYTE)lround(255 * (hint.goes ? bd_tab_seen(&hint.move) : 1)), .AlphaFormat = AC_SRC_ALPHA};
    SIZE size = {hint.bar.w, (LONG)fmax(1, fmin(lround(up * k), hint.bar.h))};
    UpdateLayeredWindow(hint.strip, NULL, &(POINT){(LONG)lround(x), (LONG)lround(y)}, &size, hint.bar.dc, &(POINT){0, 0}, 0, &how, ULW_ALPHA);
}

// Answers whether that window is still there to see.
static BOOL show_hint(double before) {
    if (!find_place(hint.home.home, hint.home.x + hint.place * hint.home.step, hint.home.y, &hint.goal_x, &hint.goal_y, &hint.k)) return FALSE;
    show_face(&hint.face, hint.window, hint.goal_x, hint.goal_y, hint.k, &hint.move, before);
    show_strip();
    return TRUE;
}

static void go_on_hint(void) {
    double t = now(), before = hint.move.seen;
    // Let go there, it stays until the tab is there, but not if none comes.
    if (is_late(&hint.up_at, t)) hint.goes = TRUE;
    bd_tab_step_hint(&hint.move, t, hint.goes, bd_is_calm());
    if ((hint.move.seen > 0 || !hint.goes) && show_hint(before)) return;
    hint.shows = FALSE;
    KillTimer(hint.window, 1);
    ShowWindow(hint.window, SW_HIDE);
    if (hint.strip) ShowWindow(hint.strip, SW_HIDE);
}

// ---------------------------------------------------------------- their windows

static LRESULT CALLBACK on_tab(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER) {
        if (w == hint.window) go_on_hint();
        else go_on();
        return 0;
    }
    if (msg == WM_NCDESTROY && w == hint.strip) hint.strip = NULL;
    else if (msg == WM_NCDESTROY && w == hint.window) hint.window = NULL, hint.shows = FALSE;
    else if (msg == WM_NCDESTROY) window = NULL, shows = FALSE;
    return DefWindowProcW(w, msg, wp, lp);
}

static BOOL open_window(HWND *out) {
    if (*out) return TRUE;
    WNDCLASSW c = {.lpfnWndProc = on_tab, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BloodDeskTab"};
    RegisterClassW(&c);
    *out = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, c.hInstance, NULL);
    return *out != NULL;
}

static void bring_up(HWND w) {
    SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(w, 1, 10, NULL);
}

int32_t bd_tab_hint(const BdHome *home, const WCHAR *title, double x) {
    int32_t place = bd_tab_place(x, home->x, home->step, home->tabs);
    double to_x, to_y, k;
    if (!open_window(&hint.window) || !find_place(home->home, home->x + place * home->step, home->y, &to_x, &to_y, &k)) return place;
    dress(&hint.face, title, (BdTab){.wide = home->w, .live = home->live != 0, .shell = home->shell != 0, .hint = 1, .minutes = home->w < BD_TAB_MIN ? -1 : home->minutes});
    BOOL comes = !hint.shows;
    // It comes up together with the strip, and from one place to another it slides.
    if (comes) hint.move = (BdTabMove){.y = (double)home->rise - home->there, .lift = 1, .at = now()};
    else if (place != hint.place || home->home != hint.home.home) bd_tab_turn(&hint.move, (hint.goal_x + hint.move.x * hint.k - to_x) / k, (hint.goal_y + hint.move.y * hint.k - to_y) / k);
    hint.home = *home, hint.place = place, hint.goal_x = to_x, hint.goal_y = to_y, hint.k = k, hint.goes = FALSE, hint.up_at = 0;
    if (!comes) return place;
    hint.shows = TRUE;
    if (home->rise) open_window(&hint.strip);
    show_hint(-1);
    // The window that is held there would hide it.
    if (home->rise && hint.strip) SetWindowPos(hint.strip, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    bring_up(hint.window);
    return place;
}

void bd_tab_unhint(void) { hint.goes = TRUE; }

uint32_t bd_tab(uint32_t what, const BdTabAt *to, const uint8_t *text, size_t len) {
    WCHAR called[BD_TITLE_MAX] = {0};
    // One that is too long for this is too long for the tab as well.
    MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)(len < 255 ? len : 255), called, ARRAYSIZE(called) - 1);
    double t = now();
    BOOL late = is_late(&up_at, t) && what == BD_TAB_HANGS, comes = what == BD_TAB_HANGS && !shows;
    // Where it leaves from is where it was seen last.
    if (comes) {
        if (!is_held() || !open_window(&window)) return !late;
        doing = BD_TAB_HOME;
        move = (BdTabMove){.seen = 1, .at = t};
        if (!find_home()) {
            at = *to;
            find_mouse();
        }
        face.scale = 0;
    }
    dress(&face, called, (BdTab){.wide = bd_tab_wide(to->w), .live = to->live != 0, .shell = to->shell != 0, .minutes = to->minutes});
    at = *to;
    if (what != doing) turn_to(what);
    if (comes) {
        shows = TRUE;
        show(0);
        bring_up(window);
    } else if (shows) go_on(); // more often than the timer
    return !late;
}
