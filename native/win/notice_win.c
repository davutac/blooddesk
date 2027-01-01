// Windows: says who came or left, in pills at the bottom of the screen. bd_notice.h says how that looks.
//
// One thread shows them, each in a window of its own. These take neither clicks nor the keyboard.
#include "../bd.h"
#include "../bd_notice.h"
#include "bd_canvas.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <wtsapi32.h>

typedef struct {
    HWND window;
    Canvas canvas, words; // the picture of it, and of the words
    BdNoticeText text;
    double k;             // pixels in a point
    int left, top;        // of the canvas, on the screen, for the newest one
    BdNoticeTime time;
    BOOL rests;           // and its picture shows that
} Pill;

static Pill all[BD_NOTICE_MAX]; // the oldest first. Only the thread uses these
static int count;

static SRWLOCK lock = SRWLOCK_INIT; // guards the line, and the room
static BdNewsLine line;
static double room; // for the cards below them
static HANDLE wake; // something was added to the line, or the room is another one

// ---------------------------------------------------------------- the picture

static HFONT font_of(double k, int weight) { return CreateFontW(-(int)lround(BD_NOTICE_SIZE * k), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); }

static int width_of(HDC dc, HFONT font, const WCHAR *text) {
    SIZE size = {0};
    HGDIOBJ was = SelectObject(dc, font);
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &size);
    SelectObject(dc, was);
    return size.cx;
}

static BOOL draw_text(Pill *p, const BdNews *n) {
    WCHAR name[256] = {0}, words[65] = L" ";
    MultiByteToWideChar(CP_UTF8, 0, n->name, -1, name, ARRAYSIZE(name));
    MultiByteToWideChar(CP_UTF8, 0, n->words, -1, words + 1, ARRAYSIZE(words) - 1);
    HFONT strong = font_of(p->k, FW_SEMIBOLD), plain = font_of(p->k, FW_NORMAL);
    HDC dc = CreateCompatibleDC(NULL);
    int name_w = width_of(dc, strong, name), most = (int)lround(BD_NOTICE_NAME_MAX * p->k), words_w = width_of(dc, plain, words);
    DeleteDC(dc);
    if (name_w > most) name_w = most;
    // A letter may reach a little beyond its own width.
    BOOL ok = open_canvas(&p->words, (name_w + words_w) / p->k + 2, BD_NOTICE_H, p->k);
    p->text = (BdNoticeText){p->words.bits, p->words.w, p->words.h, name_w, BD_NOTICE_TEXT_X + (name_w + words_w) / p->k + BD_NOTICE_PAD, n->came != 0};
    if (ok) {
        RECT a = {0, 0, name_w, p->words.h}, b = {name_w, 0, p->words.w, p->words.h};
        HGDIOBJ was = SelectObject(p->words.dc, strong);
        SetTextColor(p->words.dc, 0xFFFFFF);
        SetBkMode(p->words.dc, TRANSPARENT);
        DrawTextW(p->words.dc, name, -1, &a, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(p->words.dc, plain);
        DrawTextW(p->words.dc, words, -1, &b, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        GdiFlush();
        SelectObject(p->words.dc, was);
    }
    DeleteObject(strong);
    DeleteObject(plain);
    return ok;
}

// Shows it as it is now. Answers what bd_notice_step does.
static int move_on(Pill *p, double now, int newer, double above, BOOL crowded) {
    int calm = bd_is_calm(), how = bd_notice_step(&p->time, now, newer, above, crowded, calm);
    BOOL rests = bd_notice_rests(&p->time, now);
    BdNoticeLook l = bd_notice_now(&p->time, now, calm);
    if (!rests || !p->rests) bd_notice_paint(p->canvas.bits, p->canvas.w, p->canvas.h, p->k, &p->text, l);
    p->rests = rests;
    show_canvas(p->window, &p->canvas, p->left, p->top - (int)lround(p->time.up * p->k), l.seen);
    return how;
}

// ---------------------------------------------------------------- the stack

// The lock screen, the sign-in screen and prompts for an administrator cover the desktop.
BOOL bd_desktop_shows(void) {
    WCHAR name[64] = {0};
    HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!d) return FALSE;
    GetUserObjectInformationW(d, UOI_NAME, name, sizeof name - sizeof *name, NULL);
    CloseDesktop(d);
    if (_wcsicmp(name, L"Default")) return FALSE;
    // The picture of the lock screen is on the same desktop as everything else.
    WTSINFOEXW *about = NULL;
    DWORD n = 0;
    BOOL locked = FALSE;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, (LPWSTR *)&about, &n) && about)
        locked = about->Level == 1 && about->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
    if (about) WTSFreeMemory(about);
    return !locked;
}

static double now(void) {
    LARGE_INTEGER t, per_second;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&per_second);
    return (double)t.QuadPart / (double)per_second.QuadPart;
}

static void hear(void) {
    for (MSG m; PeekMessageW(&m, NULL, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

// Until something was added to the line, or for that many ms.
static void rest(DWORD ms) {
    MsgWaitForMultipleObjects(1, &wake, FALSE, ms, QS_ALLINPUT);
    hear();
}

static int waiting(void) {
    AcquireSRWLockShared(&lock);
    int n = line.count;
    ReleaseSRWLockShared(&lock);
    return n;
}

static double room_now(void) {
    AcquireSRWLockShared(&lock);
    double r = room;
    ReleaseSRWLockShared(&lock);
    return r;
}

static void drop(Pill *p) {
    if (p->window) DestroyWindow(p->window);
    drop_canvas(&p->canvas);
    drop_canvas(&p->words);
}

// Adds the next one at the bottom.
static void add_next(double now) {
    static HMONITOR on;
    BdNews n;
    AcquireSRWLockExclusive(&lock);
    BOOL any = bd_news_next(&line, &n);
    ReleaseSRWLockExclusive(&lock);
    if (!any) return;
    // The screen that is being used, but never two at once.
    MONITORINFO about = {.cbSize = sizeof about};
    if (!count || !GetMonitorInfoW(on, &about)) on = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    UINT x_dpi = 96, y_dpi = 96;
    if (!GetMonitorInfoW(on, &about)) return;
    GetDpiForMonitor(on, MDT_EFFECTIVE_DPI, &x_dpi, &y_dpi);
    Pill p = {.k = x_dpi / 96.0, .time = {.came = now, .at = now, .up = room_now()}};
    if (draw_text(&p, &n) && open_canvas(&p.canvas, bd_notice_wide(&p.text), bd_notice_high(), p.k)) {
        p.left = (about.rcWork.left + about.rcWork.right - p.canvas.w) / 2;
        p.top = about.rcWork.bottom - (int)lround((BD_NOTICE_LOW - BD_NOTICE_BELOW) * p.k) - p.canvas.h;
        p.window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"BloodDeskNotice", L"", WS_POPUP, p.left, p.top, 1, 1, NULL, NULL, GetModuleHandleW(NULL), NULL);
    }
    if (!p.window) {
        drop(&p);
        return;
    }
    SetWindowPos(p.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    all[count++] = p;
}

static DWORD WINAPI run(void *unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW c = {.lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BloodDeskNotice"};
    RegisterClassW(&c);
    for (;;) {
        double t = now(), next = INFINITY, above = room_now();
        BOOL moves = FALSE, hidden = FALSE;
        if (waiting() && bd_notice_may_come(count, count ? all[count - 1].time.came : 0, t)) {
            hidden = !bd_desktop_shows();
            if (!hidden) add_next(t);
        }
        int more = waiting();
        BOOL crowded = more && count == BD_NOTICE_MAX;
        for (int i = 0; i < count;) {
            BOOL first = crowded && !i;
            int how = move_on(&all[i], t, count - 1 - i, above, first);
            if (!how) {
                drop(&all[i]);
                memmove(&all[i], &all[i + 1], (size_t)(--count - i) * sizeof *all);
                moves = TRUE;
                continue;
            }
            moves |= how == 2;
            next = fmin(next, bd_notice_end(&all[i].time, first));
            i++;
        }
        hear();
        // One that waits for room is looked after by the oldest, and one that waits for its moment by the frames.
        if (!moves && !(more && !hidden && count < BD_NOTICE_MAX)) {
            if (hidden) next = fmin(next, t + 1);
            rest(next < INFINITY ? (DWORD)(fmax(next - now(), 0) * 1000) + 1 : INFINITE);
            continue;
        }
        // Until the screen shows the next picture. Without a screen that may be at once.
        ULONGLONG since = GetTickCount64();
        if (FAILED(DwmFlush()) || GetTickCount64() == since) Sleep(5);
    }
}

// Only the thread that hears the visitors calls this.
void bd_notice(uint32_t who, uint32_t came, const uint8_t *name, size_t name_len, const uint8_t *words, size_t words_len) {
    static HANDLE thread;
    BdNews n = bd_news_of(who, came, name, name_len, words, words_len);
    AcquireSRWLockExclusive(&lock);
    bd_news_add(&line, &n);
    if (!wake) wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    ReleaseSRWLockExclusive(&lock);
    if (wake && !thread) thread = CreateThread(NULL, 0, run, NULL, 0, NULL);
    if (wake) SetEvent(wake);
}

void bd_notice_room(double points) {
    AcquireSRWLockExclusive(&lock);
    room = fmax(0, fmin(points, BD_NOTICE_ROOM));
    // Without it there are no pills yet that could make room.
    if (wake) SetEvent(wake);
    ReleaseSRWLockExclusive(&lock);
}
