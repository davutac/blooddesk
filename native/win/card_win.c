// Windows: the cards that say how files are on their way, or ask whether they or a visitor may come.
// bd_card.h says how they look and how they move.
//
// One thread shows them. Each has two windows. Its picture lets every click through, because the shadow reaches far over
// what lies around the card. The other one has just the shape of the card, nobody sees it, and it takes the mouse.
#include "../bd_card.h"
#include "../bd_queue.h"
#include "bd_canvas.h"
#include <dwmapi.h>
#include <ole2.h>
#include <shellscalingapi.h>
#include <shlobj.h>

#define MANY 16        // cards at once. More of them wait, questions only for other questions, and whoever wants to come in for nothing
#define TOO_SOON 0.45  // nobody can have read it by then, so a click was meant for what was there before

typedef struct {
    HWND picture, hand;
    Canvas canvas, words;
    BdCardNews news;
    BdCardPlan plan;
    BdCardTime time;
    double k, wide;    // pixels in a point, and how wide its picture is, in points
    BdCardGoal goal;   // where it belongs
    int place;         // how many are in front of it, or -1 as long as nobody knows
    double moved;      // when it got to belong somewhere else
    RECT box;          // where the window is that takes the mouse
    int over, down;    // the button under the mouse, and the one that was pressed, or -1
    BOOL fresh;        // its words are new, so all of its picture is
    int x, y;          // where its picture is on the screen
    double seen;
} Card;

static Card all[MANY]; // the oldest first. Only the thread uses these
static int count;
static RECT room;      // what the screen they are on leaves for windows
static double scale = 1; // and pixels in a point, there
static BOOL is_open;   // the mouse is over them
static BdCardSpot spot; // where they are on it

// What Blood said last about each parcel.
typedef struct News {
    struct News *next;
    BdCardNews news;
    BOOL fresh;        // the thread has yet to hear of it
    BOOL choosing;     // someone looks for a folder
} News;

static SRWLOCK lock = SRWLOCK_INIT; // guards these three
static News *told;     // the oldest first
static uint32_t where = BD_CARDS_BOTTOM; // as someone wants it
static HANDLE wake;    // something was said

static double now(void) {
    LARGE_INTEGER t, per_second;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&per_second);
    return (double)t.QuadPart / (double)per_second.QuadPart;
}

// With the lock held.
static News *news_of(uint32_t parcel) {
    News *n = told;
    while (n && n->news.parcel != parcel) n = n->next;
    return n;
}

// Raises what someone wants, unless the card says something else by now.
static void say(uint32_t parcel, uint32_t card, uint32_t what, const char *path) {
    AcquireSRWLockShared(&lock);
    const News *n = news_of(parcel);
    if (n && n->news.what == card) bd_push(&bd_queues[bd_files_side(parcel)], (BdEvent){.kind = BD_PARCEL, .a = parcel, .b = what}, path, path ? strlen(path) : 0);
    ReleaseSRWLockShared(&lock);
}

// ---------------------------------------------------------------- another folder

static thread_local IFileOpenDialog *open_dialog;
static thread_local uint32_t asked_for;

static void CALLBACK look_after(HWND w, UINT msg, UINT_PTR id, DWORD ms) {
    (void)w, (void)msg, (void)id, (void)ms;
    IOleWindow *it = NULL;
    HWND its = NULL;
    AcquireSRWLockShared(&lock);
    const News *n = news_of(asked_for);
    BOOL asks = n && n->news.what == BD_CARD_ASKS;
    ReleaseSRWLockShared(&lock);
    // Nobody waits for the answer any more. Its own Close works only from inside one of its events, and says it did anyway.
    if (asks || FAILED(IFileOpenDialog_QueryInterface(open_dialog, &IID_IOleWindow, (void **)&it))) return;
    // One that shows a question of its own is not enabled. That one goes first, by whoever sits there.
    if (SUCCEEDED(IOleWindow_GetWindow(it, &its)) && its && IsWindowEnabled(its)) PostMessageW(its, WM_CLOSE, 0, 0);
    IOleWindow_Release(it);
}

static void ask_folder(uint32_t parcel, const WCHAR *title) {
    IShellItem *start = NULL, *folder = NULL;
    WCHAR *path = NULL;
    FILEOPENDIALOGOPTIONS how = 0;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&open_dialog))) return;
    asked_for = parcel;
    IFileOpenDialog_GetOptions(open_dialog, &how);
    IFileOpenDialog_SetOptions(open_dialog, how | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    IFileOpenDialog_SetTitle(open_dialog, title);
    IFileOpenDialog_SetOkButtonLabel(open_dialog, L"Save Here");
    if (SUCCEEDED(SHGetKnownFolderItem(&FOLDERID_Downloads, 0, NULL, &IID_IShellItem, (void **)&start))) {
        IFileOpenDialog_SetFolder(open_dialog, start);
        IShellItem_Release(start);
    }
    UINT_PTR timer = SetTimer(NULL, 0, 200, look_after);
    HRESULT r = IFileOpenDialog_Show(open_dialog, NULL);
    KillTimer(NULL, timer);
    if (SUCCEEDED(r) && SUCCEEDED(IFileOpenDialog_GetResult(open_dialog, &folder))) {
        if (SUCCEEDED(IShellItem_GetDisplayName(folder, SIGDN_FILESYSPATH, &path))) {
            // A name that is no UTF-16 would become that of another folder.
            int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, NULL, 0, NULL, NULL);
            char *text = n > 1 ? malloc((size_t)n) : NULL;
            if (text && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, text, n, NULL, NULL)) say(parcel, BD_CARD_ASKS, BD_PARCEL_ACCEPTED, text);
            free(text);
            CoTaskMemFree(path);
        }
        IShellItem_Release(folder);
    }
    IFileOpenDialog_Release(open_dialog);
}

static DWORD WINAPI choose(void *its) {
    uint32_t parcel = (uint32_t)(uintptr_t)its;
    WCHAR title[300] = L"Where to put ";
    size_t at = wcslen(title);
    AcquireSRWLockShared(&lock);
    News *n = news_of(parcel);
    if (n) MultiByteToWideChar(CP_UTF8, 0, n->news.lines[0], -1, title + at, (int)(ARRAYSIZE(title) - at));
    ReleaseSRWLockShared(&lock);
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (n && SUCCEEDED(OleInitialize(NULL))) {
        ask_folder(parcel, title);
        OleUninitialize();
    }
    AcquireSRWLockExclusive(&lock);
    n = news_of(parcel);
    if (n) n->choosing = FALSE;
    ReleaseSRWLockExclusive(&lock);
    return 0;
}

static void start_choosing(uint32_t parcel) {
    AcquireSRWLockExclusive(&lock);
    News *n = news_of(parcel);
    if (n && !n->choosing && n->news.what == BD_CARD_ASKS) {
        HANDLE t = CreateThread(NULL, 0, choose, (void *)(uintptr_t)parcel, 0, NULL);
        n->choosing = t != NULL;
        if (t) CloseHandle(t);
    }
    ReleaseSRWLockExclusive(&lock);
}

static void click(const Card *c, int button) {
    uint32_t means = bd_card_means(c->news.what, button);
    char path[4 * MAX_PATH] = {0};
    if (!means) start_choosing(c->news.parcel);
    // Whoever has no such folder still gets to choose one.
    else if (means == BD_PARCEL_ACCEPTED && c->news.what == BD_CARD_ASKS && !bd_downloads((uint8_t *)path, sizeof path)) start_choosing(c->news.parcel);
    else say(c->news.parcel, c->news.what, means, *path ? path : NULL);
}

// ---------------------------------------------------------------- its words

static HFONT font_of(double k, double size, int weight) { return CreateFontW(-(int)lround(size * k), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); }

static int width_of(HDC dc, const WCHAR *text) {
    SIZE size = {0};
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &size);
    return size.cx;
}

// Leaves out as much of the middle as it takes. How a file's name ends says what it is.
static void shorten(HDC dc, WCHAR *text, int most) {
    WCHAR all_of_it[256];
    size_t len = wcslen(text);
    if (len >= ARRAYSIZE(all_of_it) || width_of(dc, text) <= most) return;
    memcpy(all_of_it, text, (len + 1) * sizeof *text);
    for (size_t keep = len - 1; keep; keep--) {
        size_t head = (keep + 1) / 2, tail = len - keep / 2;
        // Some characters are two units long.
        if (IS_HIGH_SURROGATE(all_of_it[head - 1])) head--;
        if (IS_LOW_SURROGATE(all_of_it[tail])) tail++;
        text[head] = 0x2026;
        memcpy(text + head + 1, all_of_it + tail, (len - tail + 1) * sizeof *text);
        if (width_of(dc, text) <= most) return;
    }
}

static void put(const Card *c, HFONT font, WCHAR *text, const BdCardBox *in, UINT how) {
    RECT box = {(int)lround(in->x * c->k), (int)lround(in->y * c->k), (int)lround((in->x + in->w) * c->k), (int)lround((in->y + in->h) * c->k)};
    HGDIOBJ was = SelectObject(c->words.dc, font);
    if (!how) shorten(c->words.dc, text, box.right - box.left);
    DrawTextW(c->words.dc, text, -1, &box, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | how);
    SelectObject(c->words.dc, was);
}

// Lays it out for what it says now and for the screen it is on, and writes its words.
static BOOL dress(Card *c) {
    WCHAR lines[BD_CARD_LINES][256] = {0}, percent[8] = {0};
    char digits[8];
    double wide[BD_CARD_BUTTONS] = {0}, k = scale;
    int buttons = c->news.count > 2 ? c->news.count - 2 : 0;
    HFONT title = font_of(k, BD_CARD_TITLE_SIZE, FW_SEMIBOLD), number = font_of(k, BD_CARD_PERCENT_SIZE, FW_SEMIBOLD), plain = font_of(k, BD_CARD_LINE_SIZE, FW_NORMAL), strong = font_of(k, BD_CARD_LINE_SIZE, FW_SEMIBOLD);
    HDC dc = CreateCompatibleDC(NULL);
    for (int i = 0; i < c->news.count; i++) MultiByteToWideChar(CP_UTF8, 0, c->news.lines[i], -1, lines[i], ARRAYSIZE(lines[i]));
    for (int i = 0; i < buttons; i++) {
        HGDIOBJ was = SelectObject(dc, i == buttons - 1 ? strong : plain);
        wide[i] = width_of(dc, lines[i + 2]) / k;
        SelectObject(dc, was);
    }
    DeleteDC(dc);
    c->plan = bd_card_plan(c->news.what, wide, buttons);
    // One that was a question is wider for a moment than what it becomes.
    double need = bd_card_wide(fmax(c->plan.w, c->time.w.at));
    BOOL ok = open_canvas(&c->words, c->plan.w, c->plan.h, k) && ((c->canvas.bits && c->k == k && c->wide >= need) || open_canvas(&c->canvas, need, bd_card_high(), k));
    if (ok) {
        c->k = k, c->wide = c->canvas.w / k, c->fresh = TRUE;
        SetTextColor(c->words.dc, 0xFFFFFF);
        SetBkMode(c->words.dc, TRANSPARENT);
        put(c, title, lines[0], &c->plan.title, 0);
        put(c, plain, lines[1], &c->plan.line, DT_END_ELLIPSIS);
        bd_card_percent(digits, c->news.share);
        for (int i = 0; digits[i]; i++) percent[i] = (WCHAR)digits[i];
        if (c->plan.percent.w > 0) put(c, number, c->news.what == BD_CARD_KNOCKS ? lines[BD_CARD_LINES - 1] : percent, &c->plan.percent, DT_RIGHT);
        for (int i = 0; c->news.what == BD_CARD_ASKS && i < c->plan.count; i++) put(c, i == c->plan.count - 1 ? strong : plain, lines[i + 2], &c->plan.buttons[i], DT_CENTER);
        GdiFlush();
        // For whoever has the screen read to them.
        WCHAR both[520];
        MultiByteToWideChar(CP_UTF8, 0, c->news.lines[0], -1, lines[0], ARRAYSIZE(lines[0]));
        wsprintfW(both, L"%s. %s", lines[0], lines[1]);
        if (c->hand) SetWindowTextW(c->hand, both);
        // The system owns the shape from then on.
        int w = (int)lround(c->plan.w * k), h = (int)lround(c->plan.h * k), round = (int)lround(2 * BD_CARD_ROUND * k);
        if (c->hand) SetWindowRgn(c->hand, CreateRoundRectRgn(0, 0, w + 1, h + 1, round, round), FALSE);
    }
    DeleteObject(title), DeleteObject(number), DeleteObject(plain), DeleteObject(strong);
    return ok;
}

// ---------------------------------------------------------------- the mouse

static Card *card_with(HWND hand) {
    for (int i = 0; i < count; i++)
        if (all[i].hand == hand) return &all[i];
    return NULL;
}

static LRESULT CALLBACK on_hand(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE; // the keyboard stays where it is
    Card *c = card_with(w);
    if (!c) return DefWindowProcW(w, msg, wp, lp);
    int at = bd_card_hit(c->news.what, &c->plan, (short)LOWORD(lp) / c->k, (short)HIWORD(lp) / c->k);
    switch (msg) {
        case WM_MOUSEMOVE:
            TrackMouseEvent(&(TRACKMOUSEEVENT){.cbSize = sizeof(TRACKMOUSEEVENT), .dwFlags = TME_LEAVE, .hwndTrack = w});
            // One that slides past the mouse was not meant.
            c->over = at, is_open |= !bd_card_slides(&c->time);
            return 0;
        case WM_MOUSELEAVE: c->over = -1; return 0;
        case WM_LBUTTONDOWN:
            c->over = at;
            // The second click of two would hit the cross, which is where the button was that the first one hit.
            if (at < 0 || c->time.left || now() < fmax(c->time.turned, c->moved) + TOO_SOON) return 0;
            c->down = at;
            SetCapture(w);
            return 0;
        case WM_LBUTTONUP: {
            int was = c->down;
            c->down = -1;
            if (GetCapture() == w) ReleaseCapture();
            // Whoever thinks better of it lets go elsewhere.
            if (was >= 0 && was == at && !c->time.left) click(c, at);
            return 0;
        }
        case WM_CAPTURECHANGED: c->down = -1; return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

// ---------------------------------------------------------------- the stack

static Card *card_of(uint32_t parcel) {
    for (int i = 0; i < count; i++)
        if (all[i].news.parcel == parcel && !all[i].time.left) return &all[i];
    return NULL;
}

static void drop(Card *c) {
    if (c->picture) DestroyWindow(c->picture);
    if (c->hand) DestroyWindow(c->hand);
    drop_canvas(&c->canvas);
    drop_canvas(&c->words);
}

// The screen they are on: the one with the pointer when the first of them comes. A visitor may give it another size.
static BOOL find_screen(void) {
    static HMONITOR on;
    MONITORINFO about = {.cbSize = sizeof about};
    UINT x_dpi = 96, y_dpi = 96;
    if (!count || !GetMonitorInfoW(on, &about)) {
        POINT at = {0};
        GetCursorPos(&at);
        on = MonitorFromPoint(at, MONITOR_DEFAULTTOPRIMARY);
        if (!GetMonitorInfoW(on, &about)) return FALSE;
    }
    GetDpiForMonitor(on, MDT_EFFECTIVE_DPI, &x_dpi, &y_dpi);
    room = about.rcWork, scale = x_dpi / 96.0;
    return TRUE;
}

// The same room in points.
static BdCardBox room_points(void) { return (BdCardBox){room.left / scale, room.top / scale, (room.right - room.left) / scale, (room.bottom - room.top) / scale}; }

// Has them go where someone wants them now.
static void find_spot(double t) {
    static uint32_t was = UINT32_MAX;
    BdCardBox in = room_points();
    AcquireSRWLockShared(&lock);
    uint32_t to = where;
    ReleaseSRWLockShared(&lock);
    if (to == was) return;
    for (int i = 0; i < count; i++) bd_card_go(&all[i].time, spot, bd_card_spot(to), &in), all[i].moved = t;
    was = to, spot = bd_card_spot(to), is_open = FALSE;
}

static void raise(const Card *c) {
    SetWindowPos(c->picture, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(c->hand, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// Says where each belongs, and how much room they take from the pills. Those that leave have none.
static void arrange(double t) {
    static double said;
    Card *stay[MANY];
    uint32_t what[MANY];
    const BdCardPlan *plans[MANY];
    BdCardGoal to[MANY] = {0};
    int order[MANY], n = 0;
    BOOL other = FALSE;
    for (int i = 0; i < count; i++)
        if (!all[i].time.left) stay[n] = &all[i], what[n] = all[i].news.what, plans[n++] = &all[i].plan;
    double up = bd_card_stack(what, plans, n, is_open, to, order);
    for (int i = 0; i < n; i++) {
        Card *c = stay[order[i]];
        if (c->place < 0 || c->goal.up != to[order[i]].up) c->moved = t;
        other |= c->place != i;
        c->goal = to[order[i]], c->place = i;
    }
    // One that leaves the front stays there until it is gone.
    for (int i = n - 1; other && i >= 0; i--) raise(stay[order[i]]);
    for (int i = 0; other && i < count; i++)
        if (all[i].time.left && !all[i].place) raise(&all[i]);
    up = bd_card_pushes(spot, up);
    if (up != said) bd_notice_room(said = up);
}

// Whether the mouse is still over them, or between two of them.
static BOOL is_under_mouse(void) {
    double high = 0, wide = 0;
    POINT at;
    if (!GetCursorPos(&at)) return FALSE;
    for (int i = 0; i < count; i++) {
        if (GetCapture() == all[i].hand) return TRUE;
        if (!all[i].time.left) high = fmax(high, all[i].goal.up + all[i].goal.h), wide = fmax(wide, all[i].goal.w);
    }
    BdCardBox in = room_points();
    return bd_card_near(spot, &in, wide, high, at.x / scale, at.y / scale);
}

static HWND open_window(const WCHAR *class, DWORD more) { return CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | more, class, L"", WS_POPUP, room.left, room.top, 1, 1, NULL, NULL, GetModuleHandleW(NULL), NULL); }

// Puts one on top of the others.
static void add(const BdCardNews *n, double t) {
    Card c = {.news = *n, .over = -1, .down = -1, .place = -1};
    if (!find_screen()) return;
    c.picture = open_window(L"BloodDeskCard", WS_EX_TRANSPARENT), c.hand = open_window(L"BloodDeskCardHand", 0);
    // Windows takes no clicks for a window that cannot be seen at all.
    if (!c.picture || !c.hand || !SetLayeredWindowAttributes(c.hand, 0, 1, LWA_ALPHA) || !dress(&c)) {
        drop(&c);
        return;
    }
    all[count++] = c;
    arrange(t);
    Card *mine = &all[count - 1];
    mine->time = bd_card_begin(&mine->plan, t, mine->goal.up, n->share);
    mine->time.pinned = spot.hangs;
    mine->time.deep.at = mine->goal.deep, mine->time.w.at = mine->goal.w, mine->time.h.at = mine->goal.h, mine->time.reach.at = mine->goal.reach;
}

static void turn(Card *c, const BdCardNews *n, double t) {
    BOOL other = n->what != c->news.what;
    c->news = *n;
    if (other) {
        c->time.turned = t;
        // Its buttons are other ones now.
        c->over = c->down = -1;
        if (GetCapture() == c->hand) ReleaseCapture();
    }
    if (!dress(c)) c->time.left = t;
}

// Whether something is said about a parcel without a card.
static BOOL is_awaited(void) {
    BOOL any = FALSE;
    AcquireSRWLockShared(&lock);
    for (const News *n = told; n && !any; n = n->next) any = n->fresh && n->news.what != BD_CARD_GONE && !card_of(n->news.parcel);
    ReleaseSRWLockShared(&lock);
    return any;
}

// The one that makes room for a question of that kind, or -1: the oldest that asks nothing, as someone waits for the answer to
// the others. Whoever wants to come in does not wait for files, though. There is only one of those at a time.
static int least(uint32_t what) {
    for (int i = 0; i < count; i++)
        if (!bd_card_is_question(all[i].news.what)) return i;
    for (int i = 0; what == BD_CARD_KNOCKS && i < count; i++)
        if (all[i].news.what == BD_CARD_ASKS) return i;
    return -1;
}

static BOOL next_news(BdCardNews *out, BOOL may_come) {
    BOOL any = FALSE;
    AcquireSRWLockExclusive(&lock);
    for (News **at = &told; *at && !any;) {
        News *n = *at;
        if (!n->fresh || (n->news.what != BD_CARD_GONE && !card_of(n->news.parcel) && (!may_come || (count == MANY && (!bd_card_is_question(n->news.what) || least(n->news.what) < 0))))) {
            at = &n->next;
            continue;
        }
        any = TRUE, *out = n->news, n->fresh = FALSE;
        if (n->news.what == BD_CARD_GONE) *at = n->next, free(n);
    }
    ReleaseSRWLockExclusive(&lock);
    return any;
}

// Makes room for a question. The one that goes comes back once there is room again.
static void put_off(int i) {
    Card gone = all[i];
    AcquireSRWLockExclusive(&lock);
    News *n = news_of(gone.news.parcel);
    if (n) n->fresh = TRUE;
    ReleaseSRWLockExclusive(&lock);
    memmove(&all[i], &all[i + 1], (size_t)(--count - i) * sizeof *all);
    drop(&gone);
}

// Answers whether one waits until the desktop can be seen, or until there is room.
static BOOL hear_news(double t) {
    BOOL shows = is_awaited() && bd_desktop_shows();
    for (BdCardNews n; next_news(&n, shows);) {
        Card *c = card_of(n.parcel);
        if (c && n.what == BD_CARD_GONE) c->time.left = t;
        else if (c) turn(c, &n, t);
        else if (n.what != BD_CARD_GONE) {
            if (count == MANY) put_off(least(n.what));
            add(&n, t);
        }
    }
    return is_awaited();
}

// ---------------------------------------------------------------- what they do

// Shows it as it is now. Answers what bd_card_step does. `next`: when it wants to be looked at again.
static int move_on(Card *c, double t, int calm, double *next) {
    BdCardGoal goal = c->goal;
    BdCardBox in = room_points();
    c->time.hangs = spot.hangs;
    goal.share = c->news.share, goal.over = c->down < 0 || c->down == c->over ? c->over : -1, goal.pressed = c->down >= 0, goal.calm = calm;
    int stale, how = bd_card_step(&c->time, c->news.what, &c->plan, &goal, t, &stale);
    BdCardLook l = bd_card_look(&c->time, c->news.what, calm);
    if (c->fresh) stale = BD_CARD_ALL;
    // It is painted anew before it can be seen again.
    if (stale && l.seen > 0) bd_card_paint(c->canvas.bits, c->canvas.w, c->canvas.h, c->k, c->news.what, &c->plan, &(BdCardWords){c->words.bits, c->words.w, c->words.h}, &c->time, l, stale);
    BdCardBox at = bd_card_frame(spot, &in, &c->time, c->wide), shape = bd_card_slid(&c->time, bd_card_on_screen(spot, &in, c->time.up.at, goal.reach, goal.w, goal.h, goal.deep));
    int x = (int)lround(at.x * c->k), y = (int)lround(at.y * c->k);
    BOOL first = !IsWindowVisible(c->picture), goes = x != c->x || y != c->y || first;
    if (stale || goes || l.seen != c->seen) show_canvas(c->picture, &c->canvas, x, y, l.seen);
    int w = (int)lround(shape.w * c->k), h = (int)lround(shape.h * c->k), left = (int)lround(shape.x * c->k), top = (int)lround(shape.y * c->k);
    RECT box = {left, top, left + w, top + h};
    // The order of the windows is that of the stack.
    if (first || !EqualRect(&box, &c->box)) SetWindowPos(c->hand, NULL, box.left, box.top, w, h, SWP_NOACTIVATE | SWP_NOZORDER | (first ? SWP_SHOWWINDOW : 0));
    if (first) SetWindowPos(c->picture, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    c->box = box;
    c->x = x, c->y = y, c->seen = l.seen, c->fresh = FALSE;
    // While only the blood moves it is looked at less often.
    if (how == 2) *next = fmin(*next, stale == BD_CARD_ALL || c->time.up.at != goal.up || bd_card_slides(&c->time) ? t : c->time.painted + BD_CARD_FRAME);
    return how;
}

static void hear(void) {
    for (MSG m; PeekMessageW(&m, NULL, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

static DWORD WINAPI run(void *unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW picture = {.lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BloodDeskCard"};
    WNDCLASSW hand = {.lpfnWndProc = on_hand, .hInstance = picture.hInstance, .hCursor = LoadCursorW(NULL, IDC_ARROW), .hbrBackground = GetStockObject(BLACK_BRUSH), .lpszClassName = L"BloodDeskCardHand"};
    RegisterClassW(&picture);
    RegisterClassW(&hand);
    for (;;) {
        double t = now(), next = INFINITY;
        int calm = bd_is_calm();
        if (count && find_screen())
            for (int i = 0; i < count; i++)
                if (all[i].k != scale) dress(&all[i]);
        find_spot(t);
        if (hear_news(t)) next = t + 1;
        // Nobody says so when the mouse leaves the room between two of them.
        if (is_open && (is_open = is_under_mouse())) next = fmin(next, t + 0.1);
        arrange(t);
        for (int i = 0; i < count;) {
            if (move_on(&all[i], t, calm, &next)) {
                i++;
                continue;
            }
            Card gone = all[i];
            memmove(&all[i], &all[i + 1], (size_t)(--count - i) * sizeof *all);
            drop(&gone);
            next = t;
        }
        hear();
        if (next > t) {
            double left = next - now();
            // Rounded up, or it would come back a moment too soon, again and again.
            MsgWaitForMultipleObjects(1, &wake, FALSE, next == INFINITY ? INFINITE : left > 0 ? (DWORD)ceil(left * 1000) : 0, QS_ALLINPUT);
            hear();
            continue;
        }
        // Until the screen shows the next picture. Without a screen that may be at once.
        ULONGLONG since = GetTickCount64();
        if (FAILED(DwmFlush()) || GetTickCount64() == since) Sleep(5);
    }
}

void bd_parcel_card(uint32_t parcel, uint32_t what, uint32_t share, const uint8_t *text, size_t len) {
    static HANDLE thread;
    BdCardNews said = bd_card_news(parcel, what, share, text, len);
    AcquireSRWLockExclusive(&lock);
    News *n = news_of(parcel);
    if (!n && what != BD_CARD_GONE && (n = calloc(1, sizeof *n))) {
        News **end = &told;
        while (*end) end = &(*end)->next;
        *end = n;
    }
    if (n) n->news = said, n->fresh = TRUE;
    if (!wake) wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (n && wake && !thread) thread = CreateThread(NULL, 0, run, NULL, 0, NULL);
    if (wake) SetEvent(wake);
    ReleaseSRWLockExclusive(&lock);
}

void bd_cards_at(uint32_t at) {
    AcquireSRWLockExclusive(&lock);
    where = at;
    // Without it there are no cards yet that could go there.
    if (wake) SetEvent(wake);
    ReleaseSRWLockExclusive(&lock);
}
