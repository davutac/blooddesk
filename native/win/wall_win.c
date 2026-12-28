// The Windows firewall. It asks about a new program once, and whoever closes that question or picks the
// wrong network has a BloodDesk that visits others but that nobody finds. Nothing tells them, so this does.
#include "bd_helper.h"
#include <initguid.h>
#include <netfw.h>
#include <netlistmgr.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <oleauto.h>
#include <shellapi.h>
#include <stdlib.h>
#include <wchar.h>

#define PORTS L"47800,47801" // bd.wire.PORT and DISCOVERY_PORT
#define PORT 47800
#ifndef NET_FW_IP_PROTOCOL_ANY
#define NET_FW_IP_PROTOCOL_ANY 256
#endif

#define AT_HOME (NET_FW_PROFILE2_DOMAIN | NET_FW_PROFILE2_PRIVATE)
#define FREE(p) ((p) ? ((void)(p)->lpVtbl->Release(p), (p) = NULL) : NULL)

static BOOL is_me(const WCHAR *program, const WCHAR *me) {
    WCHAR full[MAX_PATH];
    DWORD n = program ? ExpandEnvironmentStringsW(program, full, MAX_PATH) : 0;
    return n && n <= MAX_PATH && CompareStringOrdinal(full, -1, me, -1, TRUE) == CSTR_EQUAL;
}

// Calls `see` for every rule about what comes in.
typedef void (*See)(INetFwRule *rule, void *its);

static HRESULT each_rule(INetFwPolicy2 *policy, See see, void *its) {
    INetFwRules *rules = NULL;
    IUnknown *some = NULL;
    IEnumVARIANT *all = NULL;
    HRESULT r = INetFwPolicy2_get_Rules(policy, &rules);
    if (SUCCEEDED(r)) r = INetFwRules_get__NewEnum(rules, &some);
    if (SUCCEEDED(r)) r = IUnknown_QueryInterface(some, &IID_IEnumVARIANT, (void **)&all);
    for (VARIANT v; SUCCEEDED(r); VariantClear(&v)) {
        ULONG got = 0;
        VariantInit(&v);
        if (IEnumVARIANT_Next(all, 1, &v, &got) != S_OK || !got) break;
        INetFwRule *rule = NULL;
        NET_FW_RULE_DIRECTION way = NET_FW_RULE_DIR_OUT;
        if (v.vt == VT_DISPATCH && SUCCEEDED(IDispatch_QueryInterface(v.pdispVal, &IID_INetFwRule, (void **)&rule)) && SUCCEEDED(INetFwRule_get_Direction(rule, &way)) && way == NET_FW_RULE_DIR_IN) see(rule, its);
        FREE(rule);
    }
    FREE(all);
    FREE(some);
    FREE(rules);
    return r;
}

// ---------------------------------------------------------------- looking

typedef struct {
    WCHAR me[MAX_PATH];
    long let_in, shut; // NET_FW_PROFILE2_*
} Verdict;

static BOOL has_port(const WCHAR *list) {
    if (!list || !*list || !wcscmp(list, L"*")) return TRUE;
    for (const WCHAR *p = list; p; p = wcschr(p, ','), p += p != NULL) {
        WCHAR *end;
        long from = wcstol(p, &end, 10), to = *end == '-' ? wcstol(end + 1, NULL, 10) : from;
        if (from <= PORT && PORT <= to) return TRUE;
    }
    return FALSE;
}

static BOOL is_any(const WCHAR *text) { return !text || !*text || !wcscmp(text, L"*") || !_wcsicmp(text, L"All"); }

static void weigh(INetFwRule *rule, void *its) {
    Verdict *v = its;
    INetFwRule3 *more = NULL;
    BSTR program = NULL, service = NULL, ports = NULL, here = NULL, there = NULL, kinds = NULL, package = NULL, owner = NULL;
    VARIANT_BOOL on = VARIANT_FALSE;
    NET_FW_ACTION action = NET_FW_ACTION_ALLOW;
    long protocol = 0, where = 0;
    if (FAILED(INetFwRule_get_Enabled(rule, &on)) || !on) return;
    if (FAILED(INetFwRule_get_Protocol(rule, &protocol)) || (protocol != NET_FW_IP_PROTOCOL_UDP && protocol != NET_FW_IP_PROTOCOL_ANY)) return;
    if (FAILED(INetFwRule_get_Profiles(rule, &where)) || FAILED(INetFwRule_get_Action(rule, &action))) return;
    INetFwRule_get_ApplicationName(rule, &program);
    INetFwRule_get_ServiceName(rule, &service);
    INetFwRule_get_LocalPorts(rule, &ports);
    INetFwRule_get_LocalAddresses(rule, &here);
    INetFwRule_get_RemoteAddresses(rule, &there);
    INetFwRule_get_InterfaceTypes(rule, &kinds);
    // Apps from the Store have rules that name no program. They still are for that app only, and give
    // themselves away by the user who installed it.
    if (SUCCEEDED(INetFwRule_QueryInterface(rule, &IID_INetFwRule3, (void **)&more))) INetFwRule3_get_LocalAppPackageId(more, &package), INetFwRule3_get_LocalUserOwner(more, &owner);
    BOOL whole = (!program || !*program) && (!package || !*package) && (!owner || !*owner);
    BOOL ours = (whole || is_me(program, v->me)) && (!service || !*service) && has_port(ports) &&
        is_any(here) && is_any(kinds) && (is_any(there) || (action == NET_FW_ACTION_ALLOW && wcsstr(there, L"LocalSubnet")));
    if (ours && action == NET_FW_ACTION_ALLOW) v->let_in |= where;
    if (ours && action == NET_FW_ACTION_BLOCK) v->shut |= where;
    FREE(more);
    SysFreeString(program), SysFreeString(service), SysFreeString(ports), SysFreeString(here), SysFreeString(there), SysFreeString(kinds), SysFreeString(package), SysFreeString(owner);
}

// What Windows takes the networks for that lead further than this computer, as NET_FW_PROFILE2_*. Tunnels
// and the networks of virtual machines do not count.
static long networks(void) {
    INetworkListManager *list = NULL;
    IEnumNetworkConnections *all = NULL;
    IP_ADAPTER_ADDRESSES *cards = NULL;
    ULONG size = 32 << 10, r = ERROR_BUFFER_OVERFLOW;
    long found = 0;
    for (int i = 0; i < 4 && r == ERROR_BUFFER_OVERFLOW; i++) {
        free(cards);
        cards = malloc(size);
        if (!cards) return 0;
        r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS, NULL, cards, &size);
    }
    if (!r && SUCCEEDED(CoCreateInstance(&CLSID_NetworkListManager, NULL, CLSCTX_ALL, &IID_INetworkListManager, (void **)&list))) INetworkListManager_GetNetworkConnections(list, &all);
    for (INetworkConnection *one = NULL; all && IEnumNetworkConnections_Next(all, 1, &one, NULL) == S_OK && one; FREE(one)) {
        INetwork *net = NULL;
        NLM_NETWORK_CATEGORY kind;
        GUID id;
        WCHAR wide[40];
        char name[40];
        if (FAILED(INetworkConnection_GetAdapterId(one, &id)) || !StringFromGUID2(&id, wide, 40)) continue;
        WideCharToMultiByte(CP_ACP, 0, wide, -1, name, sizeof name, NULL, NULL);
        for (IP_ADAPTER_ADDRESSES *a = cards; a; a = a->Next) {
            if (_stricmp(a->AdapterName, name) || a->OperStatus != IfOperStatusUp || !a->FirstGatewayAddress || a->IfType == IF_TYPE_PPP || a->IfType == IF_TYPE_TUNNEL || a->IfType == IF_TYPE_PROP_VIRTUAL) continue;
            if (SUCCEEDED(INetworkConnection_GetNetwork(one, &net)) && SUCCEEDED(INetwork_GetCategory(net, &kind)))
                found |= kind == NLM_NETWORK_CATEGORY_PUBLIC ? NET_FW_PROFILE2_PUBLIC : kind == NLM_NETWORK_CATEGORY_PRIVATE ? NET_FW_PROFILE2_PRIVATE : NET_FW_PROFILE2_DOMAIN;
            FREE(net);
        }
    }
    FREE(all);
    FREE(list);
    free(cards);
    return found;
}

// BD_WALLED, BD_PUBLIC or 0, also when it cannot tell.
static LONG look(void) {
    INetFwPolicy2 *policy = NULL;
    INetFwProducts *others = NULL;
    Verdict v = {0};
    LONG answer = 0;
    long count = 0, kept_out = 0, all = networks();
    DWORD n = GetModuleFileNameW(NULL, v.me, MAX_PATH);
    if (!all || !n || n == MAX_PATH) return 0;
    // With another firewall installed, what this one would do says nothing.
    if (SUCCEEDED(CoCreateInstance(&CLSID_NetFwProducts, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwProducts, (void **)&others))) INetFwProducts_get_Count(others, &count);
    FREE(others);
    if (count || FAILED(CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&policy))) return 0;
    if (SUCCEEDED(each_rule(policy, weigh, &v))) {
        for (long one = NET_FW_PROFILE2_DOMAIN; one <= NET_FW_PROFILE2_PUBLIC; one <<= 1) {
            VARIANT_BOOL on = VARIANT_FALSE, nobody = VARIANT_FALSE;
            NET_FW_ACTION rest = NET_FW_ACTION_ALLOW;
            if (!(all & one) || FAILED(INetFwPolicy2_get_FirewallEnabled(policy, one, &on)) || !on) continue;
            INetFwPolicy2_get_BlockAllInboundTraffic(policy, one, &nobody);
            INetFwPolicy2_get_DefaultInboundAction(policy, one, &rest);
            if (nobody || v.shut & one || (rest == NET_FW_ACTION_BLOCK && !(v.let_in & one))) kept_out |= one;
        }
        answer = kept_out & AT_HOME ? BD_WALLED : kept_out ? BD_PUBLIC : 0;
    }
    FREE(policy);
    return answer;
}

static volatile LONG known, looking, stale;

static DWORD WINAPI look_again(void *unused) {
    (void)unused;
    HRESULT begun = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    InterlockedExchange(&known, look());
    if (SUCCEEDED(begun)) CoUninitialize();
    InterlockedExchange(&looking, 0);
    return 0;
}

uint32_t bd_wall(void) {
    static volatile LONG64 at;
    LONG64 now = (LONG64)GetTickCount64(), last = InterlockedCompareExchange64(&at, 0, 0);
    // Someone who is told about it changes it now, others hardly ever.
    if ((!last || now - last > (known ? 1500 : 10000) || InterlockedExchange(&stale, 0)) && !InterlockedExchange(&looking, 1)) {
        InterlockedExchange64(&at, now);
        if (!QueueUserWorkItem(look_again, NULL, WT_EXECUTELONGFUNCTION)) InterlockedExchange(&looking, 0);
    }
    return (uint32_t)known;
}

// ---------------------------------------------------------------- letting others in

// Only this program, only its two ports, and not on public networks.
uint32_t bd_wall_door(const WCHAR *title, const WCHAR *program, int on) {
    INetFwPolicy2 *policy = NULL;
    INetFwRules *rules = NULL;
    INetFwRule *rule = NULL;
    BSTR name = SysAllocString(title), path = SysAllocString(program), ports = SysAllocString(PORTS);
    HRESULT begun = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED), r = E_OUTOFMEMORY;
    if (name && path && ports) r = CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&policy);
    if (SUCCEEDED(r)) r = INetFwPolicy2_get_Rules(policy, &rules);
    if (SUCCEEDED(r)) INetFwRules_Remove(rules, name); // the one from last time
    if (SUCCEEDED(r) && on) {
        r = CoCreateInstance(&CLSID_NetFwRule, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwRule, (void **)&rule);
        if (SUCCEEDED(r)) r = INetFwRule_put_Name(rule, name);
        if (SUCCEEDED(r)) r = INetFwRule_put_ApplicationName(rule, path);
        if (SUCCEEDED(r)) r = INetFwRule_put_Protocol(rule, NET_FW_IP_PROTOCOL_UDP);
        if (SUCCEEDED(r)) r = INetFwRule_put_LocalPorts(rule, ports);
        if (SUCCEEDED(r)) r = INetFwRule_put_Direction(rule, NET_FW_RULE_DIR_IN);
        if (SUCCEEDED(r)) r = INetFwRule_put_Profiles(rule, AT_HOME);
        if (SUCCEEDED(r)) r = INetFwRule_put_Action(rule, NET_FW_ACTION_ALLOW);
        if (SUCCEEDED(r)) r = INetFwRule_put_Enabled(rule, VARIANT_TRUE);
        if (SUCCEEDED(r)) r = INetFwRules_Add(rules, rule);
    }
    FREE(rule);
    FREE(rules);
    FREE(policy);
    if (SUCCEEDED(begun)) CoUninitialize();
    SysFreeString(name), SysFreeString(path), SysFreeString(ports);
    // Without the firewall's own service there is no firewall, and nothing to open.
    return SUCCEEDED(r) || !on || r == HRESULT_FROM_WIN32(EPT_S_NOT_REGISTERED) ? 0 : (uint32_t)r;
}

// Saying no to Windows' own question leaves a rule that shuts this program out, and it beats every other.
static void lift(INetFwRule *rule, void *its) {
    NET_FW_ACTION action = NET_FW_ACTION_ALLOW;
    BSTR program = NULL;
    if (SUCCEEDED(INetFwRule_get_Action(rule, &action)) && action == NET_FW_ACTION_BLOCK && SUCCEEDED(INetFwRule_get_ApplicationName(rule, &program)) && is_me(program, its)) INetFwRule_put_Enabled(rule, VARIANT_FALSE);
    SysFreeString(program);
}

static uint32_t open_for(const WCHAR *title, WCHAR *program) {
    INetFwPolicy2 *policy = NULL;
    HRESULT begun = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&policy))) each_rule(policy, lift, program);
    FREE(policy);
    if (SUCCEEDED(begun)) CoUninitialize();
    return bd_wall_door(title, program, 1);
}

uint32_t bd_wall_open(void) {
    WCHAR me[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, me, MAX_PATH);
    if (!n || n == MAX_PATH) return ERROR_BAD_PATHNAME;
    if (!bd_is_admin()) return bd_as_admin(L"firewall");
    uint32_t e = open_for(L"BloodDesk", me);
    // The one in the background is another copy, and it may be the one that is shut out.
    if (!e && bd_service_there() && bd_program(me)) e = open_for(BD_DOOR, me);
    return e;
}

static DWORD WINAPI ask(void *unused) {
    (void)unused;
    bd_wall_open();
    InterlockedExchange(&stale, 1);
    return 0;
}

// Windows' question takes as long as the owner does.
void bd_ask_access(uint32_t what) {
    if (what == BD_PUBLIC) ShellExecuteW(NULL, L"open", L"ms-settings:network-status", NULL, NULL, SW_SHOWNORMAL);
    if (what == BD_WALLED) QueueUserWorkItem(ask, NULL, WT_EXECUTELONGFUNCTION);
}
