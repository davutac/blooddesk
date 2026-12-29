// Windows: what a visitor can have this computer do, besides using its mouse and its keyboard. Who may do that
// is up to src/host.blood.
//
// Ctrl+Alt+Del, and keeping the mouse and the keyboard here from doing anything, take the rights of Windows
// itself. So without the helper there is neither.
#include "bd_helper.h"

static void restart(void) {
    HANDLE t = NULL;
    TOKEN_PRIVILEGES may = {.PrivilegeCount = 1, .Privileges = {{.Attributes = SE_PRIVILEGE_ENABLED}}};
    // Everyone who may restart a computer has to say first that they are about to.
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &t)) {
        if (LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &may.Privileges[0].Luid)) AdjustTokenPrivileges(t, FALSE, &may, 0, NULL, NULL);
        CloseHandle(t);
    }
    // Programs that ask whether to save would keep a computer waiting where nobody sits.
    InitiateSystemShutdownExW(NULL, NULL, 0, TRUE, TRUE, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
}

// ---------------------------------------------------------------- the program that serves the visitor

static volatile LONG blocked; // as the helper last said

void bd_blocked(int on) { InterlockedExchange(&blocked, on != 0); }

// A service presses Ctrl+Alt+Del for whoever sits at the computer, not for a remote desktop of Windows' own.
static BOOL is_on_screen(void) {
    DWORD mine = 0;
    return ProcessIdToSessionId(GetCurrentProcessId(), &mine) && mine == WTSGetActiveConsoleSessionId();
}

// What whoever manages this computer decided about programs that press Ctrl+Alt+Del. ERROR_FILE_NOT_FOUND: nothing.
#define POLICY L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System"
#define ALLOWED L"SoftwareSASGeneration" // 1: to services

static LSTATUS decided(DWORD *what) {
    DWORD size = sizeof *what;
    return RegGetValueW(HKEY_LOCAL_MACHINE, POLICY, ALLOWED, RRF_RT_REG_DWORD, NULL, what, &size);
}

static BOOL may_press(void) {
    DWORD what = 0;
    LSTATUS e = decided(&what);
    return e == ERROR_FILE_NOT_FOUND || (!e && what & 1);
}

uint32_t bd_acts(void) {
    static ULONGLONG asked;
    static BOOL returns, presses;
    if (!bd_is_shared()) return 0;
    // This one is asked several times a second, and these answers hardly ever change.
    ULONGLONG now = GetTickCount64();
    if (!asked || now - asked > 5000) returns = bd_service_on(), presses = may_press(), asked = now;
    uint32_t can = BD_ACT_LOCK | BD_ACT_RESTART | BD_ACT_TYPE | (returns ? BD_ACT_RETURNS : 0);
    if (!bd_helper_here()) return can;
    return can | BD_ACT_BLOCK | (blocked ? BD_ACT_BLOCKED : 0) | (presses && is_on_screen() ? BD_ACT_SECURE : 0);
}

void bd_do(uint32_t what, uint32_t on) {
    // Ending something is always fine.
    if (on ? !bd_is_shared() : what != BD_ACT_BLOCK) return;
    BdEvent e = {.kind = HELP_DO, .a = what, .b = on != 0};
    if (what == BD_ACT_LOCK) LockWorkStation();
    if (what == BD_ACT_RESTART && !bd_helper_ask(e)) restart();
    if (what == BD_ACT_SECURE || what == BD_ACT_BLOCK) bd_helper_ask(e);
}

// ---------------------------------------------------------------- the helper

// Only the thread that passes on the visitor's input may use these: to Windows it is the one that blocks, and so
// the only one whose input still counts.
static BOOL blocking;
static ULONGLONG look_at;

static void block(BOOL on) {
    if (on && !blocking) blocking = BlockInput(TRUE) != 0;
    if (!on && blocking) BlockInput(FALSE), blocking = FALSE;
    look_at = GetTickCount64() + 500;
    bd_helper_tell((BdEvent){.kind = HELP_BLOCK, .a = blocking != 0}, NULL, 0);
}

DWORD bd_help_wait(void) {
    if (!blocking) return INFINITE;
    ULONGLONG now = GetTickCount64();
    if (now < look_at) return (DWORD)(look_at - now);
    look_at = now + 500;
    // Ctrl+Alt+Del gives the people here their mouse and keyboard back, and nobody takes them away again behind
    // their back. Windows says that it happened only by blocking anew.
    if (BlockInput(TRUE)) block(FALSE);
    return blocking ? 500 : INFINITE;
}

void bd_help_do(const BdEvent *e) {
    if (e->a == BD_ACT_BLOCK) block(e->b != 0);
    if (e->a == BD_ACT_SECURE) bd_helper_secure();
    if (e->a == BD_ACT_RESTART) restart();
}

// ---------------------------------------------------------------- the service

uint32_t bd_press_secure(void) {
    HMODULE sas = LoadLibraryExW(L"sas.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    void(WINAPI * press)(BOOL) = sas ? (void(WINAPI *)(BOOL))(void *)GetProcAddress(sas, "SendSAS") : NULL;
    if (!press) return ERROR_PROC_NOT_FOUND;
    DWORD what = 0, services = 1;
    LSTATUS e = may_press() ? 0 : ERROR_ACCESS_DISABLED_BY_POLICY;
    // Where nobody decided anything, Windows ignores even its own services. So this allows it for just that moment.
    BOOL open = !e && decided(&what) == ERROR_FILE_NOT_FOUND;
    if (open) e = RegSetKeyValueW(HKEY_LOCAL_MACHINE, POLICY, ALLOWED, REG_DWORD, &services, sizeof services);
    if (!e) press(FALSE);
    if (open && !e) e = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, POLICY, ALLOWED);
    FreeLibrary(sas);
    return (uint32_t)e;
}
