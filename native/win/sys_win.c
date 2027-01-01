// Windows: reduced motion, network interfaces, clipboard.
#include "bd_helper.h"
#include <winsock2.h>
#include <mswsock.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <mstcpip.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wchar.h>
#include <wincred.h>
#include <initguid.h> // the GUIDs of the next one are defined, not just declared
#include <wincodec.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

// A program with windows gets no console, but `blooddesk find` in a terminal has something to say
// there. Runs before `main`. Does nothing when the output goes to a file or there is no terminal.
__attribute__((constructor)) static void find_terminal(void) {
    if (!GetStdHandle(STD_OUTPUT_HANDLE)) AttachConsole(ATTACH_PARENT_PROCESS);
}

// Windows lets any program see the screen and use the mouse.
uint32_t bd_access(void) { return BD_CAN_CAPTURE | BD_CAN_CONTROL | bd_wall(); }

void bd_leave(uint32_t status) {
    bd_carry(0, NULL);
    ExitProcess(status);
}

int bd_is_admin(void) {
    HANDLE t = NULL;
    TOKEN_ELEVATION up = {0};
    DWORD n;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) GetTokenInformation(t, TokenElevation, &up, sizeof up, &n), CloseHandle(t);
    return up.TokenIsElevated != 0;
}

// Windows asks the person at this computer, and runs this program once more with their consent.
uint32_t bd_as_admin(const WCHAR *words) {
    WCHAR me[MAX_PATH];
    SHELLEXECUTEINFOW run = {.cbSize = sizeof run, .fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC, .lpVerb = L"runas", .lpFile = me, .lpParameters = words, .nShow = SW_HIDE};
    DWORD n = GetModuleFileNameW(NULL, me, MAX_PATH), code = ERROR_GEN_FAILURE;
    if (!n || n == MAX_PATH) return ERROR_BAD_PATHNAME;
    // The question comes up in front only on behalf of the window in front.
    DWORD whose = 0;
    HWND front = GetForegroundWindow();
    if (front && GetWindowThreadProcessId(front, &whose) && whose == GetCurrentProcessId()) run.hwnd = front;
    if (!ShellExecuteExW(&run)) {
        code = GetLastError();
        return code ? code : ERROR_GEN_FAILURE;
    }
    if (!run.hProcess) return ERROR_GEN_FAILURE;
    WaitForSingleObject(run.hProcess, INFINITE);
    GetExitCodeProcess(run.hProcess, &code);
    CloseHandle(run.hProcess);
    return code;
}

void bd_open_link(const uint8_t *url, size_t len) {
    WCHAR to[2048];
    int n = len && len < ARRAYSIZE(to) ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)url, (int)len, to, ARRAYSIZE(to) - 1) : 0;
    to[n] = 0;
    if (n) ShellExecuteW(NULL, L"open", to, NULL, NULL, SW_SHOWNORMAL);
}

// The network's name for it is the only one Windows has.
uint32_t bd_name(uint8_t *buf, size_t len) {
    (void)buf, (void)len;
    return 0;
}

uint32_t bd_compose(const uint8_t *text, size_t len, uint8_t *out, size_t room) {
    wchar_t was[2048], is[4096];
    if (!len || len > 2048) return 0;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, was, 2048);
    if (n <= 0) return 0;
    int m = NormalizeString(NormalizationC, was, n, is, 4096);
    if (m <= 0 || (m == n && !memcmp(was, is, (size_t)n * sizeof *was))) return 0;
    int k = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, is, m, (char *)out, room < 65536 ? (int)room : 65536, NULL, NULL);
    return k > 0 ? (uint32_t)k : 0;
}

int32_t bd_is_calm(void) {
    BOOL moves = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &moves, 0);
    return !moves;
}

// The adapters with their IPv4 addresses, for the caller to free. NULL if Windows does not say.
static IP_ADAPTER_ADDRESSES *adapters(void) {
    ULONG size = 32 << 10;
    IP_ADAPTER_ADDRESSES *all = NULL;
    ULONG r = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 4 && r == ERROR_BUFFER_OVERFLOW; i++) {
        free(all);
        all = malloc(size);
        if (!all) return NULL;
        r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS, NULL, all, &size);
    }
    if (!r) return all;
    free(all);
    return NULL;
}

// Many tunnels, like WireGuard's and Tailscale's, call themselves IF_TYPE_PROP_VIRTUAL.
static BOOL is_tunnel(const IP_ADAPTER_ADDRESSES *a) { return a->IfType == IF_TYPE_PPP || a->IfType == IF_TYPE_TUNNEL || a->IfType == IF_TYPE_PROP_VIRTUAL; }

// The adapter on whose own network an address is, `prefer` if that is one of several.
typedef struct { ULONG index; BOOL own; } Near;

static Near near_by(uint32_t ip, ULONG prefer) {
    Near found = {0};
    IP_ADAPTER_ADDRESSES *all = adapters();
    for (IP_ADAPTER_ADDRESSES *a = all; a; a = a->Next) {
        // Tunnels reach far beyond this network, so they do not count as local.
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || is_tunnel(a)) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
            if (u->Address.lpSockaddr->sa_family != AF_INET || !u->OnLinkPrefixLength || u->OnLinkPrefixLength > 32) continue;
            uint32_t mine = ntohl(((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr);
            uint32_t mask = ~0u << (32 - u->OnLinkPrefixLength);
            if ((mine & mask) != (ip & mask)) continue;
            if (mine == ip) found.own = TRUE;
            if (!found.index || a->IfIndex == prefer) found.index = a->IfIndex;
        }
    }
    free(all);
    return found;
}

int32_t bd_is_on_link(uint32_t ip) { return ip >> 24 == 127 || near_by(ip, 0).index != 0; }

// Tailscale's addresses are all in 100.64.0.0/10. Some providers give those out too, but not to a tunnel.
uint32_t bd_tailnet(void) {
    uint32_t found = 0;
    IP_ADAPTER_ADDRESSES *all = adapters();
    for (IP_ADAPTER_ADDRESSES *a = all; a && !found; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || !is_tunnel(a)) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u && !found; u = u->Next) {
            if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
            uint32_t mine = ntohl(((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr);
            if (mine >> 22 == 0x191) found = mine;
        }
    }
    free(all);
    return found;
}

// Another VPN may use the same addresses, and a network can hand out one that is already ours.
uint32_t bd_tunnel(uint32_t at) {
    uint32_t found = 0, same = 0, others = 0;
    IP_ADAPTER_ADDRESSES *all = adapters();
    for (IP_ADAPTER_ADDRESSES *a = all; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
            if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
            uint32_t mine = ntohl(((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr);
            if (mine == at) {
                same++;
                if (is_tunnel(a)) found = a->IfIndex;
            } else if (is_tunnel(a) && mine >> 22 == 0x191) others++;
        }
    }
    free(all);
    return same == 1 && !others ? found : 0;
}

// Windows need not be on C:, and then anyone may make a folder with that name there.
uint32_t bd_programs(uint8_t *buf, size_t len) {
    PWSTR all = NULL;
    int n = 0;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_ProgramFiles, 0, NULL, &all))) n = WideCharToMultiByte(CP_UTF8, 0, all, -1, (char *)buf, (int)len, NULL, NULL);
    CoTaskMemFree(all);
    return n > 0 ? (uint32_t)n - 1 : 0;
}

int32_t bd_receive(uint64_t socket, uint8_t *buf, size_t len, BdSender *out) {
    static _Atomic(LPFN_WSARECVMSG) receive;
    LPFN_WSARECVMSG get = receive;
    *out = (BdSender){0};
    if (!get) {
        GUID which = WSAID_WSARECVMSG;
        DWORD n = 0;
        if (WSAIoctl((SOCKET)socket, SIO_GET_EXTENSION_FUNCTION_POINTER, &which, sizeof which, &get, sizeof get, &n, NULL, NULL)) return -1;
        receive = get;
    }
    struct sockaddr_in from = {0};
    _Alignas(WSACMSGHDR) CHAR more[256];
    WSABUF to = {.buf = (CHAR *)buf, .len = (ULONG)len};
    WSAMSG m = {.name = (struct sockaddr *)&from, .namelen = sizeof from, .lpBuffers = &to, .dwBufferCount = 1, .Control = {.buf = more, .len = sizeof more}};
    DWORD n = 0;
    // Nothing of ours is that long.
    if (get((SOCKET)socket, &m, &n, NULL, NULL)) return WSAGetLastError() == WSAEMSGSIZE ? 0 : -1;
    if (m.dwFlags & MSG_TRUNC) return 0;
    out->ipv4 = ntohl(from.sin_addr.s_addr), out->port = ntohs(from.sin_port);
    for (WSACMSGHDR *c = WSA_CMSG_FIRSTHDR(&m); c; c = WSA_CMSG_NXTHDR(&m, c)) {
        IN_PKTINFO info;
        if (c->cmsg_level != IPPROTO_IP || c->cmsg_type != IP_PKTINFO || c->cmsg_len < WSA_CMSG_LEN(sizeof info)) continue;
        memcpy(&info, WSA_CMSG_DATA(c), sizeof info);
        out->through = info.ipi_ifindex;
    }
    return (int32_t)n;
}

// Pick the default routes using both metrics. In particular, do not look for a physical
// gateway behind a VPN selected as the default route.
void bd_network(BdNetwork *out) {
    *out = (BdNetwork){0};
    ULONG size = 32 << 10;
    IP_ADAPTER_ADDRESSES *all = NULL;
    ULONG r = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 4 && r == ERROR_BUFFER_OVERFLOW; i++) {
        free(all);
        all = malloc(size);
        if (!all) return;
        r = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL, all, &size);
    }
    PMIB_IPFORWARD_TABLE2 routes = NULL;
    if (r || GetIpForwardTable2(AF_UNSPEC, &routes)) { free(all); return; }
    uint64_t best4 = UINT64_MAX, best6 = UINT64_MAX;
    for (ULONG i = 0; i < routes->NumEntries; ++i) {
        MIB_IPFORWARD_ROW2 *row = &routes->Table[i];
        if (row->DestinationPrefix.PrefixLength || !row->ValidLifetime || row->Loopback) continue;
        BOOL v4 = row->DestinationPrefix.Prefix.si_family == AF_INET;
        for (IP_ADAPTER_ADDRESSES *a = all; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || row->InterfaceLuid.Value != a->Luid.Value) continue;
            uint64_t metric = (uint64_t)row->Metric + (v4 ? a->Ipv4Metric : a->Ipv6Metric);
            if (metric >= (v4 ? best4 : best6)) continue;
            if (v4) { best4 = metric; out->ipv4 = out->gateway = 0; }
            else { best6 = metric; memset(out->ipv6, 0, sizeof out->ipv6); }
            if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_PPP || a->IfType == IF_TYPE_TUNNEL || a->IfType == IF_TYPE_PROP_VIRTUAL) continue;
            for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
                SOCKADDR *p = u->Address.lpSockaddr;
                if (!p || u->DadState != IpDadStatePreferred) continue;
                if (v4 && p->sa_family == AF_INET && u->OnLinkPrefixLength && u->OnLinkPrefixLength <= 32) {
                    uint32_t mine = ntohl(((SOCKADDR_IN *)p)->sin_addr.s_addr);
                    uint32_t gw = ntohl(row->NextHop.Ipv4.sin_addr.s_addr);
                    uint32_t mask = UINT32_MAX << (32 - u->OnLinkPrefixLength);
                    if (!out->ipv4) out->ipv4 = mine;
                    if (mine != gw && (gw & mask) == (mine & mask) && (gw & ~mask) && (gw | mask) != UINT32_MAX) {
                        out->ipv4 = mine;
                        out->gateway = gw;
                        break;
                    }
                } else if (!v4 && p->sa_family == AF_INET6) {
                    const uint8_t *ip = ((SOCKADDR_IN6 *)p)->sin6_addr.s6_addr;
                    if ((ip[0] & 0xe0) != 0x20) continue;
                    memcpy(out->ipv6, ip, sizeof out->ipv6);
                    if (u->SuffixOrigin == IpSuffixOriginRandom) break;
                }
            }
        }
    }
    FreeMibTable(routes);
    free(all);
}

static volatile LONG moves; // counts every address this computer gets or loses

static void WINAPI on_move(void *unused, MIB_UNICASTIPADDRESS_ROW *row, MIB_NOTIFICATION_TYPE type) {
    (void)unused, (void)row, (void)type;
    InterlockedIncrement(&moves);
}

static BOOL CALLBACK watch_moves(INIT_ONCE *once, void *param, void **result) {
    (void)once, (void)param, (void)result;
    static HANDLE watch;
    NotifyUnicastIpAddressChange(AF_INET, on_move, NULL, FALSE, &watch);
    return TRUE;
}

// A VPN can offer a way to the very network this computer is on, and Windows then prefers it. Our
// answers would take that detour, and arrive from an address that nobody asked.
void bd_aim(uint64_t socket, uint32_t ip) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    static SRWLOCK lock = SRWLOCK_INIT;
    static struct { uint64_t socket; uint32_t ip; LONG moves; } aimed[32]; // called for every packet, so it remembers
    static uint32_t next;
    InitOnceExecuteOnce(&once, watch_moves, NULL, NULL);
    LONG now = moves;
    AcquireSRWLockExclusive(&lock);
    uint32_t i = 0;
    while (i < 32 && aimed[i].socket != socket) i++;
    BOOL known = i < 32;
    if (!known) i = next++ % 32;
    if (!known || !ip || aimed[i].ip != ip || aimed[i].moves != now) {
        DWORD best = 0;
        Near to = {0};
        if (ip && ip >> 24 != 127 && !GetBestInterface(htonl(ip), &best)) to = near_by(ip, best);
        // 0 leaves the choice to Windows.
        DWORD through = to.own || to.index == best ? 0 : htonl(to.index);
        setsockopt((SOCKET)socket, IPPROTO_IP, IP_UNICAST_IF, (const char *)&through, sizeof through);
        aimed[i].socket = socket, aimed[i].ip = ip, aimed[i].moves = now;
    }
    ReleaseSRWLockExclusive(&lock);
}

void bd_tune_socket(uint64_t socket) {
    SOCKET s = (SOCKET)socket;
    int in = 8 << 20, out = 4 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&in, sizeof in);
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&out, sizeof out);
    // For `bd_receive`.
    DWORD on = 1;
    setsockopt(s, IPPROTO_IP, IP_PKTINFO, (const char *)&on, sizeof on);
    // Otherwise one computer that went away makes every receive fail.
    BOOL report = FALSE;
    DWORD n = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &report, sizeof report, NULL, 0, &n, NULL, NULL);
    // Visitors come while our window is hidden, which is when Windows 11 slows a program down and
    // stops counting in single milliseconds.
    PROCESS_POWER_THROTTLING_STATE quick = {
        .Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION,
        .ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION,
    };
    if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &quick, sizeof quick)) return;
    // Windows 10 only knows the first of the two.
    quick.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &quick, sizeof quick);
}

void bd_multicast_from(uint64_t socket, uint32_t ip) {
    struct in_addr a;
    a.s_addr = htonl(ip);
    setsockopt((SOCKET)socket, IPPROTO_IP, IP_MULTICAST_IF, (const char *)&a, sizeof a);
}

// Hyper-V can put a virtual card in front of the real one, with the same hardware address. That one leads to a router,
// and those that only lead to virtual machines do not.
static BOOL is_card(const IP_ADAPTER_ADDRESSES *a) {
    if (a->OperStatus != IfOperStatusUp || !a->FirstUnicastAddress || a->PhysicalAddressLength != 6) return FALSE;
    if (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211) return FALSE;
    MIB_IF_ROW2 row = {.InterfaceLuid = a->Luid};
    return a->FirstGatewayAddress || (!GetIfEntry2(&row) && row.InterfaceAndOperStatusFlags.HardwareInterface);
}

uint32_t bd_cards(uint8_t *out, size_t room) {
    size_t n = 0;
    IP_ADAPTER_ADDRESSES *all = adapters();
    for (IP_ADAPTER_ADDRESSES *a = all; a && room - n >= 6; a = a->Next) {
        if (!is_card(a)) continue;
        memcpy(out + n, a->PhysicalAddress, 6);
        n += 6;
    }
    free(all);
    return (uint32_t)n;
}

uint32_t bd_broadcast(uint64_t socket, uint32_t port, const uint8_t *data, size_t len) {
    uint32_t sent = 0;
    BOOL on = TRUE;
    if (setsockopt((SOCKET)socket, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof on)) return 0;
    IP_ADAPTER_ADDRESSES *all = adapters();
    for (IP_ADAPTER_ADDRESSES *a = all; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || is_tunnel(a)) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
            // The last two sizes of a network have no address for everyone.
            if (u->Address.lpSockaddr->sa_family != AF_INET || !u->OnLinkPrefixLength || u->OnLinkPrefixLength > 30) continue;
            struct sockaddr_in to = *(struct sockaddr_in *)u->Address.lpSockaddr;
            to.sin_addr.s_addr |= htonl(~(~0u << (32 - u->OnLinkPrefixLength)));
            to.sin_port = htons((uint16_t)port);
            if (sendto((SOCKET)socket, (const char *)data, (int)len, 0, (struct sockaddr *)&to, sizeof to) == (int)len) sent++;
        }
    }
    free(all);
    return sent;
}

// ---------------------------------------------------------------- clipboard

BOOL bd_view_in_front(uint32_t view); // view_win.c

#define CLIP_MAX (4u << 20)
#define PICTURE_MAX (16u << 20) // as in src/picture.blood
static SRWLOCK clip_lock = SRWLOCK_INIT;
static BOOL watching[BD_VIEWS + 1];
static uint32_t turns[BD_VIEWS + 1]; // counts how often watching began
static DWORD seen[BD_VIEWS + 1]; // 0: nothing yet. Windows never counts to 0
static HANDLE watcher;

// Another program may have it open for a moment.
static BOOL open_clipboard(HWND w) {
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(w)) return TRUE;
        Sleep(5);
    }
    return FALSE;
}

// Password managers mark what they copy. That never leaves this computer. The clipboard is open.
static BOOL is_private(void) {
    static UINT never, ignore, history;
    if (!history) {
        never = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
        ignore = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
        history = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    }
    if (IsClipboardFormatAvailable(never) || IsClipboardFormatAvailable(ignore)) return TRUE;
    HANDLE h = GetClipboardData(history);
    const DWORD *may = h && GlobalSize(h) >= sizeof(DWORD) ? GlobalLock(h) : NULL;
    BOOL secret = may && !*may;
    if (may) GlobalUnlock(h);
    return secret;
}

// The clipboard is open. Lines end in one character on the way, as everywhere but on Windows.
static char *read_text(size_t *len) {
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const WCHAR *w = h ? GlobalLock(h) : NULL;
    if (!w) return NULL;
    size_t most = GlobalSize(h) / sizeof(WCHAR), n = 0;
    while (n < most && w[n]) n++;
    char *text = NULL;
    int size = n && n <= CLIP_MAX ? WideCharToMultiByte(CP_UTF8, 0, w, (int)n, NULL, 0, NULL, NULL) : 0;
    if (size > 0 && (text = malloc((size_t)size))) {
        WideCharToMultiByte(CP_UTF8, 0, w, (int)n, text, size, NULL, NULL);
        size_t at = 0;
        for (int i = 0; i < size; i++)
            if (text[i] != '\r' || i + 1 == size || text[i + 1] != '\n') text[at++] = text[i];
        *len = at;
    }
    GlobalUnlock(h);
    return text;
}

// What browsers and many other programs offer next to pixels.
static UINT png_format(void) {
    static UINT id;
    if (!id) id = RegisterClipboardFormatW(L"PNG");
    return id;
}

// The clipboard is open. There can be a few bytes more than were put there.
static uint8_t *read_png(size_t *len) {
    HANDLE h = GetClipboardData(png_format());
    const void *from = h ? GlobalLock(h) : NULL;
    if (!from) return NULL;
    size_t size = GlobalSize(h);
    // The rounding must not keep out one that just fits.
    uint8_t *png = size && size <= PICTURE_MAX + 4096 ? malloc(size) : NULL;
    if (png) memcpy(png, from, size), *len = size;
    GlobalUnlock(h);
    return png;
}

// Copies the pixels, so that nobody has to wait for the clipboard while they become a PNG. It is open.
static HBITMAP read_pixels(void) {
    HBITMAP b = GetClipboardData(CF_BITMAP);
    return b ? CopyImage(b, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION) : NULL;
}

// Without transparency: programs that mean it offer a PNG, and others leave anything at all in its place.
static uint8_t *to_png(HBITMAP from, size_t *len) {
    IWICImagingFactory *f = NULL;
    IWICBitmap *pixels = NULL;
    IWICFormatConverter *plain = NULL;
    IStream *out = NULL;
    IWICBitmapEncoder *e = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    HGLOBAL mem = NULL;
    STATSTG about = {0};
    uint8_t *png = NULL;
    HRESULT begun = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    HRESULT r = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateBitmapFromHBITMAP(f, from, NULL, WICBitmapIgnoreAlpha, &pixels);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateFormatConverter(f, &plain);
    if (SUCCEEDED(r)) r = IWICFormatConverter_Initialize(plain, (IWICBitmapSource *)pixels, &GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(r)) r = CreateStreamOnHGlobal(NULL, TRUE, &out);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateEncoder(f, &GUID_ContainerFormatPng, NULL, &e);
    if (SUCCEEDED(r)) r = IWICBitmapEncoder_Initialize(e, out, WICBitmapEncoderNoCache);
    if (SUCCEEDED(r)) r = IWICBitmapEncoder_CreateNewFrame(e, &frame, NULL);
    if (SUCCEEDED(r)) r = IWICBitmapFrameEncode_Initialize(frame, NULL);
    if (SUCCEEDED(r)) r = IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)plain, NULL);
    if (SUCCEEDED(r)) r = IWICBitmapFrameEncode_Commit(frame);
    if (SUCCEEDED(r)) r = IWICBitmapEncoder_Commit(e);
    if (SUCCEEDED(r)) r = IStream_Stat(out, &about, STATFLAG_NONAME);
    if (SUCCEEDED(r)) r = GetHGlobalFromStream(out, &mem);
    const void *made = SUCCEEDED(r) && about.cbSize.QuadPart && about.cbSize.QuadPart <= PICTURE_MAX ? GlobalLock(mem) : NULL;
    if (made) {
        size_t size = (size_t)about.cbSize.QuadPart;
        if ((png = malloc(size))) memcpy(png, made, size), *len = size;
        GlobalUnlock(mem);
    }
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (e) IWICBitmapEncoder_Release(e);
    if (out) IStream_Release(out);
    if (plain) IWICFormatConverter_Release(plain);
    if (pixels) IWICBitmap_Release(pixels);
    if (f) IWICImagingFactory_Release(f);
    if (SUCCEEDED(begun)) CoUninitialize();
    return png;
}

static void look(uint32_t side) {
    if (side != BD_HOST && !bd_view_in_front(side)) return;
    AcquireSRWLockExclusive(&clip_lock);
    DWORD now = GetClipboardSequenceNumber();
    uint32_t turn = turns[side];
    char *text = NULL;
    uint8_t *png = NULL;
    HBITMAP pixels = NULL;
    size_t len = 0;
    if (now != seen[side] && open_clipboard(NULL)) {
        // Text comes first: cells of a table have a picture of themselves with them.
        if (!is_private() && !(text = read_text(&len)) && !IsClipboardFormatAvailable(CF_UNICODETEXT) && !(png = read_png(&len))) pixels = read_pixels();
        CloseClipboard();
        seen[side] = now;
    }
    ReleaseSRWLockExclusive(&clip_lock);
    if (text && len && len <= CLIP_MAX) bd_push(&bd_queues[side], (BdEvent){.kind = BD_CLIPBOARD}, text, len);
    free(text);
    if (pixels) {
        png = to_png(pixels, &len);
        DeleteObject(pixels);
    }
    if (!png) return;
    AcquireSRWLockShared(&clip_lock);
    // By now something else may have been copied, or this visit may be over and the next one to someone else.
    BOOL still = watching[side] && turns[side] == turn && seen[side] == now && GetClipboardSequenceNumber() == now;
    if (still) bd_push(&bd_queues[side], (BdEvent){.kind = BD_PICTURE}, png, len);
    ReleaseSRWLockShared(&clip_lock);
    free(png);
}

static DWORD WINAPI watch(void *unused) {
    (void)unused;
    for (;; Sleep(250))
        for (uint32_t i = 0; i <= BD_VIEWS; i++) {
            AcquireSRWLockShared(&clip_lock);
            BOOL on = watching[i];
            ReleaseSRWLockShared(&clip_lock);
            if (on) look(i);
        }
    return 0;
}

void bd_clipboard_watch(uint32_t side, uint32_t on) {
    if (side > BD_VIEWS) return;
    AcquireSRWLockExclusive(&clip_lock);
    // Only direct visits to a computer that is known offer clipboard contents from before the connection.
    if (on && !watching[side]) {
        seen[side] = side != BD_HOST && on != BD_CLIP_CHANGES_ONLY ? 0 : GetClipboardSequenceNumber();
        turns[side]++;
    }
    watching[side] = on != 0;
    if (on && !watcher) watcher = CreateThread(NULL, 0, watch, NULL, 0, NULL);
    ReleaseSRWLockExclusive(&clip_lock);
}

void bd_clipboard_set(uint32_t side, const uint8_t *text, size_t len) {
    if (side > BD_VIEWS || !len || len > CLIP_MAX) return;
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)len, NULL, 0);
    WCHAR *plain = n > 0 ? malloc((size_t)n * sizeof(WCHAR)) : NULL;
    if (!plain) return;
    MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)len, plain, n);
    size_t more = 0;
    for (int i = 0; i < n; i++) more += plain[i] == '\n' && (!i || plain[i - 1] != '\r');
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, ((size_t)n + more + 1) * sizeof(WCHAR));
    WCHAR *to = mem ? GlobalLock(mem) : NULL;
    if (to) {
        size_t at = 0;
        for (int i = 0; i < n; i++) {
            if (plain[i] == '\n' && (!i || plain[i - 1] != '\r')) to[at++] = '\r';
            to[at++] = plain[i];
        }
        to[at] = 0;
        GlobalUnlock(mem);
    }
    free(plain);
    if (!to) {
        GlobalFree(mem);
        return;
    }
    AcquireSRWLockExclusive(&clip_lock);
    // Whoever puts something on the clipboard has to be a window, even one that is never seen.
    HWND w = CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    if (w && open_clipboard(w)) {
        // The same text again is not a change. Without this, two computers that visit each other
        // would pass it back and forth forever.
        size_t have = 0;
        char *old = read_text(&have);
        BOOL same = old && have == len && !memcmp(old, text, len);
        free(old);
        if (!same) {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, mem)) mem = NULL;
        }
        CloseClipboard();
        // What came from this side is not news to it. To the others it is.
        seen[side] = GetClipboardSequenceNumber();
    }
    if (w) DestroyWindow(w);
    ReleaseSRWLockExclusive(&clip_lock);
    if (mem) GlobalFree(mem);
}

// A copy that the clipboard can take over.
static HGLOBAL global_of(const void *data, size_t len) {
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, len);
    void *to = mem ? GlobalLock(mem) : NULL;
    if (!to) {
        if (mem) GlobalFree(mem);
        return NULL;
    }
    memcpy(to, data, len);
    GlobalUnlock(mem);
    return mem;
}

// The pixels as Windows wants them: blue first, and the bottom row on top.
static HGLOBAL bitmap_of(const uint8_t *rgba, uint32_t w, uint32_t h) {
    size_t row = (size_t)w * 4;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPV5HEADER) + row * h);
    BITMAPV5HEADER *head = mem ? GlobalLock(mem) : NULL;
    if (!head) {
        if (mem) GlobalFree(mem);
        return NULL;
    }
    *head = (BITMAPV5HEADER){
        .bV5Size = sizeof *head, .bV5Width = (LONG)w, .bV5Height = (LONG)h, .bV5Planes = 1, .bV5BitCount = 32, .bV5Compression = BI_BITFIELDS,
        .bV5SizeImage = (DWORD)(row * h), .bV5RedMask = 0x00FF0000, .bV5GreenMask = 0x0000FF00, .bV5BlueMask = 0x000000FF, .bV5AlphaMask = 0xFF000000,
        .bV5CSType = LCS_sRGB, .bV5Intent = LCS_GM_IMAGES};
    uint8_t *to = (uint8_t *)(head + 1);
    for (uint32_t y = h; y-- > 0;) {
        const uint8_t *from = rgba + row * y;
        for (uint32_t x = 0; x < w; x++, from += 4, to += 4) to[0] = from[2], to[1] = from[1], to[2] = from[0], to[3] = from[3];
    }
    GlobalUnlock(mem);
    return mem;
}

// Both as a PNG, which keeps transparency for the programs that know it, and as pixels for all others.
void bd_clipboard_picture(uint32_t side, const uint8_t *png, size_t len, const uint8_t *rgba, size_t size, uint32_t w, uint32_t h) {
    if (side > BD_VIEWS || !len || len > PICTURE_MAX || !w || !h || w > INT32_MAX || h > INT32_MAX || size > INT32_MAX || size / 4 / w < h) return;
    HGLOBAL file = global_of(png, len), pixels = bitmap_of(rgba, w, h);
    AcquireSRWLockExclusive(&clip_lock);
    HWND o = file && pixels ? CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL) : NULL;
    if (o && open_clipboard(o)) {
        // As with text, the same again is not a change.
        size_t have = 0;
        uint8_t *old = read_png(&have);
        BOOL same = old && have >= len && !memcmp(old, png, len);
        free(old);
        if (!same) {
            EmptyClipboard();
            if (SetClipboardData(png_format(), file)) file = NULL;
            if (SetClipboardData(CF_DIBV5, pixels)) pixels = NULL;
        }
        CloseClipboard();
        seen[side] = GetClipboardSequenceNumber();
    }
    if (o) DestroyWindow(o);
    ReleaseSRWLockExclusive(&clip_lock);
    if (file) GlobalFree(file);
    if (pixels) GlobalFree(pixels);
}

// Whoever has it typed somewhere means what they copied, also out of a password manager.
uint32_t bd_clipboard_text(uint8_t *out, size_t room) {
    char *text = NULL;
    size_t len = 0;
    AcquireSRWLockExclusive(&clip_lock);
    if (open_clipboard(NULL)) {
        text = read_text(&len);
        // It only reads what the clipboard sync would carry.
        if (!text && IsClipboardFormatAvailable(CF_UNICODETEXT)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            if (h && GlobalSize(h) > CLIP_MAX) len = CLIP_MAX;
        }
        CloseClipboard();
    }
    ReleaseSRWLockExclusive(&clip_lock);
    if (text && len <= room) memcpy(out, text, len);
    free(text);
    return (uint32_t)len;
}

// DragQueryFile would look for each of them from the first one on, which takes seconds once there are many.
char *bd_file_paths(HGLOBAL drop, size_t *len) {
    size_t size = GlobalSize(drop), units = 0, at = 0;
    const DROPFILES *files = size > sizeof *files ? GlobalLock(drop) : NULL;
    const char *list = files && files->pFiles < size ? (const char *)files + files->pFiles : NULL;
    WCHAR *wide = calloc(size + 2, sizeof *wide);
    char *all = NULL;
    // Very old programs still write them in the characters of their country.
    if (list && wide && files->fWide) memcpy(wide, list, units = (size - files->pFiles) / 2 * 2), units /= 2;
    else if (list && wide) units = (size_t)MultiByteToWideChar(CP_ACP, 0, list, (int)(size - files->pFiles), wide, (int)size);
    // An empty one is the end of the list.
    while (at < units && wide[at]) at += wcslen(wide + at) + 1;
    // With a name among them that is no UTF-16 there is no list: something else would be sent in its place.
    int n = at ? WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, (int)at, NULL, 0, NULL, NULL) : 0;
    if (n > 0 && (all = malloc((size_t)n))) WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, (int)at, all, n, NULL, NULL);
    *len = all ? (size_t)n : 0;
    free(wide);
    if (files) GlobalUnlock(drop);
    return all;
}

static UINT stands_in(void) { return RegisterClipboardFormatW(L"BloodDesk Stand-in"); } // marks what is no file of anyone here

// The window of this program and the one that shares this computer in the background are not the same. Without the mark, two
// computers that visit each other would copy the same files back and forth forever.
uint32_t bd_clipboard_has_files(void) { return IsClipboardFormatAvailable(CF_HDROP) && !IsClipboardFormatAvailable(stands_in()); }

uint32_t bd_clipboard_files(uint8_t *out, size_t room) {
    char *paths = NULL;
    size_t len = 0;
    AcquireSRWLockExclusive(&clip_lock);
    if (open_clipboard(NULL)) {
        HANDLE h = GetClipboardData(CF_HDROP);
        if (h) paths = bd_file_paths(h, &len);
        CloseClipboard();
    }
    ReleaseSRWLockExclusive(&clip_lock);
    if (paths && len <= room) memcpy(out, paths, len);
    free(paths);
    return (uint32_t)len;
}

// ---------------------------------------------------------------- files that were copied on the other computer

#define PATH_UNITS 32768u // no path is longer
#define LINGER_MS 5000u   // what was pasted just before something else was copied
#define STANDS_MAX 16     // that many stand in at once, with those before the last one. Whoever copies that often does it to do harm
#define BLIND_MS 1500u    // Explorer overlooks what turns up in a folder for about a second after something was pasted there

// A file that stands in for them has a thread, whose window put it on the clipboard. Windows tells that window of each new
// file in a folder, and also once something else was copied.
typedef struct {
    uint32_t side, whose, which, turn;
    WCHAR path[MAX_PATH], found[PATH_UNITS];
} Stand;

static LONG stands; // how many threads there are for that

// All guarded by clip_lock: which of them is wanted, which one got onto the clipboard last, and the clipboard that has it, or 0.
static uint32_t stand_turn, stand_ready;
static DWORD stand_is;
static CONDITION_VARIABLE stand_news = CONDITION_VARIABLE_INIT;

static void make_empty(const WCHAR *path) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}

// Has Explorer look at a folder again once it overlooks nothing there any more.
static DWORD WINAPI look_again(void *folder) {
    Sleep(BLIND_MS);
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, folder, NULL);
    free(folder);
    return 0;
}

// Something turned up at `at`. Only the name of ours means something here, which no other file has.
static void find_landed(Stand *s, WCHAR *at) {
    const WCHAR *mine = wcsrchr(s->path, '\\');
    WCHAR *last = wcsrchr(at, '\\');
    // It is told more than once, also after it has gone.
    if (!mine || !last || _wcsicmp(last, mine) || !_wcsicmp(at, s->path) || GetFileAttributesW(at) == INVALID_FILE_ATTRIBUTES) return;
    // A drive keeps what is behind its colon.
    int units = (int)(last - at) + (last == at + 2 && at[1] == ':');
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, at, units, NULL, 0, NULL, NULL);
    char *folder = n > 0 ? malloc((size_t)n) : NULL;
    if (folder) {
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, at, units, folder, n, NULL, NULL);
        bd_push(&bd_queues[s->side], (BdEvent){.kind = BD_PARCEL, .a = s->whose, .b = BD_PARCEL_LANDED, .c = s->which}, folder, (size_t)n);
        free(folder);
    }
    // Whoever looks for viruses may have it open.
    for (int i = 0; i < 10 && !DeleteFileW(at) && GetLastError() != ERROR_FILE_NOT_FOUND; i++) Sleep(20);
    // Explorer shows it for good otherwise, as it only gets to know the file once that is gone.
    SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, at, NULL);
    // The first of the files that come in its place may be there before that, and would never be shown.
    at[units] = 0;
    WCHAR *again = _wcsdup(at);
    HANDLE thread = again ? CreateThread(NULL, 0, look_again, again, 0, NULL) : NULL;
    if (thread) CloseHandle(thread);
    else free(again);
    // It can also have been moved there. It can be pasted again all the same.
    make_empty(s->path);
}

static LRESULT CALLBACK on_stand(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    Stand *s = (Stand *)GetWindowLongPtrW(w, GWLP_USERDATA);
    if (msg == WM_APP && s) {
        PIDLIST_ABSOLUTE *ids = NULL;
        LONG what = 0;
        HANDLE news = SHChangeNotification_Lock((HANDLE)wp, (DWORD)lp, &ids, &what);
        PCIDLIST_ABSOLUTE id = news ? ids[what == SHCNE_RENAMEITEM] : NULL;
        BOOL known = id && SHGetPathFromIDListEx(id, s->found, PATH_UNITS, GPFIDL_DEFAULT);
        if (news) SHChangeNotification_Unlock(news);
        if (known) find_landed(s, s->found);
        return 0;
    }
    // Whoever copies something waits for the answer to this one. No lock is safe in here: this program may be the one.
    if (msg == WM_DESTROYCLIPBOARD) SetTimer(w, 1, LINGER_MS, NULL);
    if (msg == WM_TIMER) PostQuitMessage(0);
    return DefWindowProcW(w, msg, wp, lp);
}

// The clipboard is open, and takes it over.
static BOOL give(UINT format, HGLOBAL mem) {
    if (mem && SetClipboardData(format, mem)) return TRUE;
    if (mem) GlobalFree(mem);
    return FALSE;
}

static BOOL put_stand_in(HWND w, const WCHAR *path) {
    struct {
        DROPFILES head;
        WCHAR list[MAX_PATH + 1]; // an empty one is the end of it
    } files = {.head = {.pFiles = sizeof files.head, .fWide = TRUE}};
    static const DWORD copies = DROPEFFECT_COPY; // it would be moved otherwise if someone cut something before
    memcpy(files.list, path, wcslen(path) * sizeof *path);
    if (!open_clipboard(w)) return FALSE;
    // First the mark: from then on nobody takes it for a file of someone here.
    BOOL ok = EmptyClipboard() && give(stands_in(), global_of(&copies, sizeof copies)) && give(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), global_of(&copies, sizeof copies))
        && give(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT), global_of(&copies, sizeof copies)) && give(CF_HDROP, global_of(&files, sizeof files));
    if (!ok) EmptyClipboard();
    CloseClipboard();
    return ok;
}

// A name that nobody else has, in a folder for temporary files as Explorer calls it.
static BOOL name_stand_in(WCHAR *path) {
    WCHAR folder[MAX_PATH];
    LARGE_INTEGER now;
    DWORD n = GetTempPathW(MAX_PATH, folder);
    if (!n || n >= MAX_PATH || !(n = GetLongPathNameW(folder, folder, MAX_PATH)) || n >= MAX_PATH - 32) return FALSE;
    memcpy(folder + n, L"BloodDesk", sizeof L"BloodDesk");
    CreateDirectoryW(folder, NULL);
    QueryPerformanceCounter(&now);
    return swprintf(path, MAX_PATH, L"%ls\\BloodDesk %08lx", folder, now.LowPart ^ GetCurrentProcessId() << 16) > 0;
}

static DWORD WINAPI stand(void *its) {
    static const ITEMIDLIST desktop; // that one is empty, and everything is in there
    Stand *s = its;
    HRESULT begun = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    HWND w = name_stand_in(s->path) ? CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL) : NULL;
    ULONG hears = 0;
    if (w) {
        SHChangeNotifyEntry all = {&desktop, TRUE};
        SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR)s);
        SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)on_stand);
        hears = SHChangeNotifyRegister(w, SHCNRF_ShellLevel | SHCNRF_NewDelivery, SHCNE_CREATE | SHCNE_RENAMEITEM, WM_APP, 1, &all);
        make_empty(s->path);
    }
    AcquireSRWLockExclusive(&clip_lock);
    // By now another one may be wanted, or none. Without a file there is nothing to paste.
    BOOL ok = hears && stand_turn == s->turn && GetFileAttributesW(s->path) != INVALID_FILE_ATTRIBUTES && put_stand_in(w, s->path);
    if (ok) stand_is = seen[BD_HOST] = GetClipboardSequenceNumber(), stand_ready = s->turn;
    else if (stand_turn == s->turn) stand_turn++; // nobody has to wait for it
    ReleaseSRWLockExclusive(&clip_lock);
    WakeAllConditionVariable(&stand_news);
    for (MSG m; ok && GetMessageW(&m, NULL, 0, 0) > 0;) DispatchMessageW(&m);
    if (hears) SHChangeNotifyDeregister(hears);
    if (w) DestroyWindow(w), DeleteFileW(s->path);
    if (SUCCEEDED(begun)) CoUninitialize();
    free(s);
    InterlockedDecrement(&stands);
    return 0;
}

uint64_t bd_clipboard_offer(uint32_t side, uint32_t whose, uint32_t which) {
    // The system itself could write anywhere, also where whoever pastes it may not.
    Stand *s = bd_is_person() && (side == BD_FETCH || bd_is_shared()) ? calloc(1, sizeof *s) : NULL;
    if (!s) return 0;
    if (InterlockedIncrement(&stands) > STANDS_MAX) {
        InterlockedDecrement(&stands);
        free(s);
        bd_clipboard_withdraw(); // whatever is there is not what was copied last
        return 0;
    }
    AcquireSRWLockExclusive(&clip_lock);
    uint32_t turn = ++stand_turn;
    s->side = side, s->whose = whose, s->which = which, s->turn = turn; // the one before is still there, and can be withdrawn, until this one takes its place
    HANDLE thread = CreateThread(NULL, 0, stand, s, 0, NULL);
    if (thread) CloseHandle(thread);
    else InterlockedDecrement(&stands), free(s);
    // Explorer has a part in it, and may hang.
    while (thread && stand_turn == turn && stand_ready != turn && SleepConditionVariableSRW(&stand_news, &clip_lock, 2000, 0)) {}
    DWORD now = stand_turn == turn && stand_ready == turn ? stand_is : 0;
    if (!now && stand_turn == turn) stand_turn++; // too late from now on
    ReleaseSRWLockExclusive(&clip_lock);
    return now;
}

void bd_clipboard_withdraw(void) {
    AcquireSRWLockExclusive(&clip_lock);
    stand_turn++;
    if (stand_is && open_clipboard(NULL)) {
        if (GetClipboardSequenceNumber() == stand_is) EmptyClipboard();
        CloseClipboard();
    }
    stand_is = 0;
    ReleaseSRWLockExclusive(&clip_lock);
}

uint32_t bd_files_in_front(void) {
    WCHAR name[32];
    HWND w = GetForegroundWindow();
    return w && GetClassNameW(w, name, ARRAYSIZE(name)) && (!wcscmp(name, L"CabinetWClass") || !wcscmp(name, L"Progman") || !wcscmp(name, L"WorkerW"));
}

uint64_t bd_clipboard_revision(void) { return GetClipboardSequenceNumber(); }

// Only short codes and the rotating password. Exclude them from history and roaming, and do
// not replace anything someone copied while we were waiting for the network.
uint32_t bd_clipboard_private(uint64_t revision, const uint8_t *text, size_t len) {
    if (!len || len > 512) return 0;
    UINT exclude = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    if (!exclude) return 0;
    HGLOBAL flag = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (len + 1) * sizeof(WCHAR));
    WCHAR *to = mem ? GlobalLock(mem) : NULL;
    int n = to ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, to, (int)len) : 0;
    if (to) GlobalUnlock(mem);
    if (n && flag) {
        HWND w = CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
        if (w && open_clipboard(w)) {
            if (GetClipboardSequenceNumber() == revision && EmptyClipboard() && SetClipboardData(exclude, flag)) {
                flag = NULL;
                if (SetClipboardData(CF_UNICODETEXT, mem)) mem = NULL;
            }
            CloseClipboard();
        }
        if (w) DestroyWindow(w);
    }
    if (flag) GlobalFree(flag);
    if (mem) GlobalFree(mem);
    return n && !mem;
}

static BOOL secret_name(const uint8_t *name, size_t len, WCHAR *out, size_t room) {
    static const WCHAR ours[] = L"BloodDesk:";
    size_t at = ARRAYSIZE(ours) - 1;
    if (!len || len >= room - at) return FALSE;
    memcpy(out, ours, sizeof ours);
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)name, (int)len, out + at, (int)(room - at - 1));
    if (n > 0) out[at + (size_t)n] = 0;
    return n > 0;
}

int32_t bd_secret_keep(const uint8_t *name, size_t name_len, const uint8_t *secret, size_t len) {
    WCHAR which[256], who[] = L"BloodDesk";
    if (len > CRED_MAX_CREDENTIAL_BLOB_SIZE || !secret_name(name, name_len, which, ARRAYSIZE(which))) return 0;
    // Only for this account on this computer. It does not roam.
    CREDENTIALW new = {.Type = CRED_TYPE_GENERIC, .TargetName = which, .UserName = who, .CredentialBlob = (BYTE *)secret, .CredentialBlobSize = (DWORD)len, .Persist = CRED_PERSIST_LOCAL_MACHINE};
    return CredWriteW(&new, 0) != 0;
}

int32_t bd_secret_find(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_len) {
    WCHAR which[256];
    CREDENTIALW *found = NULL;
    if (!secret_name(name, name_len, which, ARRAYSIZE(which)) || !CredReadW(which, CRED_TYPE_GENERIC, 0, &found)) return 0;
    BOOL fits = found->CredentialBlobSize == out_len;
    if (fits) memcpy(out, found->CredentialBlob, out_len);
    SecureZeroMemory(found->CredentialBlob, found->CredentialBlobSize);
    CredFree(found);
    return fits;
}

int32_t bd_secret_forget(const uint8_t *name, size_t name_len) {
    WCHAR which[256];
    return secret_name(name, name_len, which, ARRAYSIZE(which)) && CredDeleteW(which, CRED_TYPE_GENERIC, 0);
}
