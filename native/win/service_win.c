// BloodDesk in the background: a service that starts with Windows and keeps one BloodDesk without a window
// running in the session that is on the screen.
//
// That one has the rights of the owner while they are signed in. Before that, or while someone else is, it
// has those of Windows itself, because nobody else is there to run it. It ends by itself when another
// session comes to the screen, or once the owner has signed in and nobody is visiting, and the service then
// starts the right one. bd_service_wish is where it asks.
#include "bd_helper.h"
#include <initguid.h>
#include <oleauto.h>
#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>
#include <userenv.h>
#include <wchar.h>
#include <winsvc.h>
#include <wtsapi32.h>

#define SERVICE L"BloodDesk"
#define NOTES L"SYSTEM\\CurrentControlSet\\Services\\" SERVICE L"\\Parameters" // goes with the service
#define ORIGIN L"Origin"
#define SID_MAX 192
#define PATIENCE 6000        // for the one in the background to say goodbye, in ms

static DWORD last_error(void) {
    DWORD e = GetLastError();
    return e ? e : ERROR_GEN_FAILURE;
}

static BOOL widen(const uint8_t *text, size_t len, WCHAR *out, int max) {
    int n = len && len < (size_t)max ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, out, max - 1) : 0;
    out[n] = 0;
    return n > 0;
}

// ---------------------------------------------------------------- who is who

// A program's user, as text. NULL for this one.
static BOOL sid_of(HANDLE token, WCHAR out[SID_MAX]) {
    union { TOKEN_USER user; BYTE room[256]; } u;
    HANDLE mine = NULL;
    WCHAR *text = NULL;
    DWORD n;
    if (!token && !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mine)) return FALSE;
    BOOL ok = GetTokenInformation(token ? token : mine, TokenUser, &u, sizeof u, &n) && ConvertSidToStringSidW(u.user.User.Sid, &text) && wcslen(text) < SID_MAX;
    if (ok) wcscpy(out, text);
    LocalFree(text);
    if (mine) CloseHandle(mine);
    return ok;
}

int bd_is_system(void) {
    static volatile LONG known; // 1: no, 2: yes
    WCHAR me[SID_MAX];
    if (!known) InterlockedExchange(&known, sid_of(NULL, me) && !wcscmp(me, L"S-1-5-18") ? 2 : 1);
    return known == 2;
}

int32_t bd_is_person(void) {
    // Windows itself, and the two that it gives fewer rights.
    static const WCHAR *const others[] = {L"S-1-5-18", L"S-1-5-19", L"S-1-5-20"};
    WCHAR me[SID_MAX];
    if (!sid_of(NULL, me)) return 0;
    for (int i = 0; i < 3; i++)
        if (!wcscmp(me, others[i])) return 0;
    return 1;
}

int bd_has_system(HANDLE process) {
    WCHAR who[SID_MAX];
    HANDLE token = NULL;
    BOOL ok = OpenProcessToken(process, TOKEN_QUERY, &token) && sid_of(token, who) && !wcscmp(who, L"S-1-5-18");
    if (token) CloseHandle(token);
    return ok;
}

// The owner, if they are signed in to that session. Only Windows itself may ask.
static HANDLE owner_in(DWORD session, const WCHAR *owner) {
    HANDLE token = NULL;
    WCHAR who[SID_MAX];
    if (!WTSQueryUserToken(session, &token)) return NULL;
    if (sid_of(token, who) && !_wcsicmp(who, owner)) return token;
    CloseHandle(token);
    return NULL;
}

void bd_keep_private(const uint8_t *folder, size_t len) {
    WCHAR path[MAX_PATH], me[SID_MAX], rules[SID_MAX + 96];
    PSECURITY_DESCRIPTOR d = NULL;
    PACL list = NULL;
    BOOL has = FALSE, by_default;
    if (bd_is_system() || !widen(folder, len, path, MAX_PATH) || !sid_of(NULL, me)) return;
    swprintf(rules, ARRAYSIZE(rules), L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;%ls)", me);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(rules, SDDL_REVISION_1, &d, NULL)) return;
    if (GetSecurityDescriptorDacl(d, &has, &list, &by_default) && has)
        SetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL);
    LocalFree(d);
}

// ---------------------------------------------------------------- what the service looks like from outside

// SERVICE_RUNNING and so on, or 0 if there is none.
static DWORD state_of(void) {
    SERVICE_STATUS now = {0};
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), it = all ? OpenServiceW(all, SERVICE, SERVICE_QUERY_STATUS) : NULL;
    if (it && !QueryServiceStatus(it, &now)) now.dwCurrentState = 0;
    if (it) CloseServiceHandle(it);
    if (all) CloseServiceHandle(all);
    return now.dwCurrentState;
}

int bd_service_there(void) { return state_of() != 0; }

int32_t bd_service_on(void) {
    DWORD now = state_of();
    return now == SERVICE_RUNNING || now == SERVICE_START_PENDING;
}

uint32_t bd_service_state(void) { return !bd_service_there() ? BD_SERVICE_OFFERED : bd_program_is_ours() ? BD_SERVICE_READY : BD_SERVICE_OLD; }

// ---------------------------------------------------------------- in the one without a window

uint32_t bd_service_wish(const uint8_t *owner, size_t len) {
    WCHAR who[SID_MAX];
    DWORD mine = 0, seen = WTSGetActiveConsoleSessionId();
    if (!bd_service_on()) return BD_END;
    // While Windows changes from one session to the next, there is none.
    if (ProcessIdToSessionId(GetCurrentProcessId(), &mine) && seen != 0xFFFFFFFF && seen != mine) return BD_END;
    if (!bd_is_system() || !widen(owner, len, who, SID_MAX)) return BD_GO_ON;
    HANDLE here = owner_in(mine, who);
    if (here) CloseHandle(here);
    return here ? BD_END_SOON : BD_GO_ON;
}

void bd_stay_hidden(uint32_t ms) { Sleep(ms); } // Windows shows nothing that has no window

// ---------------------------------------------------------------- the service

static WCHAR owner_sid[SID_MAX], home_path[MAX_PATH];
static SERVICE_STATUS_HANDLE service;
static HANDLE over;

static void report(DWORD state) {
    SERVICE_STATUS now = {.dwServiceType = SERVICE_WIN32_OWN_PROCESS, .dwCurrentState = state};
    if (state == SERVICE_RUNNING) now.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    if (state == SERVICE_STOP_PENDING) now.dwWaitHint = PATIENCE + 2000;
    SetServiceStatus(service, &now);
}

static DWORD WINAPI on_control(DWORD what, DWORD type, void *data, void *context) {
    (void)type, (void)data, (void)context;
    if (what == SERVICE_CONTROL_STOP || what == SERVICE_CONTROL_SHUTDOWN) {
        // The one without a window sees this, and ends.
        report(SERVICE_STOP_PENDING);
        SetEvent(over);
        return NO_ERROR;
    }
    return what == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

// NULL when Windows is not ready for it, as in the first moments after it started.
static HANDLE start_it(HANDLE job) {
    WCHAR me[MAX_PATH], words[MAX_PATH * 2 + SID_MAX + 32], desk[] = L"winsta0\\default";
    DWORD n = GetModuleFileNameW(NULL, me, MAX_PATH), session = WTSGetActiveConsoleSessionId();
    if (!n || n == MAX_PATH || !session || session == 0xFFFFFFFF) return NULL;
    swprintf(words, ARRAYSIZE(words), L"\"%ls\" background %ls \"%ls\"", me, owner_sid, home_path);
    HANDLE token = owner_in(session, owner_sid);
    if (!token) token = bd_system_token(session);
    void *env = NULL;
    STARTUPINFOW how = {.cb = sizeof how, .lpDesktop = desk};
    PROCESS_INFORMATION it = {0};
    if (token && CreateEnvironmentBlock(&env, token, FALSE)) {
        // What it starts itself is not in the job, and outlives it.
        if (CreateProcessAsUserW(token, me, words, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED, env, NULL, &how, &it)) {
            AssignProcessToJobObject(job, it.hProcess);
            ResumeThread(it.hThread);
            CloseHandle(it.hThread);
        }
        DestroyEnvironmentBlock(env);
    }
    if (token) CloseHandle(token);
    return it.hProcess;
}

static void WINAPI serve(DWORD count, WCHAR **words) {
    (void)count, (void)words;
    over = CreateEventW(NULL, TRUE, FALSE, NULL);
    service = RegisterServiceCtrlHandlerExW(SERVICE, on_control, NULL);
    if (!service || !over) return;
    // If this ends in any way, so does the one it looks after.
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK};
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
    report(SERVICE_RUNNING);
    for (DWORD wait = 0; WaitForSingleObject(over, wait) == WAIT_TIMEOUT;) {
        ULONGLONG since = GetTickCount64();
        HANDLE it = start_it(job);
        if (it && WaitForMultipleObjects(2, (HANDLE[]){over, it}, FALSE, INFINITE) == WAIT_OBJECT_0 && WaitForSingleObject(it, PATIENCE) != WAIT_OBJECT_0) TerminateProcess(it, 1);
        if (it) CloseHandle(it);
        // One that cannot stay should not keep the computer busy.
        wait = GetTickCount64() - since > 10000 ? 0 : wait < 250 ? 250 : wait < 8000 ? wait * 2 : 15000;
    }
    CloseHandle(job);
    report(SERVICE_STOPPED);
}

uint32_t bd_service_run(const uint8_t *owner, size_t owner_len, const uint8_t *home, size_t home_len) {
    static WCHAR name[] = SERVICE;
    if (!widen(owner, owner_len, owner_sid, SID_MAX) || !widen(home, home_len, home_path, MAX_PATH)) return ERROR_INVALID_PARAMETER;
    return StartServiceCtrlDispatcherW((SERVICE_TABLE_ENTRYW[]){{name, serve}, {NULL, NULL}}) ? 0 : last_error();
}

// ---------------------------------------------------------------- setting it up

int bd_service_pause(void) {
    SERVICE_STATUS now = {0};
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), it = all ? OpenServiceW(all, SERVICE, SERVICE_STOP | SERVICE_QUERY_STATUS) : NULL;
    BOOL there = it != NULL;
    if (it) ControlService(it, SERVICE_CONTROL_STOP, &now);
    for (int i = 0; it && i < 120 && QueryServiceStatus(it, &now) && now.dwCurrentState != SERVICE_STOPPED; i++) Sleep(100);
    if (it) CloseServiceHandle(it);
    if (all) CloseServiceHandle(all);
    return there;
}

uint32_t bd_service_resume(void) {
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), it = all ? OpenServiceW(all, SERVICE, SERVICE_START) : NULL;
    DWORD e = it && (StartServiceW(it, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) ? 0 : last_error();
    if (it) CloseServiceHandle(it);
    if (all) CloseServiceHandle(all);
    return e;
}

BOOL bd_service_origin(WCHAR path[MAX_PATH]) {
    DWORD size = MAX_PATH * sizeof *path;
    return !RegGetValueW(HKEY_LOCAL_MACHINE, NOTES, ORIGIN, RRF_RT_REG_SZ, NULL, path, &size) && *path;
}

static void note_origin(void) {
    WCHAR me[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, me, MAX_PATH);
    if (n && n < MAX_PATH) RegSetKeyValueW(HKEY_LOCAL_MACHINE, NOTES, ORIGIN, REG_SZ, me, (n + 1) * sizeof *me);
}

// The owner will start that program, so nobody else's gets there.
void bd_service_note(void) {
    union { QUERY_SERVICE_CONFIGW is; BYTE room[8192]; } how; // as large as Windows makes them
    WCHAR there[MAX_PATH], me[SID_MAX], word[SID_MAX + 2];
    DWORD n;
    if (bd_service_origin(there) || !sid_of(NULL, me)) return;
    swprintf(word, ARRAYSIZE(word), L" %ls ", me);
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), it = all ? OpenServiceW(all, SERVICE, SERVICE_QUERY_CONFIG) : NULL;
    if (it && QueryServiceConfigW(it, &how.is, sizeof how, &n) && wcsstr(how.is.lpBinaryPathName, word)) note_origin();
    if (it) CloseServiceHandle(it);
    if (all) CloseServiceHandle(all);
}

static DWORD add(const WCHAR *program, const WCHAR *owner, const WCHAR *home) {
    WCHAR words[MAX_PATH * 2 + SID_MAX + 32], title[] = L"BloodDesk", about[] = L"Shares this computer with BloodDesk from when it starts, also before anyone has signed in.";
    swprintf(words, ARRAYSIZE(words), L"\"%ls\" service run %ls \"%ls\"", program, owner, home);
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE), it = NULL;
    DWORD e = 0;
    if (!all) return last_error();
    it = CreateServiceW(all, SERVICE, title, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, words, NULL, NULL, NULL, NULL, NULL);
    if (!it && GetLastError() == ERROR_SERVICE_EXISTS) {
        it = OpenServiceW(all, SERVICE, SERVICE_ALL_ACCESS);
        if (it && !ChangeServiceConfigW(it, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, words, NULL, NULL, NULL, L"LocalSystem", NULL, title)) e = last_error();
    }
    if (!it) e = last_error();
    if (!e) {
        SC_ACTION again[] = {{SC_ACTION_RESTART, 2000}, {SC_ACTION_RESTART, 10000}, {SC_ACTION_RESTART, 60000}};
        ChangeServiceConfig2W(it, SERVICE_CONFIG_DESCRIPTION, &(SERVICE_DESCRIPTIONW){about});
        ChangeServiceConfig2W(it, SERVICE_CONFIG_FAILURE_ACTIONS, &(SERVICE_FAILURE_ACTIONSW){.dwResetPeriod = 3600, .cActions = ARRAYSIZE(again), .lpsaActions = again});
        note_origin();
    }
    if (it) CloseServiceHandle(it);
    CloseServiceHandle(all);
    return e;
}

static DWORD drop(void) {
    WCHAR program[MAX_PATH];
    DWORD e = 0;
    bd_service_pause();
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), it = all ? OpenServiceW(all, SERVICE, DELETE) : NULL;
    if (!it && GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) e = last_error();
    if (it && !DeleteService(it) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE) e = last_error();
    if (it) CloseServiceHandle(it);
    if (all) CloseServiceHandle(all);
    if (e || !bd_program(program)) return e;
    bd_wall_door(BD_DOOR, program, 0);
    return bd_program_drop();
}

// A visitor at the sign-in screen can only use it through the helper, so that comes along.
static DWORD put_in(const WCHAR *owner, const WCHAR *home) {
    WCHAR program[MAX_PATH];
    if (!bd_program(program)) return ERROR_PATH_NOT_FOUND;
    bd_service_pause();
    DWORD e = bd_program_put();
    if (!e) e = bd_helper_add(program);
    // Nobody sees the question Windows would ask about a program without a window. So the owner's consent to
    // this covers it.
    if (!e) e = bd_wall_door(BD_DOOR, program, 1);
    if (!e) e = add(program, owner, home);
    return e ? e : bd_service_resume();
}

uint32_t bd_service_setup(uint32_t on, const uint8_t *owner, size_t owner_len, const uint8_t *home, size_t home_len) {
    WCHAR who[SID_MAX], where[MAX_PATH], words[MAX_PATH + SID_MAX + 32];
    PSID real = NULL;
    if (!(owner_len ? widen(owner, owner_len, who, SID_MAX) : sid_of(NULL, who)) || !widen(home, home_len, where, MAX_PATH)) return ERROR_INVALID_PARAMETER;
    // These end up in the command line of a program with every right.
    if (!ConvertStringSidToSidW(who, &real)) return ERROR_INVALID_SID;
    LocalFree(real);
    size_t n = wcslen(where);
    while (n > 3 && where[n - 1] == '\\') where[--n] = 0;
    if (n < 4 || where[1] != ':' || wcspbrk(where, L"\"\r\n")) return ERROR_BAD_PATHNAME;
    if (bd_is_admin()) return on ? put_in(who, where) : drop();
    swprintf(words, ARRAYSIZE(words), L"service %ls %ls \"%ls\"", on ? L"on" : L"off", who, where);
    return bd_as_admin(words);
}
