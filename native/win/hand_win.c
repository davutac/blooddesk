// Windows: notices when someone at this computer uses the mouse. bd_hand.h says what for.
//
// Windows shows a program neither what happens on the desktop of an administrator prompt nor what is
// meant for a program that runs as administrator. So the helper, if there is one, watches as well.
#include "../bd_hand.h"
#include "bd_helper.h"

static SRWLOCK lock = SRWLOCK_INIT; // guards all of these
static BdHand hand;
static BOOL wanted;
static HANDLE minder; // the thread that looks after the one with the hook
static HANDLE felt;   // the helper has something to tell

static BOOL is_wanted(void) {
    AcquireSRWLockShared(&lock);
    BOOL on = wanted;
    ReleaseSRWLockShared(&lock);
    return on;
}

static LRESULT CALLBACK on_mouse(int code, WPARAM what, LPARAM about) {
    const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)about;
    // Programs move the pointer and click too, this one for a visitor.
    if (code != HC_ACTION || m->flags & LLMHF_INJECTED) return CallNextHookEx(NULL, code, what, about);
    uint64_t now = GetTickCount64();
    uint32_t side = HIWORD(m->mouseData) == XBUTTON2 ? 4 : 3;
    POINT at;
    AcquireSRWLockExclusive(&lock);
    switch (what) {
    case WM_MOUSEMOVE:
        // The pointer is still where it was.
        if (GetCursorPos(&at)) bd_hand_moved(&hand, m->pt.x - at.x, m->pt.y - at.y, now);
        break;
    case WM_LBUTTONDOWN: bd_hand_pressed(&hand, 0, 1, now); break;
    case WM_LBUTTONUP: bd_hand_pressed(&hand, 0, 0, now); break;
    case WM_RBUTTONDOWN: bd_hand_pressed(&hand, 1, 1, now); break;
    case WM_RBUTTONUP: bd_hand_pressed(&hand, 1, 0, now); break;
    case WM_MBUTTONDOWN: bd_hand_pressed(&hand, 2, 1, now); break;
    case WM_MBUTTONUP: bd_hand_pressed(&hand, 2, 0, now); break;
    case WM_XBUTTONDOWN: bd_hand_pressed(&hand, side, 1, now); break;
    case WM_XBUTTONUP: bd_hand_pressed(&hand, side, 0, now); break;
    default: hand.used = now; // the wheels
    }
    BOOL counts = hand.used == now;
    ReleaseSRWLockExclusive(&lock);
    if (counts && bd_helping) SetEvent(felt);
    if (what == WM_LBUTTONDOWN || what == WM_RBUTTONDOWN || what == WM_MBUTTONDOWN) bd_point_clicked(m->pt);
    return CallNextHookEx(NULL, code, what, about);
}

// One hook, for a few seconds. Windows drops a hook that was late once too often and does not say so, and
// a thread with a hook cannot follow the input to another desktop. 1: go on with the next one.
static DWORD WINAPI feel(void *its) {
    HDESK *desk = its;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // The pointer waits for this thread.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    if (bd_helping && !bd_follow(desk)) return 0;
    HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, on_mouse, GetModuleHandleW(NULL), 0);
    if (!hook) return 0;
    ULONGLONG end = GetTickCount64() + 10000;
    MSG m;
    SetTimer(NULL, 0, 100, NULL);
    while (GetMessageW(&m, NULL, 0, 0) > 0 && GetTickCount64() < end && is_wanted() && (!bd_helping || bd_follow(desk) == 1)) {}
    UnhookWindowsHookEx(hook);
    return 1;
}

static DWORD WINAPI mind(void *unused) {
    (void)unused;
    for (;;) {
        AcquireSRWLockExclusive(&lock);
        BOOL over = !wanted;
        if (over) CloseHandle(minder), minder = NULL;
        ReleaseSRWLockExclusive(&lock);
        if (over) return 0;
        HDESK desk = NULL;
        DWORD ok = 0;
        HANDLE t = CreateThread(NULL, 0, feel, &desk, 0, NULL);
        // Telling may take a moment, which the thread with the hook does not have. A button that is held
        // down is worth telling again and again.
        while (t && WaitForMultipleObjects(felt ? 2 : 1, (HANDLE[]){t, felt}, FALSE, felt ? 100 : INFINITE) != WAIT_OBJECT_0) {
            if (bd_mouse_idle() >= 100) continue;
            bd_helper_tell((BdEvent){.kind = HELP_HAND}, NULL, 0);
            Sleep(50);
        }
        if (t) GetExitCodeThread(t, &ok), CloseHandle(t);
        if (desk) CloseDesktop(desk);
        if (!ok) Sleep(100);
    }
}

void bd_hand_watch(int on) {
    AcquireSRWLockExclusive(&lock);
    wanted = on != 0;
    if (on && bd_helping && !felt) felt = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (on && !minder) minder = CreateThread(NULL, 0, mind, NULL, 0, NULL);
    ReleaseSRWLockExclusive(&lock);
}

void bd_hand_felt(void) {
    AcquireSRWLockExclusive(&lock);
    hand.used = GetTickCount64();
    ReleaseSRWLockExclusive(&lock);
}

uint32_t bd_mouse_idle(void) {
    static const int KEYS[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
    uint32_t down = 0;
    AcquireSRWLockExclusive(&lock);
    for (int b = 0; hand.held && b < 5; b++)
        if (GetAsyncKeyState(KEYS[b]) < 0) down |= 1u << b;
    // These two trade places for someone who is left-handed.
    if (down & 3) down |= 3;
    uint32_t ms = bd_hand_idle(&hand, down, GetTickCount64());
    ReleaseSRWLockExclusive(&lock);
    return ms;
}
