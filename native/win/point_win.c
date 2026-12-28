// Windows: shows where visitors point. bd_point.h says how that looks.
//
// The windows let every click through, so that whoever sits here can click what is under them at once. One
// thread has them all.
#include "../bd_point.h"
#include "bd_canvas.h"
#include "bd_helper.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <stdlib.h>

enum { ASK = WM_APP, MOVED, CLICKED }; // to `hub`
enum { STAY = 1 };                     // a timer

typedef struct {
    uint32_t who; // 0: nobody
    HWND window;
    Canvas canvas, name; // the picture of it, and of the box with the name, which stays the same
    double k;            // pixels in a point
    BdPointer p;         // in points from the top left of all screens
    uint32_t color;
    double seen; // how visible it is, from 0 to 1
    BOOL going, moves;
} Shown;

typedef struct {
    uint32_t who, what, color;
    POINT tip;
    RECT screen;
    WCHAR name[128];
} Ask;

static Shown all[BD_POINT_MAX]; // only the thread uses these
static HWND volatile hub;
static LARGE_INTEGER per_second;
static SRWLOCK lock = SRWLOCK_INIT; // guards these
static Ask moves[BD_POINT_MAX];     // on their way. More come than anyone could see

static int larger(int a, int b) { return a > b ? a : b; }
static int smaller(int a, int b) { return a < b ? a : b; }

// How far a place, counted from the tip, is from the edge of the arrow. Inside it is less than 0.
static double from_arrow(double x, double y) {
    double d = x * x + y * y, side = 1;
    for (int i = 0, j = 3; i < 4; j = i++) {
        double ex = BD_ARROW[j][0] - BD_ARROW[i][0], ey = BD_ARROW[j][1] - BD_ARROW[i][1];
        double wx = x - BD_ARROW[i][0], wy = y - BD_ARROW[i][1], t = clamp((wx * ex + wy * ey) / (ex * ex + ey * ey));
        double bx = wx - ex * t, by = wy - ey * t;
        d = fmin(d, bx * bx + by * by);
        BOOL a = y >= BD_ARROW[i][1], b = y < BD_ARROW[j][1], c = ex * wy > ey * wx;
        if ((a && b && c) || (!a && !b && !c)) side = -side;
    }
    return side * sqrt(d) - BD_POINT_ROUND;
}

// The same for a box with the name that starts at 0, 0.
static double from_name(double w, double x, double y) { return from_box(x - w / 2, y - BD_NAME_H / 2, w, BD_NAME_H, BD_NAME_ROUND); }

static double shadow(double from) {
    double dark = clamp(1 - from / 5);
    return 0.3 * dark * dark;
}

static void split(uint32_t pixel, double rgba[4]) {
    for (int i = 0; i < 4; i++) rgba[i] = pixel >> (i < 3 ? 16 - 8 * i : 24) & 255;
}

static HFONT font_of(double k) { return CreateFontW(-(int)lround(BD_NAME_SIZE * k), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); }

// The box with the name, BD_POINT_AIR inside its canvas.
static void draw_name(Shown *s, const WCHAR *text) {
    double k = s->k, w = s->p.name_w, air = BD_POINT_AIR;
    Canvas *c = &s->name;
    if (!open_canvas(c, w + 2 * air, BD_NAME_H + 2 * air, k)) return;
    // First the letters, white on black: how white tells how much of a pixel they cover.
    HFONT font = font_of(k), was = SelectObject(c->dc, font);
    RECT box = {(LONG)lround((air + BD_NAME_PAD) * k), (LONG)lround(air * k), (LONG)ceil((air + w - BD_NAME_PAD) * k) + 1, (LONG)lround((air + BD_NAME_H) * k)};
    SetTextColor(c->dc, 0xFFFFFF);
    SetBkMode(c->dc, TRANSPARENT);
    DrawTextW(c->dc, text, -1, &box, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    GdiFlush();
    SelectObject(c->dc, was);
    DeleteObject(font);
    for (int j = 0; j < c->h; j++)
        for (int i = 0; i < c->w; i++) {
            uint32_t *to = &c->bits[j * c->w + i];
            double x = (i + 0.5) / k - air, y = (j + 0.5) / k - air, on = clamp(0.5 - from_name(w, x, y) * k), rgba[4] = {0};
            lay(rgba, 0, shadow(from_name(w, x, y - 1)));
            lay(rgba, s->color, on);
            lay(rgba, BD_POINT_INK, on * (*to >> 8 & 255) / 255);
            *to = join(rgba);
        }
}

// The tip is in the middle of the canvas, give or take a pixel. Only little of it has to be drawn anew.
static void present(Shown *s) {
    const BdPointer *p = &s->p;
    Canvas *c = &s->canvas, *n = &s->name;
    if (!c->bits || !n->bits) return;
    double k = s->k, x = p->x.at * k, y = p->y.at * k, name_x, name_y, m[4];
    bd_point_name(p, &name_x, &name_y);
    bd_point_bend(p, m);
    double all_of_it = m[0] * m[3] - m[1] * m[2];
    if (!s->moves) x = round(x), y = round(y);
    int left = (int)floor(x) - c->w / 2, top = (int)floor(y) - c->h / 2;
    x -= left, y -= top;
    memset(c->bits, 0, (size_t)c->w * (size_t)c->h * 4);
    int nx = (int)lround(x + (name_x - BD_POINT_AIR) * k), ny = (int)lround(y + (name_y - BD_POINT_AIR) * k);
    for (int j = larger(0, -ny); j < n->h && ny + j < c->h; j++) {
        int from = larger(0, -nx), to = smaller(n->w, c->w - nx);
        if (to > from) memcpy(&c->bits[(ny + j) * c->w + nx + from], &n->bits[j * n->w + from], (size_t)(to - from) * 4);
    }
    int reach = (int)ceil(bd_point_arrow() * k);
    for (int j = larger(0, (int)y - reach); j < smaller(c->h, (int)y + reach); j++)
        for (int i = larger(0, (int)x - reach); i < smaller(c->w, (int)x + reach); i++) {
            double ax = (i + 0.5 - x) / k, ay = (j + 0.5 - y) / k, u = (ax * m[3] - ay * m[1]) / all_of_it, v = (ay * m[0] - ax * m[2]) / all_of_it;
            double arrow = from_arrow(u, v), dark = shadow(arrow - BD_POINT_LINE), rgba[4];
            if (dark <= 0) continue;
            uint32_t *to = &c->bits[j * c->w + i];
            split(*to, rgba);
            lay(rgba, 0, dark);
            lay(rgba, 0xFFFFFF, clamp(0.5 - (arrow - BD_POINT_LINE) * k));
            lay(rgba, s->color, clamp(0.5 - arrow * k));
            *to = join(rgba);
        }
    show_canvas(s->window, c, left, top, s->seen);
}

static void drop(Shown *s) {
    if (s->window) DestroyWindow(s->window);
    drop_canvas(&s->canvas);
    drop_canvas(&s->name);
    *s = (Shown){0};
}

static void put(Shown *s, POINT tip, RECT screen, BOOL at_once) {
    bd_point_aim(&s->p, tip.x / s->k, tip.y / s->k, (screen.right - tip.x) / s->k, (screen.bottom - tip.y) / s->k);
    s->moves = !at_once && !bd_is_calm();
    if (s->moves) return;
    bd_point_land(&s->p);
    present(s);
}

// Whether it changes from one moment to the next.
static BOOL is_busy(const Shown *s) { return s->who && (s->moves || (s->going ? s->seen > 0 : s->seen < 1)); }

// Shows all of them as they are `seconds` later.
static void go_on(double seconds) {
    for (int i = 0; i < BD_POINT_MAX; i++) {
        Shown *s = &all[i];
        if (!is_busy(s)) continue;
        if (s->moves) s->moves = bd_point_step(&s->p, seconds);
        s->seen = clamp(s->seen + (s->going ? -seconds / BD_POINT_OUT : seconds / BD_POINT_IN));
        if (s->going && s->seen <= 0) drop(s);
        else present(s);
    }
}

static Shown *shown_by(uint32_t who) {
    for (int i = 0; i < BD_POINT_MAX; i++)
        if (all[i].who == who) return &all[i];
    return NULL;
}

static void show(const Ask *a) {
    Shown *s = shown_by(a->who);
    if (a->what == BD_POINT_DOWN) {
        BOOL fresh = !s;
        if (!s && !(s = shown_by(0))) return;
        s->who = a->who;
        if (!s->window) s->window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"BloodDeskPoint", L"", WS_POPUP, a->tip.x, a->tip.y, 1, 1, NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (!s->window) return drop(s);
        SetWindowLongPtrW(s->window, GWLP_USERDATA, (LONG_PTR)s);
        KillTimer(s->window, STAY);
        UINT x_dpi = 96, y_dpi = 96;
        GetDpiForMonitor(MonitorFromPoint(a->tip, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x_dpi, &y_dpi);
        double k = x_dpi / 96.0;
        BOOL back = fresh || s->going || k != s->k;
        if (fresh || k != s->k) {
            s->k = k;
            s->color = a->color;
            SIZE size = {0};
            HDC dc = CreateCompatibleDC(NULL);
            HFONT font = font_of(k), was = SelectObject(dc, font);
            GetTextExtentPoint32W(dc, a->name, (int)wcslen(a->name), &size);
            SelectObject(dc, was);
            DeleteObject(font);
            DeleteDC(dc);
            s->p.name_w = fmin(ceil(size.cx / k), BD_NAME_MAX) + 2 * BD_NAME_PAD;
            draw_name(s, a->name);
            open_canvas(&s->canvas, 2 * bd_point_wide(s->p.name_w), 2 * bd_point_high(), k);
        }
        s->going = FALSE;
        put(s, a->tip, a->screen, back);
        // Another program may have come to the top since.
        SetWindowPos(s->window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        return;
    }
    // Someone here may have clicked it away. Then it stays away until the next click.
    if (!s || s->going) return;
    if (a->what == BD_POINT_GONE) {
        s->going = TRUE;
        return;
    }
    put(s, a->tip, a->screen, FALSE);
    if (a->what == BD_POINT_UP) SetTimer(s->window, STAY, BD_POINT_MS, NULL);
}

static LRESULT CALLBACK on_window(HWND w, UINT what, WPARAM a, LPARAM b) {
    Shown *s = (Shown *)GetWindowLongPtrW(w, GWLP_USERDATA);
    if (what == ASK) {
        show((const Ask *)b);
        free((void *)b);
        return 0;
    }
    if (what == MOVED) {
        AcquireSRWLockExclusive(&lock);
        Ask last = moves[a];
        moves[a].who = 0;
        ReleaseSRWLockExclusive(&lock);
        show(&last);
        return 0;
    }
    if (what == CLICKED) {
        for (int i = 0; i < BD_POINT_MAX; i++)
            if (all[i].who && !all[i].going && bd_point_hit(&all[i].p, (int)a / all[i].k, (int)b / all[i].k)) all[i].going = TRUE;
        return 0;
    }
    if (what == WM_TIMER && s && a == STAY) {
        KillTimer(w, STAY);
        s->going = TRUE;
        return 0;
    }
    return DefWindowProcW(w, what, a, b);
}

static DWORD WINAPI run(void *ready) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW c = {.lpfnWndProc = on_window, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BloodDeskPoint"};
    RegisterClassW(&c);
    HWND w = CreateWindowExW(0, c.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, c.hInstance, NULL);
    hub = w;
    SetEvent(ready);
    QueryPerformanceFrequency(&per_second);
    LARGE_INTEGER before = {0}, now;
    BOOL was_busy = FALSE;
    for (MSG m; w;) {
        BOOL busy = FALSE;
        for (int i = 0; i < BD_POINT_MAX; i++) busy |= is_busy(&all[i]);
        // While nothing changes, only a message can change that.
        if (!busy && GetMessageW(&m, NULL, 0, 0) <= 0) break;
        if (!busy) DispatchMessageW(&m);
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        QueryPerformanceCounter(&now);
        double gone = (double)(now.QuadPart - before.QuadPart) / (double)per_second.QuadPart;
        before = now;
        if (!busy) {
            was_busy = FALSE;
            continue;
        }
        // After a pause the time since then counts for nothing.
        go_on(was_busy ? gone : 0.008);
        was_busy = TRUE;
        // Until the screen shows the next picture. Without a screen that may be at once.
        ULONGLONG since = GetTickCount64();
        if (FAILED(DwmFlush()) || GetTickCount64() == since) Sleep(5);
    }
    return 0;
}

// Only the thread that hears the visitors calls this.
void bd_point(uint32_t who, uint32_t what, uint32_t x, uint32_t y, uint32_t color, const uint8_t *name, size_t len) {
    Ask a = {.who = who, .what = what, .color = color};
    if (!who || (!bd_shared_place((int32_t)x, (int32_t)y, &a.tip, &a.screen) && what != BD_POINT_GONE)) return;
    if (!hub) {
        if (what != BD_POINT_DOWN) return;
        HANDLE ready = CreateEventW(NULL, FALSE, FALSE, NULL), t = ready ? CreateThread(NULL, 0, run, ready, 0, NULL) : NULL;
        if (t) WaitForSingleObject(ready, INFINITE), CloseHandle(t);
        if (ready) CloseHandle(ready);
        if (!hub) return;
    }
    if (what == BD_POINT_MOVE) {
        int mine = -1, empty = -1;
        AcquireSRWLockExclusive(&lock);
        for (int i = 0; i < BD_POINT_MAX; i++) {
            if (moves[i].who == who) mine = i;
            if (!moves[i].who) empty = i;
        }
        int at = mine >= 0 ? mine : empty;
        if (at >= 0) moves[at] = a;
        ReleaseSRWLockExclusive(&lock);
        if (mine < 0 && at >= 0) PostMessageW(hub, MOVED, (WPARAM)at, 0);
        return;
    }
    int n = len && len < 1000 ? MultiByteToWideChar(CP_UTF8, 0, (const char *)name, (int)len, a.name, ARRAYSIZE(a.name) - 1) : 0;
    a.name[n < 0 ? 0 : n] = 0;
    Ask *mine = malloc(sizeof a);
    if (!mine) return;
    *mine = a;
    if (!PostMessageW(hub, ASK, 0, (LPARAM)mine)) free(mine);
}

void bd_point_clicked(POINT at) {
    if (hub) PostMessageW(hub, CLICKED, (WPARAM)at.x, at.y);
}
