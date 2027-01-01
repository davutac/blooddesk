// The helper that lets a visitor see and answer administrator prompts. bd_helper.h says why it exists.
//
// Setting it up copies this program to where only administrators can change it, and registers that copy as
// a service. The service does not run by itself. When a visitor comes, the program asks Windows to start
// it, it starts the helper in the session of whoever asked, and ends. The helper ends with the visit.
#include "../bd_hand.h"
#include "bd_helper.h"
#include <objbase.h>
#include <sddl.h>
#include <shlobj.h>
#include <stdio.h>
#include <wchar.h>
#include <winsvc.h>

#define SERVICE L"BloodDeskHelper"
#define FOLDER L"BloodDesk"
#define PROGRAM L"BloodDesk.exe"
#define DOOR L"\\\\.\\pipe\\blooddesk-%lu-%lu" // the process that waits there, and a number of its choosing
#define CURSOR_MAX (256 * 256 * 4)

static DWORD last_error(void) {
    DWORD e = GetLastError();
    return e ? e : ERROR_GEN_FAILURE;
}

// ---------------------------------------------------------------- talking

// Both ends read and write at the same time, which takes overlapped calls. 1: done. 0: nothing came within
// `ms`. -1: the other end is gone.
static int pass(HANDLE pipe, void *data, DWORD len, BOOL out, DWORD ms) {
    OVERLAPPED o = {.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL)};
    uint8_t *p = data;
    int done = o.hEvent ? 1 : -1;
    for (DWORD left = len; done == 1 && left;) {
        DWORD n = 0;
        BOOL ok = out ? WriteFile(pipe, p, left, NULL, &o) : ReadFile(pipe, p, left, NULL, &o);
        if (!ok && GetLastError() != ERROR_IO_PENDING) {
            done = -1;
            break;
        }
        BOOL late = WaitForSingleObject(o.hEvent, left < len ? 2000 : ms) != WAIT_OBJECT_0;
        if (late) CancelIoEx(pipe, &o);
        ok = GetOverlappedResult(pipe, &o, &n, TRUE);
        if (!ok || !n) done = late && left == len ? 0 : -1;
        p += n, left -= n;
    }
    if (o.hEvent) CloseHandle(o.hEvent);
    return done;
}

// ---------------------------------------------------------------- the program that serves the visitor

static SRWLOCK line = SRWLOCK_INIT; // guards all of these
static HANDLE pipe;                 // to the helper, while there is one
static HANDLE minder;               // the thread that looks after it
static BOOL visited, stuck;
static ULONGLONG left_at;
static BdEvent looking;             // the last HELP_LOOK
static BdHelped helped;
static BOOL fresh;

// A visitor who left may be back at once, and a capture that stops may start again.
#define LINGER 3000

// With the lock held.
static BOOL is_wanted(void) { return visited || GetTickCount64() - left_at < LINGER; }

static int ask(BdEvent e) {
    e.len = 0;
    if (!pipe || stuck) return 0;
    stuck = pass(pipe, &e, sizeof e, TRUE, 500) != 1;
    return !stuck;
}

static void drop_canvas(void) {
    if (helped.canvas) CloseHandle(helped.canvas);
    helped = (BdHelped){0}, fresh = FALSE;
}

int bd_helper_ask(BdEvent e) {
    AcquireSRWLockExclusive(&line);
    if (e.kind == HELP_LOOK) {
        // What is still on its way answers an earlier question, and may show another display.
        static uint32_t times;
        if (e.a && !++times) times++;
        if (e.a) e.a = times;
        looking = e;
        drop_canvas();
    }
    int ok = ask(e);
    ReleaseSRWLockExclusive(&line);
    return ok;
}

int bd_helper_here(void) {
    AcquireSRWLockShared(&line);
    int here = pipe && !stuck;
    ReleaseSRWLockShared(&line);
    return here;
}

int bd_helper_picture(BdHelped *p) {
    AcquireSRWLockExclusive(&line);
    int ok = fresh;
    if (ok) *p = helped, helped.canvas = NULL, fresh = FALSE;
    ReleaseSRWLockExclusive(&line);
    return ok;
}

// Has Windows start a helper, and waits for it at a door of our own.
static HANDLE summon(void) {
    static uint32_t doors;
    if (bd_helper_state() != BD_HELPER_READY) return NULL;
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), service = all ? OpenServiceW(all, SERVICE, SERVICE_START) : NULL;
    SECURITY_ATTRIBUTES only = {.nLength = sizeof only};
    HANDLE door = INVALID_HANDLE_VALUE;
    BOOL here = FALSE;
    // Nobody but Windows itself gets in, so what answers is the helper.
    if (service && ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)", SDDL_REVISION_1, &only.lpSecurityDescriptor, NULL)) {
        WCHAR path[64], who[16], number[16];
        DWORD me = GetCurrentProcessId();
        swprintf(path, 64, DOOR, me, ++doors);
        swprintf(who, 16, L"%lu", me);
        swprintf(number, 16, L"%lu", (DWORD)doors);
        door = CreateNamedPipeW(path, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, &only);
        OVERLAPPED o = {.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL)};
        DWORD n = 0;
        if (door != INVALID_HANDLE_VALUE && o.hEvent) {
            here = ConnectNamedPipe(door, &o) || GetLastError() == ERROR_PIPE_CONNECTED;
            BOOL waits = !here && GetLastError() == ERROR_IO_PENDING, started = FALSE;
            // It may still be ending after the last time.
            for (int i = 0; waits && !started && i < 40; i++) {
                started = StartServiceW(service, 3, (const WCHAR *[]){SERVICE, who, number});
                if (!started && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) break;
                if (!started) Sleep(50);
            }
            if (waits) {
                if (!started || WaitForSingleObject(o.hEvent, 5000) != WAIT_OBJECT_0) CancelIoEx(door, &o);
                here = GetOverlappedResult(door, &o, &n, TRUE);
            }
        }
        if (o.hEvent) CloseHandle(o.hEvent);
        LocalFree(only.lpSecurityDescriptor);
    }
    if (service) CloseServiceHandle(service);
    if (all) CloseServiceHandle(all);
    if (here) return door;
    if (door != INVALID_HANDLE_VALUE) CloseHandle(door);
    return NULL;
}

static BOOL is_there(void);

// Until the helper is gone, its owner does not want it any more, or nobody has been visiting for a while.
static void hear(HANDLE from) {
    ULONGLONG look_at = GetTickCount64() + 2000;
    for (;;) {
        BdEvent e;
        int got = pass(from, &e, sizeof e, FALSE, 500);
        if (GetTickCount64() >= look_at) {
            if (!is_there()) return;
            look_at = GetTickCount64() + 2000;
        }
        AcquireSRWLockExclusive(&line);
        BOOL on = got >= 0 && !stuck && is_wanted(), watches = looking.a != 0;
        BOOL asked = looking.a && got > 0 && e.d == looking.a;
        if (got > 0 && e.kind == HELP_CANVAS) {
            // It is ours to close, also when nobody wants it any more.
            if (on && asked) drop_canvas(), helped.canvas = (HANDLE)(uintptr_t)e.a, helped.turn = e.b, helped.key = e.c;
            else CloseHandle((HANDLE)(uintptr_t)e.a);
        }
        if (on && asked && e.kind == HELP_PICTURE) helped.ts = e.ts, helped.key = e.c, fresh = TRUE;
        ReleaseSRWLockExclusive(&line);
        if (!on) return;
        if (got && e.kind == HELP_PICTURE) bd_wake();
        if (got && e.kind == HELP_HAND) bd_hand_felt();
        if (got && e.kind == HELP_BLOCK) bd_blocked(e.a != 0);
        // A pointer that is hidden comes without a picture.
        if (got && !e.len && watches && e.kind == BD_CURSOR) bd_push_owned(&bd_queues[BD_HOST], e, NULL);
        if (!got || !e.len) continue;
        uint8_t *data = e.len <= CURSOR_MAX ? malloc(e.len) : NULL;
        if (!data || pass(from, data, e.len, FALSE, 2000) != 1) {
            free(data);
            return;
        }
        if (watches && e.kind == BD_CURSOR) bd_push_owned(&bd_queues[BD_HOST], e, data);
        else free(data);
    }
}

static DWORD WINAPI mind(void *unused) {
    (void)unused;
    for (;;) {
        HANDLE helper = summon();
        if (helper) {
            AcquireSRWLockExclusive(&line);
            pipe = helper, stuck = FALSE;
            ask((BdEvent){.kind = HELP_WAKE});
            if (looking.a) ask(looking);
            ReleaseSRWLockExclusive(&line);
            hear(helper);
        }
        AcquireSRWLockExclusive(&line);
        pipe = NULL;
        drop_canvas();
        BOOL over = !is_wanted();
        if (over) CloseHandle(minder), minder = NULL;
        ReleaseSRWLockExclusive(&line);
        if (helper) CloseHandle(helper);
        // Windows ends that along with the helper.
        bd_blocked(FALSE);
        if (over) return 0;
        // The owner may set it up in the middle of a visit.
        Sleep(helper ? 250 : 2000);
    }
}

void bd_helper_want(int on) {
    AcquireSRWLockExclusive(&line);
    if (visited && !on) left_at = GetTickCount64();
    visited = on != 0;
    if (on && !minder) minder = CreateThread(NULL, 0, mind, NULL, 0, NULL);
    ReleaseSRWLockExclusive(&line);
}

// ---------------------------------------------------------------- the helper

int bd_helping;
static HANDLE master, master_process; // the pipe to the one who asked, and that process

void bd_helper_tell(BdEvent e, const void *data, uint32_t len) {
    static SRWLOCK one = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&one);
    e.len = len;
    if (pass(master, &e, sizeof e, TRUE, 2000) == 1 && len) pass(master, (void *)data, len, TRUE, 2000);
    ReleaseSRWLockExclusive(&one);
}

uint32_t bd_helper_give(HANDLE mine) {
    HANDLE theirs = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), mine, master_process, &theirs, 0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE)) return 0;
    return (uint32_t)(uintptr_t)theirs; // handles fit in 32 bits
}

int bd_follow(HDESK *mine) {
    WCHAR here[64] = {0}, there[64] = {0};
    HDESK now = OpenInputDesktop(0, FALSE, GENERIC_ALL);
    if (!now) return 0;
    GetUserObjectInformationW(now, UOI_NAME, there, sizeof there - sizeof *there, NULL);
    if (*mine) GetUserObjectInformationW(*mine, UOI_NAME, here, sizeof here - sizeof *here, NULL);
    BOOL same = *mine && !wcscmp(here, there);
    if (same || !SetThreadDesktop(now)) {
        CloseDesktop(now);
        return same;
    }
    if (*mine) CloseDesktop(*mine);
    *mine = now;
    return 2;
}

// The same file, byte for byte. A drive letter keeps this from asking some server for one.
static BOOL is_copy(const WCHAR *a, const WCHAR *b) {
    static BYTE x[1 << 16], y[1 << 16];
    static SRWLOCK one = SRWLOCK_INIT;
    if (a[0] == 0 || a[1] != ':' || b[0] == 0 || b[1] != ':') return FALSE;
    HANDLE f = CreateFileW(a, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    HANDLE g = CreateFileW(b, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    BOOL same = f != INVALID_HANDLE_VALUE && g != INVALID_HANDLE_VALUE;
    AcquireSRWLockExclusive(&one);
    for (DWORD n = 1, m = 1; same && n;) same = ReadFile(f, x, sizeof x, &n, NULL) && ReadFile(g, y, sizeof y, &m, NULL) && n == m && !memcmp(x, y, n);
    ReleaseSRWLockExclusive(&one);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (g != INVALID_HANDLE_VALUE) CloseHandle(g);
    return same;
}

static BOOL is_twin(HANDLE process) {
    WCHAR me[MAX_PATH], other[MAX_PATH];
    DWORD n = MAX_PATH, m = GetModuleFileNameW(NULL, me, MAX_PATH);
    return m && m < MAX_PATH && QueryFullProcessImageNameW(process, 0, other, &n) && is_copy(me, other);
}

static DWORD WINAPI obey(void *unused) {
    (void)unused;
    HDESK desk = NULL;
    BdEvent e;
    BOOL carries = FALSE;
    for (;;) {
        int got = pass(master, &e, sizeof e, FALSE, bd_help_wait());
        if (got < 0 || (got && e.len)) break;
        if (!got) continue;
        if (e.kind == HELP_LOOK) {
            bd_look(&e);
            continue;
        }
        bd_follow(&desk);
        if (e.kind == HELP_CARRY) carries = e.a != 0;
        if (e.kind == HELP_DO) bd_help_do(&e);
        else bd_act(&e);
    }
    bd_act(&(BdEvent){.kind = HELP_RELEASE, .a = 3});
    if (carries) bd_act(&(BdEvent){.kind = HELP_CARRY});
    return 0;
}

// Windows takes Ctrl+Alt+Del only from a service, and the helper is none. The service hears of it through an event
// that only the helper sets, because anyone who is signed in may start that service.
void bd_helper_secure(void) {
    static HANDLE wanted;
    if (!wanted) wanted = CreateEventW(NULL, FALSE, FALSE, NULL);
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), service = all ? OpenServiceW(all, SERVICE, SERVICE_START) : NULL;
    WCHAR who[16], what[16];
    swprintf(who, 16, L"%lu", GetCurrentProcessId());
    swprintf(what, 16, L"%lu", (DWORD)(uintptr_t)wanted); // handles fit in 32 bits
    if (wanted && service) {
        BOOL started = FALSE;
        SetEvent(wanted);
        // It may still be busy with what it did last.
        for (int i = 0; !started && i < 20; i++) {
            started = StartServiceW(service, 4, (const WCHAR *[]){SERVICE, L"secure", who, what});
            if (!started && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) break;
            if (!started) Sleep(50);
        }
        if (!started) ResetEvent(wanted);
    }
    if (service) CloseServiceHandle(service);
    if (all) CloseServiceHandle(all);
}

static DWORD help(DWORD whom, DWORD number) {
    WCHAR path[64];
    ULONG server = 0;
    swprintf(path, 64, DOOR, whom, number);
    // Whoever holds the other end learns who we are, and cannot act in our name.
    master = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (master == INVALID_HANDLE_VALUE) return last_error();
    if (!GetNamedPipeServerProcessId(master, &server) || server != whom) return ERROR_ACCESS_DENIED;
    master_process = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, whom);
    if (!master_process || !is_twin(master_process)) return ERROR_ACCESS_DENIED;
    bd_helping = TRUE;
    bd_hand_watch(TRUE);
    // A thread that has no windows, or it could not change its desktop.
    HANDLE t = CreateThread(NULL, 0, obey, NULL, 0, NULL);
    if (!t) return last_error();
    WaitForSingleObject(t, INFINITE);
    return 0;
}

// ---------------------------------------------------------------- the service

HANDLE bd_system_token(DWORD session) {
    HANDLE mine = NULL, token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &mine)) return NULL;
    BOOL ok = DuplicateTokenEx(mine, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &token) && SetTokenInformation(token, TokenSessionId, &session, sizeof session);
    DWORD e = GetLastError();
    CloseHandle(mine);
    if (ok) return token;
    if (token) CloseHandle(token);
    SetLastError(e);
    return NULL;
}

// Starts the helper where `whom` runs. Whether that one may have it, the helper finds out.
static DWORD start_helper(DWORD whom, DWORD number) {
    DWORD session = 0, e = 0;
    HANDLE token = NULL;
    WCHAR me[MAX_PATH], words[MAX_PATH + 64], desk[] = L"winsta0\\default";
    DWORD n = GetModuleFileNameW(NULL, me, MAX_PATH);
    if (!n || n == MAX_PATH || !ProcessIdToSessionId(whom, &session) || !session) return ERROR_INVALID_PARAMETER;
    swprintf(words, ARRAYSIZE(words), L"\"%ls\" helper %lu %lu", me, whom, number);
    STARTUPINFOW how = {.cb = sizeof how, .lpDesktop = desk};
    PROCESS_INFORMATION it = {0};
    if (!(token = bd_system_token(session))
        || !CreateProcessAsUserW(token, me, words, NULL, NULL, FALSE, CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS, NULL, NULL, &how, &it)) e = last_error();
    // If it gives up at once, its reason becomes the service's, where anyone can look it up.
    if (it.hProcess && WaitForSingleObject(it.hProcess, 500) == WAIT_OBJECT_0) GetExitCodeProcess(it.hProcess, &e);
    if (it.hThread) CloseHandle(it.hThread);
    if (it.hProcess) CloseHandle(it.hProcess);
    if (token) CloseHandle(token);
    return e;
}

// Presses Ctrl+Alt+Del if the helper `who` wants that, which its event `what` says.
static DWORD press_secure(DWORD who, DWORD what) {
    HANDLE helper = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, who), wanted = NULL;
    if (!helper) return last_error();
    BOOL ok = bd_has_system(helper) && is_twin(helper) && DuplicateHandle(helper, (HANDLE)(uintptr_t)what, GetCurrentProcess(), &wanted, SYNCHRONIZE, FALSE, 0)
        && WaitForSingleObject(wanted, 0) == WAIT_OBJECT_0;
    if (wanted) CloseHandle(wanted);
    CloseHandle(helper);
    return ok ? bd_press_secure() : ERROR_ACCESS_DENIED;
}

static DWORD WINAPI on_control(DWORD what, DWORD type, void *data, void *context) {
    (void)type, (void)data, (void)context;
    return what == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI serve(DWORD count, WCHAR **words) {
    SERVICE_STATUS now = {.dwServiceType = SERVICE_WIN32_OWN_PROCESS, .dwCurrentState = SERVICE_RUNNING};
    SERVICE_STATUS_HANDLE h = RegisterServiceCtrlHandlerExW(SERVICE, on_control, NULL);
    if (!h) return;
    SetServiceStatus(h, &now);
    // Behind the service's name, which may be there twice, come the words of whoever started it. Two numbers are
    // always the last of them.
    DWORD a = count >= 3 ? wcstoul(words[count - 2], NULL, 10) : 0, b = count >= 3 ? wcstoul(words[count - 1], NULL, 10) : 0;
    now.dwWin32ExitCode = count < 3 ? ERROR_INVALID_PARAMETER : wcscmp(words[count - 3], L"secure") ? start_helper(a, b) : press_secure(a, b);
    now.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(h, &now);
}

uint32_t bd_helper_run(uint32_t whom, uint32_t number) {
    if (whom) return help(whom, number);
    static WCHAR name[] = SERVICE;
    return StartServiceCtrlDispatcherW((SERVICE_TABLE_ENTRYW[]){{name, serve}, {NULL, NULL}}) ? 0 : last_error();
}

// ---------------------------------------------------------------- setting it up

static BOOL find_place(WCHAR folder[MAX_PATH], WCHAR program[MAX_PATH]) {
    WCHAR *all = NULL;
    BOOL ok = SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_ProgramFiles, 0, NULL, &all)) && wcslen(all) < MAX_PATH - 40;
    if (ok) {
        swprintf(folder, MAX_PATH, L"%ls\\" FOLDER, all);
        swprintf(program, MAX_PATH, L"%ls\\" PROGRAM, folder);
    }
    CoTaskMemFree(all);
    return ok;
}

// A program that is running cannot be deleted, but it can step aside until Windows starts again.
static DWORD clear(const WCHAR *program) {
    if (DeleteFileW(program) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) return 0;
    WCHAR aside[MAX_PATH + 32];
    swprintf(aside, ARRAYSIZE(aside), L"%ls.%llu", program, GetTickCount64());
    if (!MoveFileExW(program, aside, 0)) return last_error();
    MoveFileExW(aside, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    return 0;
}

BOOL bd_program(WCHAR path[MAX_PATH]) {
    WCHAR folder[MAX_PATH];
    return find_place(folder, path);
}

// Asked every second while the settings are open, and the comparison reads all of both files.
int bd_program_is_ours(void) {
    static SRWLOCK one = SRWLOCK_INIT;
    static WIN32_FILE_ATTRIBUTE_DATA last;
    static BOOL same;
    WCHAR me[MAX_PATH], program[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA now;
    DWORD n = GetModuleFileNameW(NULL, me, MAX_PATH);
    if (!n || n == MAX_PATH || !bd_program(program) || !GetFileAttributesExW(program, GetFileExInfoStandard, &now)) return FALSE;
    AcquireSRWLockExclusive(&one);
    if (CompareFileTime(&now.ftCreationTime, &last.ftCreationTime) || CompareFileTime(&now.ftLastWriteTime, &last.ftLastWriteTime) || now.nFileSizeLow != last.nFileSizeLow) same = is_copy(me, program), last = now;
    BOOL ok = same;
    ReleaseSRWLockExclusive(&one);
    return ok;
}

uint32_t bd_program_path(uint8_t *buf, size_t len) {
    WCHAR program[MAX_PATH];
    int n = bd_program(program) ? WideCharToMultiByte(CP_UTF8, 0, program, (int)wcslen(program), (char *)buf, (int)len, NULL, NULL) : 0;
    return n > 0 ? (uint32_t)n : 0;
}

static BOOL is_there(void) {
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), it = all ? OpenServiceW(all, SERVICE, SERVICE_QUERY_STATUS) : NULL;
    BOOL there = it != NULL;
    if (it) CloseServiceHandle(it);
    if (all) CloseServiceHandle(all);
    return there;
}

uint32_t bd_program_put(void) {
    WCHAR me[MAX_PATH], folder[MAX_PATH], program[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, me, MAX_PATH), e = 0;
    if (!n || n == MAX_PATH || !find_place(folder, program)) return ERROR_PATH_NOT_FOUND;
    if (!CreateDirectoryW(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return last_error();
    if (is_copy(me, program)) return 0;
    e = clear(program);
    return e ? e : CopyFileW(me, program, TRUE) ? 0 : last_error();
}

uint32_t bd_program_drop(void) {
    WCHAR folder[MAX_PATH], program[MAX_PATH];
    if (is_there() || bd_service_there()) return 0;
    if (!find_place(folder, program)) return ERROR_PATH_NOT_FOUND;
    DWORD e = clear(program);
    if (!e && !RemoveDirectoryW(folder)) MoveFileExW(folder, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    return e;
}

uint32_t bd_helper_add(const WCHAR *program) {
    WCHAR words[MAX_PATH + 32];
    swprintf(words, ARRAYSIZE(words), L"\"%ls\" helper serve", program);
    DWORD e = 0;
    PSECURITY_DESCRIPTOR who = NULL;
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE), it = NULL;
    if (!all) return last_error();
    it = CreateServiceW(all, SERVICE, L"BloodDesk helper", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, words, NULL, NULL, NULL, NULL, NULL);
    if (!it && GetLastError() == ERROR_SERVICE_EXISTS) {
        it = OpenServiceW(all, SERVICE, SERVICE_ALL_ACCESS);
        if (it && !ChangeServiceConfigW(it, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, words, NULL, NULL, NULL, L"LocalSystem", NULL, L"BloodDesk helper")) e = last_error();
    }
    if (!it) e = last_error();
    WCHAR about[] = L"Lets someone who visits this computer with BloodDesk see and answer administrator prompts. Runs only during a visit.";
    if (!e) ChangeServiceConfig2W(it, SERVICE_CONFIG_DESCRIPTION, &(SERVICE_DESCRIPTIONW){about});
    // As for any service, except that whoever is signed in may start it.
    if (!e && !ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWRPLORC;;;IU)", SDDL_REVISION_1, &who, NULL)) e = last_error();
    if (!e && !SetServiceObjectSecurity(it, DACL_SECURITY_INFORMATION, who)) e = last_error();
    if (who) LocalFree(who);
    if (e && it) DeleteService(it);
    if (it) CloseServiceHandle(it);
    CloseServiceHandle(all);
    return e;
}

static DWORD take_out(void) {
    DWORD e = 0;
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), it = all ? OpenServiceW(all, SERVICE, DELETE) : NULL;
    if (!it && GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) e = last_error();
    if (it && !DeleteService(it) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE) e = last_error();
    if (it) CloseServiceHandle(it);
    if (all) CloseServiceHandle(all);
    return e ? e : bd_program_drop();
}

static DWORD put_in(void) {
    WCHAR program[MAX_PATH];
    if (!bd_program(program)) return ERROR_PATH_NOT_FOUND;
    // What runs in the background is the same file, and has to change along with it.
    BOOL both = !bd_program_is_ours() && bd_service_pause();
    DWORD e = bd_program_put();
    if (!e) e = bd_helper_add(program);
    if (both) bd_service_resume();
    return e;
}

// Only the file changes. Setting the services up again would hand them to whoever asks, who need not be the
// one they belong to.
uint32_t bd_renew(void) {
    if (!bd_is_admin()) return bd_as_admin(L"renew");
    BOOL ran = bd_service_on();
    if (ran) bd_service_pause();
    DWORD e = bd_program_put();
    // Versions up to 0.3.0 did not write that down.
    if (!e) bd_service_note();
    // Without the new version, the one before is better than none.
    DWORD f = ran ? bd_service_resume() : 0;
    return e ? e : f;
}

uint32_t bd_helper_state(void) {
    // It only answers to a program like itself, so after an update it has to be set up again.
    return !is_there() ? BD_HELPER_OFFERED : bd_program_is_ours() ? BD_HELPER_READY : BD_HELPER_OLD;
}

uint32_t bd_helper_setup(uint32_t on) {
    if (bd_is_admin()) return on ? put_in() : take_out();
    return bd_as_admin(on ? L"helper on" : L"helper off");
}
