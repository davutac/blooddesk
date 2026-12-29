// Windows: getting a newer version, and putting it in the place of this one.
#include "bd_helper.h"
#include <stdio.h>
#include <wchar.h>
#include <winhttp.h>

static DWORD last_error(void) {
    DWORD e = GetLastError();
    return e ? e : ERROR_GEN_FAILURE;
}

static BOOL my_path(WCHAR me[MAX_PATH]) {
    DWORD n = GetModuleFileNameW(NULL, me, MAX_PATH);
    return n && n < MAX_PATH;
}

// The copy in Program Files changes along with the one that put it there.
int32_t bd_update_can(void) {
    WCHAR me[MAX_PATH], program[MAX_PATH];
    return my_path(me) && !(bd_program(program) && !_wcsicmp(me, program));
}

// ---------------------------------------------------------------- from the network

static SRWLOCK asking = SRWLOCK_INIT; // for these two
static HINTERNET requests[16]; // every visit, the host and the updater may ask at the same time
static BOOL stopped;
static volatile LONG64 arrived;

// Closing a request is what ends a call that waits for the network.
static void hang_up(HINTERNET *slot) {
    AcquireSRWLockExclusive(&asking);
    if (*slot) WinHttpCloseHandle(*slot);
    *slot = NULL;
    ReleaseSRWLockExclusive(&asking);
}

// Keeps `it` where bd_fetch_stop finds it, or closes it.
static HINTERNET *keep(HINTERNET it) {
    HINTERNET *slot = NULL;
    AcquireSRWLockExclusive(&asking);
    for (size_t i = 0; !stopped && !slot && i < ARRAYSIZE(requests); i++)
        if (!requests[i]) slot = &requests[i];
    if (slot) *slot = it;
    ReleaseSRWLockExclusive(&asking);
    if (!slot) WinHttpCloseHandle(it);
    return slot;
}

static int64_t ask(HINTERNET it, const uint8_t *body, size_t body_len, uint8_t *out, size_t room) {
    DWORD status = 0, size = sizeof status, n = 0;
    size_t have = 0;
    if (!WinHttpSendRequest(it, body ? L"Content-Type: application/octet-stream" : WINHTTP_NO_ADDITIONAL_HEADERS, body ? (DWORD)-1 : 0, (void *)body, (DWORD)body_len, (DWORD)body_len, 0) || !WinHttpReceiveResponse(it, NULL)) return -1;
    if (!WinHttpQueryHeaders(it, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) return -1;
    if (status != HTTP_STATUS_OK) return -(int64_t)status;
    for (;;) {
        // One byte more than there is room for tells a file that is too long from one that just fits.
        uint8_t more;
        size_t left = room - have;
        if (!WinHttpReadData(it, left ? out + have : &more, left > 1 << 20 ? 1 << 20 : left ? (DWORD)left : 1, &n)) return -1;
        if (!n) return (int64_t)have;
        if (!left) return -1;
        have += n;
        if (!body) InterlockedExchange64(&arrived, (LONG64)have);
    }
}

// With `body` it posts that, else it gets what is there.
static int64_t call(const uint8_t *url, size_t len, const uint8_t *body, size_t body_len, uint8_t *out, size_t room) {
    WCHAR all[1024], host[256];
    URL_COMPONENTS part = {.dwStructSize = sizeof part, .lpszHostName = host, .dwHostNameLength = ARRAYSIZE(host), .dwUrlPathLength = 1};
    int n = len && len < ARRAYSIZE(all) ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)url, (int)len, all, ARRAYSIZE(all) - 1) : 0;
    all[n] = 0;
    if (!n || !WinHttpCrackUrl(all, 0, 0, &part)) return -1;
    HINTERNET session = WinHttpOpen(L"BloodDesk", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    int wait = body ? 8000 : 20000;
    HINTERNET server = session && WinHttpSetTimeouts(session, wait / 2, wait / 2, wait, wait) ? WinHttpConnect(session, host, part.nPort, 0) : NULL;
    // From a secure address it never follows to one that is not.
    HINTERNET it = server ? WinHttpOpenRequest(server, body ? L"POST" : L"GET", part.lpszUrlPath, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, part.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : NULL;
    int64_t got = -1;
    DWORD no = WINHTTP_DISABLE_REDIRECTS;
    if (it && body) WinHttpSetOption(it, WINHTTP_OPTION_DISABLE_FEATURE, &no, sizeof no);
    HINTERNET *slot = it ? keep(it) : NULL;
    if (slot) {
        got = ask(it, body, body_len, out, room);
        hang_up(slot);
    }
    if (server) WinHttpCloseHandle(server);
    if (session) WinHttpCloseHandle(session);
    return got;
}

int64_t bd_fetch(const uint8_t *url, size_t len, uint8_t *out, size_t room) {
    InterlockedExchange64(&arrived, 0);
    return call(url, len, NULL, 0, out, room);
}

int64_t bd_post(const uint8_t *url, size_t len, const uint8_t *body, size_t body_len, uint8_t *out, size_t room) {
    return call(url, len, body, body_len, out, room);
}

uint64_t bd_fetched(void) { return (uint64_t)InterlockedCompareExchange64(&arrived, 0, 0); }
void bd_fetch_stop(void) {
    AcquireSRWLockExclusive(&asking);
    stopped = TRUE;
    ReleaseSRWLockExclusive(&asking);
    for (size_t i = 0; i < ARRAYSIZE(requests); i++) hang_up(&requests[i]);
}

// ---------------------------------------------------------------- onto the disk

// Virus scanners look into a new program for a moment, and until then it cannot be moved.
static DWORD move(const WCHAR *from, const WCHAR *to) {
    DWORD e = 0;
    for (int i = 0; i < 50; i++) {
        if (MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING)) return 0;
        e = last_error();
        if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) break;
        Sleep(100);
    }
    return e;
}

static DWORD fill(const WCHAR *path, const uint8_t *file, size_t len) {
    DWORD e = 0, n = 0;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return last_error();
    if (!WriteFile(f, file, (DWORD)len, &n, NULL) || n != len || !FlushFileBuffers(f)) e = last_error();
    CloseHandle(f);
    return e;
}

// A program that is running cannot be overwritten, but it can step aside.
uint32_t bd_update_put(const uint8_t *file, size_t len) {
    WCHAR me[MAX_PATH], new[MAX_PATH + 8], old[MAX_PATH + 8];
    if (!my_path(me) || len > MAXDWORD) return ERROR_BAD_PATHNAME;
    swprintf(new, ARRAYSIZE(new), L"%ls.new", me);
    swprintf(old, ARRAYSIZE(old), L"%ls.old", me);
    DWORD e = fill(new, file, len);
    if (!e) e = move(me, old);
    if (!e) {
        e = move(new, me);
        if (e) move(old, me);
    }
    if (e) DeleteFileW(new);
    return e;
}

int32_t bd_reopen(void) {
    WCHAR me[MAX_PATH], words[MAX_PATH + 32];
    STARTUPINFOW how = {.cb = sizeof how};
    PROCESS_INFORMATION it = {0};
    if (!my_path(me)) return 0;
    swprintf(words, ARRAYSIZE(words), L"\"%ls\" updated %lu", me, GetCurrentProcessId());
    if (!CreateProcessW(me, words, NULL, NULL, FALSE, 0, NULL, NULL, &how, &it)) return 0;
    AllowSetForegroundWindow(it.dwProcessId);
    CloseHandle(it.hThread);
    CloseHandle(it.hProcess);
    return 1;
}

void bd_update_done(uint32_t old) {
    WCHAR me[MAX_PATH], left[MAX_PATH + 8];
    HANDLE it = old ? OpenProcess(SYNCHRONIZE, FALSE, old) : NULL;
    if (it) {
        WaitForSingleObject(it, 20000);
        CloseHandle(it);
    }
    if (!my_path(me)) return;
    swprintf(left, ARRAYSIZE(left), L"%ls.old", me);
    for (int i = old ? 0 : 19; i < 20 && !DeleteFileW(left) && GetLastError() != ERROR_FILE_NOT_FOUND; i++) Sleep(100);
}
