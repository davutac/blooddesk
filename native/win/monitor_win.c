// BloodDesk's own virtual monitor: asking for it during a visit, and setting it up. Its driver is in
// monitor/, and scripts/package-windows.ps1 puts it into the program.
#include "bd_helper.h"
#include "bd_monitor.h"
#include <initguid.h>
#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <wchar.h>
#include <cfgmgr32.h>
#include <devguid.h>
#include <devpkey.h>
#include <ncrypt.h>
#include <newdev.h>
#include <sddl.h>
#include <setupapi.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <mscat.h>

// ---------------------------------------------------------------- asking for it

static const GUID DOOR = BD_MONITOR_INTERFACE;

static HANDLE open_door(void) {
    WCHAR path[1024];
    if (CM_Get_Device_Interface_ListW((GUID *)&DOOR, NULL, path, ARRAYSIZE(path), CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || !path[0]) return INVALID_HANDLE_VALUE;
    return CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static BOOL wish(HANDLE door, BdWish w) {
    DWORD n = 0;
    return DeviceIoControl(door, BD_MONITOR_WISH, &w, sizeof w, NULL, 0, &n, NULL);
}

// Whether the desktop is on our monitor by now, and which one Windows says that is.
static BOOL find_ours(DISPLAYCONFIG_DEVICE_INFO_HEADER *which) {
    UINT32 n = 0, k = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n, &k) != ERROR_SUCCESS || !n) return FALSE;
    DISPLAYCONFIG_PATH_INFO *paths = calloc(n, sizeof *paths);
    DISPLAYCONFIG_MODE_INFO *modes = calloc(k ? k : 1, sizeof *modes);
    BOOL lit = FALSE;
    if (!paths || !modes || QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n, paths, &k, modes, NULL) != ERROR_SUCCESS) n = 0;
    for (UINT32 i = 0; !lit && i < n; i++) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME t = {.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof t, paths[i].targetInfo.adapterId, paths[i].targetInfo.id}};
        lit = DisplayConfigGetDeviceInfo(&t.header) == ERROR_SUCCESS && wcsstr(t.monitorDevicePath, BD_MONITOR_NAME);
        which->adapterId = t.header.adapterId, which->id = t.header.id;
    }
    free(paths);
    free(modes);
    return lit;
}

static BOOL is_lit(void) {
    DISPLAYCONFIG_DEVICE_INFO_HEADER which;
    return find_ours(&which);
}

// Whether our monitor shows HDR. -1: it cannot. The headers of some toolchains lack what these take.
static int get_hdr(DISPLAYCONFIG_DEVICE_INFO_HEADER which) {
    struct {
        DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        UINT32 bits, encoding, depth, mode;
    } now = {.header = which};
    now.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)15, now.header.size = sizeof now; // since Windows 11 24H2
    if (DisplayConfigGetDeviceInfo(&now.header) == ERROR_SUCCESS) return now.bits & 1 << 4 ? now.mode == 2 : -1;
    now.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)9, now.header.size = sizeof now - sizeof now.mode;
    if (DisplayConfigGetDeviceInfo(&now.header) == ERROR_SUCCESS) return now.bits & 1 ? (now.bits & 2) != 0 : -1;
    return -1;
}

static BOOL set_hdr(DISPLAYCONFIG_DEVICE_INFO_HEADER which, BOOL on) {
    struct {
        DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        UINT32 on;
    } to = {.header = which, .on = on != 0};
    to.header.size = sizeof to;
    to.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)16; // since Windows 11 24H2
    if (DisplayConfigSetDeviceInfo(&to.header) == ERROR_SUCCESS) return TRUE;
    to.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)10;
    return DisplayConfigSetDeviceInfo(&to.header) == ERROR_SUCCESS;
}

void bd_monitor_hdr(uint32_t on) {
    DISPLAYCONFIG_DEVICE_INFO_HEADER which;
    if (!find_ours(&which)) return;
    int now = get_hdr(which);
    if (now < 0 || now == (on != 0) || !set_hdr(which, on != 0)) return;
    // The pictures change a moment later.
    for (int i = 0; i < 40 && get_hdr(which) != (on != 0); i++) Sleep(50);
}

// Only the thread that serves the visitor shows and hides it.
static HANDLE wisher, enough;
static BdWish wished;

// The driver forgets a wish that is not repeated.
static DWORD WINAPI keep_wishing(void *first) {
    HANDLE door = first;
    while (WaitForSingleObject(enough, BD_MONITOR_HOLD / 4) == WAIT_TIMEOUT) {
        if (door != INVALID_HANDLE_VALUE && wish(door, wished)) continue;
        // The driver may have started anew.
        if (door != INVALID_HANDLE_VALUE) CloseHandle(door);
        door = open_door();
        if (door != INVALID_HANDLE_VALUE) wish(door, wished);
    }
    if (door != INVALID_HANDLE_VALUE) CloseHandle(door);
    return 0;
}

void bd_monitor_hide(void) {
    if (!wisher) return;
    SetEvent(enough);
    WaitForSingleObject(wisher, INFINITE);
    CloseHandle(wisher);
    CloseHandle(enough);
    wisher = NULL;
}

int32_t bd_monitor_ask(uint32_t w, uint32_t h, uint32_t hz) {
    if (wisher && wished.w == w && wished.h == h && wished.hz == hz) return is_lit() ? 2 : 1;
    bd_monitor_hide();
    wished = (BdWish){w, h, hz};
    HANDLE door = open_door();
    if (door == INVALID_HANDLE_VALUE) return 0;
    enough = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (enough && wish(door, wished)) wisher = CreateThread(NULL, 0, keep_wishing, door, 0, NULL);
    if (!wisher) {
        if (enough) CloseHandle(enough);
        CloseHandle(door);
        return 0;
    }
    return is_lit() ? 2 : 1;
}

int32_t bd_monitor_show(uint32_t w, uint32_t h, uint32_t hz) {
    int32_t now = bd_monitor_ask(w, h, hz);
    // Windows takes a moment to move the desktop there.
    for (int i = 0; now == 1 && i < 80; i++) {
        Sleep(50);
        if (is_lit()) now = 2;
    }
    if (now == 2) return 1;
    bd_monitor_hide();
    return 0;
}

// ---------------------------------------------------------------- setting it up

#define CERTIFICATE L"BloodDesk monitor made on this computer"
#define CATALOG L"blooddesk-monitor.cat"
#define INF L"blooddesk-monitor.inf"
#define DLL L"blooddesk-monitor.dll"
#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)

typedef struct {
    const void *data;
    DWORD size;
} Part;

static Part part(const WCHAR *name) {
    HRSRC r = FindResourceW(NULL, name, (const WCHAR *)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(NULL, r) : NULL;
    return (Part){g ? LockResource(g) : NULL, r ? SizeofResource(NULL, r) : 0};
}

static DWORD last_error(void) {
    DWORD e = GetLastError();
    return e ? e : ERROR_GEN_FAILURE;
}

static void join(WCHAR out[MAX_PATH], const WCHAR *dir, const WCHAR *name) { swprintf(out, MAX_PATH, L"%ls\\%ls", dir, name); }

static DWORD write_file(const WCHAR *dir, const WCHAR *name, const void *data, DWORD size) {
    WCHAR path[MAX_PATH];
    join(path, dir, name);
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return last_error();
    DWORD n = 0, e = WriteFile(f, data, size, &n, NULL) && n == size ? 0 : last_error();
    CloseHandle(f);
    return e;
}

static BYTE *read_file(const WCHAR *path, DWORD *size) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD all = GetFileSize(f, NULL), n = 0;
    BYTE *p = all && all < 1 << 24 ? malloc(all) : NULL;
    if (p && (!ReadFile(f, p, all, &n, NULL) || n != all)) free(p), p = NULL;
    CloseHandle(f);
    *size = all;
    return p;
}

// Windows' own functions for makecat. Older headers leave one out.
CRYPTCATATTRIBUTE *WINAPI CryptCATCDFEnumAttributesWithCDFTag(CRYPTCATCDF *, LPWSTR, CRYPTCATMEMBER *, CRYPTCATATTRIBUTE *, PFN_CDF_PARSE_ERROR_CALLBACK);

static DWORD catalog_trouble;
static void WINAPI on_trouble(DWORD area, DWORD error, WCHAR *line) {
    (void)area, (void)line;
    catalog_trouble = error ? error : ERROR_INVALID_DATA;
}

// wintrust.dll has this one, but the headers and libraries of Microsoft's SDK leave it out.
typedef WCHAR *(WINAPI *NextMember)(CRYPTCATCDF *cdf, WCHAR *tag, PFN_CDF_PARSE_ERROR_CALLBACK trouble, CRYPTCATMEMBER **member, BOOL go_on, void *reserved);

// The list of the driver's files with their hashes, which is what gets signed.
static DWORD make_catalog(const WCHAR *dir) {
    WCHAR path[MAX_PATH];
    char text[4096];
    int n = snprintf(text, sizeof text,
        "[CatalogHeader]\r\nName=%ls\r\nResultDir=%ls\r\nPublicVersion=0x0000001\r\nCatalogVersion=2\r\nHashAlgorithms=SHA256\r\nEncodingType=0x00010001\r\n"
        "CATATTR1=0x10010001:OS:_v100_X64\r\nCATATTR2=0x10010001:HWID1:root\\blooddeskmonitor\r\n\r\n[CatalogFiles]\r\n", CATALOG, dir);
    static const WCHAR *const FILES[] = {INF, DLL};
    for (int i = 0; i < 2 && n > 0 && n < (int)sizeof text; i++) {
        n += snprintf(text + n, sizeof text - (size_t)n, "<HASH>%ls=%ls\\%ls\r\n<HASH>%lsATTR1=0x10010001:File:%ls\r\n<HASH>%lsATTR2=0x10010001:OSAttr:2:10.0\r\n", FILES[i], dir, FILES[i], FILES[i], FILES[i], FILES[i]);
    }
    if (n <= 0 || n >= (int)sizeof text) return ERROR_BAD_PATHNAME;
    DWORD e = write_file(dir, L"list.cdf", text, (DWORD)n);
    if (e) return e;
    HMODULE wintrust = GetModuleHandleW(L"wintrust.dll");
    NextMember next_member = wintrust ? (NextMember)(void *)GetProcAddress(wintrust, "CryptCATCDFEnumMembersByCDFTagEx") : NULL;
    if (!next_member) return ERROR_PROC_NOT_FOUND;
    join(path, dir, L"list.cdf");
    catalog_trouble = 0;
    CRYPTCATCDF *cdf = CryptCATCDFOpen(path, on_trouble);
    if (!cdf) return catalog_trouble ? catalog_trouble : last_error();
    CRYPTCATATTRIBUTE *a = NULL;
    while ((a = CryptCATCDFEnumCatAttributes(cdf, a, on_trouble))) {}
    WCHAR *tag = NULL;
    CRYPTCATMEMBER *m = NULL;
    int members = 0;
    while ((tag = next_member(cdf, tag, on_trouble, &m, FALSE, NULL))) {
        members++;
        a = NULL;
        while ((a = CryptCATCDFEnumAttributesWithCDFTag(cdf, tag, m, a, on_trouble))) {}
    }
    if (!CryptCATCDFClose(cdf)) return last_error();
    return catalog_trouble ? catalog_trouble : members == 2 ? 0 : ERROR_INVALID_DATA;
}

// A certificate that can vouch for programs and nothing else. Its key only ever exists in the memory of
// this process, so once the catalog is signed nobody can sign anything else with it.
static DWORD make_certificate(NCRYPT_KEY_HANDLE *key, const CERT_CONTEXT **cert) {
    NCRYPT_PROV_HANDLE provider = 0;
    DWORD bits = 3072;
    SECURITY_STATUS s = NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0);
    if (!s) s = NCryptCreatePersistedKey(provider, key, BCRYPT_RSA_ALGORITHM, NULL, 0, 0); // no name: not kept
    if (!s) s = NCryptSetProperty(*key, NCRYPT_LENGTH_PROPERTY, (BYTE *)&bits, sizeof bits, 0);
    if (!s) s = NCryptFinalizeKey(*key, NCRYPT_SILENT_FLAG);
    if (provider) NCryptFreeObject(provider);
    if (s) return (DWORD)s;

    BYTE name[256], purpose[64], usage[16], leaf[16];
    CERT_NAME_BLOB subject = {sizeof name, name};
    CERT_ENHKEY_USAGE code = {1, (LPSTR[]){(LPSTR)szOID_PKIX_KP_CODE_SIGNING}};
    CRYPT_BIT_BLOB signs = {1, (BYTE[]){CERT_DIGITAL_SIGNATURE_KEY_USAGE}, 0};
    CERT_BASIC_CONSTRAINTS2_INFO basic = {.fCA = FALSE};
    CERT_EXTENSION ext[] = {
        {(LPSTR)szOID_ENHANCED_KEY_USAGE, TRUE, {sizeof purpose, purpose}},
        {(LPSTR)szOID_KEY_USAGE, TRUE, {sizeof usage, usage}},
        {(LPSTR)szOID_BASIC_CONSTRAINTS2, TRUE, {sizeof leaf, leaf}},
    };
    if (!CertStrToNameW(X509_ASN_ENCODING, L"CN=" CERTIFICATE, CERT_X500_NAME_STR, NULL, name, &subject.cbData, NULL)) return last_error();
    if (!CryptEncodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &code, purpose, &ext[0].Value.cbData)) return last_error();
    if (!CryptEncodeObject(X509_ASN_ENCODING, X509_KEY_USAGE, &signs, usage, &ext[1].Value.cbData)) return last_error();
    if (!CryptEncodeObject(X509_ASN_ENCODING, X509_BASIC_CONSTRAINTS2, &basic, leaf, &ext[2].Value.cbData)) return last_error();
    CERT_EXTENSIONS all = {ARRAYSIZE(ext), ext};
    CRYPT_ALGORITHM_IDENTIFIER how = {.pszObjId = (LPSTR)szOID_RSA_SHA256RSA};
    SYSTEMTIME end;
    GetSystemTime(&end);
    end.wYear += 20;
    if (end.wMonth == 2 && end.wDay == 29) end.wDay = 28;
    *cert = CertCreateSelfSignCertificate(*key, &subject, CERT_CREATE_SELFSIGN_NO_KEY_INFO, NULL, &how, NULL, &end, &all);
    return *cert ? 0 : last_error();
}

static DWORD sign_catalog(const WCHAR *dir, NCRYPT_KEY_HANDLE key, const CERT_CONTEXT *cert) {
    WCHAR path[MAX_PATH];
    join(path, dir, CATALOG);
    DWORD size = 0, n = 0, e = 0;
    BYTE *file = read_file(path, &size), *list = NULL, *out = NULL;
    if (!file) return last_error();
    HCRYPTMSG m = CryptMsgOpenToDecode(ENCODING, 0, 0, 0, NULL, NULL);
    if (!m || !CryptMsgUpdate(m, file, size, TRUE) || !CryptMsgGetParam(m, CMSG_CONTENT_PARAM, 0, NULL, &n) || !(list = malloc(n)) || !CryptMsgGetParam(m, CMSG_CONTENT_PARAM, 0, list, &n)) e = last_error();

    // What signtool states too: who publishes it (left open), and that it is no company.
    static BYTE NOBODY[] = {0x30, 0x00}, PRIVATE[] = {0x30, 0x0C, 0x06, 0x0A, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x01, 0x15};
    CRYPT_ATTR_BLOB nobody = {sizeof NOBODY, NOBODY}, private = {sizeof PRIVATE, PRIVATE};
    CRYPT_ATTRIBUTE says[] = {{(LPSTR)"1.3.6.1.4.1.311.2.1.12", 1, &nobody}, {(LPSTR)"1.3.6.1.4.1.311.2.1.11", 1, &private}};
    CMSG_SIGNER_ENCODE_INFO signer = {
        .cbSize = sizeof signer, .pCertInfo = cert->pCertInfo, .hNCryptKey = key, .dwKeySpec = CERT_NCRYPT_KEY_SPEC,
        .HashAlgorithm = {.pszObjId = (LPSTR)szOID_NIST_sha256}, .cAuthAttr = ARRAYSIZE(says), .rgAuthAttr = says,
    };
    CERT_BLOB with = {cert->cbCertEncoded, cert->pbCertEncoded};
    CMSG_SIGNED_ENCODE_INFO info = {.cbSize = sizeof info, .cSigners = 1, .rgSigners = &signer, .cCertEncoded = 1, .rgCertEncoded = &with};
    size = 0;
    if (!e && (!CryptMsgSignCTL(ENCODING, list, n, &info, 0, NULL, &size) || !(out = malloc(size)) || !CryptMsgSignCTL(ENCODING, list, n, &info, 0, out, &size))) e = last_error();
    if (!e) e = write_file(dir, CATALOG, out, size);
    if (m) CryptMsgClose(m);
    free(out);
    free(list);
    free(file);
    return e;
}

// Everything Windows wants to see of a driver, in `dir`.
static DWORD make_package(const WCHAR *dir, const CERT_CONTEXT **cert) {
    Part dll = part(L"MONITOR_DLL"), inf = part(L"MONITOR_INF");
    if (!dll.data || !inf.data) return ERROR_RESOURCE_NAME_NOT_FOUND;
    NCRYPT_KEY_HANDLE key = 0;
    DWORD e = write_file(dir, DLL, dll.data, dll.size);
    if (!e) e = write_file(dir, INF, inf.data, inf.size);
    if (!e) e = make_catalog(dir);
    if (!e) e = make_certificate(&key, cert);
    if (!e) e = sign_catalog(dir, key, *cert);
    if (key) NCryptFreeObject(key);
    return e;
}

static const WCHAR *const STORES[] = {L"Root", L"TrustedPublisher"};

static HCERTSTORE open_store(const WCHAR *name) { return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, name); }

static DWORD trust(const CERT_CONTEXT *cert) {
    DWORD e = 0;
    for (int i = 0; !e && i < 2; i++) {
        HCERTSTORE s = open_store(STORES[i]);
        if (!s || !CertAddEncodedCertificateToStore(s, X509_ASN_ENCODING, cert->pbCertEncoded, cert->cbCertEncoded, CERT_STORE_ADD_REPLACE_EXISTING, NULL)) e = last_error();
        if (s) CertCloseStore(s, 0);
    }
    return e;
}

// Takes back the trust in every certificate made here.
static void distrust(void) {
    for (int i = 0; i < 2; i++) {
        HCERTSTORE s = open_store(STORES[i]);
        const CERT_CONTEXT *c = NULL;
        while (s && (c = CertFindCertificateInStore(s, X509_ASN_ENCODING, 0, CERT_FIND_SUBJECT_STR_W, CERTIFICATE, c))) {
            WCHAR name[128];
            CertGetNameStringW(c, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, name, ARRAYSIZE(name));
            if (!wcscmp(name, CERTIFICATE)) CertDeleteCertificateFromStore(CertDuplicateCertificateContext(c));
        }
        if (s) CertCloseStore(s, 0);
    }
}

// Calls `f` with each of our devices, plugged in or not.
static DWORD each_device(DWORD (*f)(HDEVINFO, SP_DEVINFO_DATA *, void *), void *more) {
    HDEVINFO all = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, NULL, NULL, 0);
    if (all == INVALID_HANDLE_VALUE) return last_error();
    SP_DEVINFO_DATA d = {.cbSize = sizeof d};
    DWORD e = 0;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(all, i, &d); i++) {
        WCHAR id[256] = {0};
        if (SetupDiGetDeviceRegistryPropertyW(all, &d, SPDRP_HARDWAREID, NULL, (BYTE *)id, sizeof id - 2 * sizeof *id, NULL) && !_wcsicmp(id, BD_MONITOR_HARDWARE)) {
            DWORD one = f(all, &d, more);
            if (one) e = one;
        }
    }
    SetupDiDestroyDeviceInfoList(all);
    return e;
}

static DWORD remove_device(HDEVINFO all, SP_DEVINFO_DATA *d, void *unused) {
    (void)unused;
    WCHAR inf[MAX_PATH] = {0};
    DEVPROPTYPE type;
    SetupDiGetDevicePropertyW(all, d, &DEVPKEY_Device_DriverInfPath, &type, (BYTE *)inf, sizeof inf - sizeof *inf, NULL, 0);
    if (!SetupDiCallClassInstaller(DIF_REMOVE, all, d)) return last_error();
    // The package goes as well. Only ours: Windows calls those of others oem*.inf too, but not for this device.
    if (!_wcsnicmp(inf, L"oem", 3) && !SetupUninstallOEMInfW(inf, SUOI_FORCEDELETE, NULL)) return last_error();
    return 0;
}

static DWORD add_device(const WCHAR *inf) {
    static const WCHAR ID[] = BD_MONITOR_HARDWARE L"\0"; // a list, so it ends twice
    HDEVINFO all = SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_DISPLAY, NULL);
    if (all == INVALID_HANDLE_VALUE) return last_error();
    SP_DEVINFO_DATA d = {.cbSize = sizeof d};
    DWORD e = 0;
    BOOL there = FALSE, again = FALSE;
    if (!SetupDiCreateDeviceInfoW(all, L"BloodDeskMonitor", &GUID_DEVCLASS_DISPLAY, NULL, NULL, DICD_GENERATE_ID, &d)) e = last_error();
    if (!e && !SetupDiSetDeviceRegistryPropertyW(all, &d, SPDRP_HARDWAREID, (const BYTE *)ID, sizeof ID)) e = last_error();
    if (!e && !(there = SetupDiCallClassInstaller(DIF_REGISTERDEVICE, all, &d))) e = last_error();
    if (!e && !UpdateDriverForPlugAndPlayDevicesW(NULL, BD_MONITOR_HARDWARE, inf, INSTALLFLAG_FORCE, &again)) e = last_error();
    if (e && there) SetupDiCallClassInstaller(DIF_REMOVE, all, &d);
    SetupDiDestroyDeviceInfoList(all);
    return e;
}

// A new folder only administrators and Windows itself can look into, let alone change.
static DWORD make_folder(WCHAR dir[MAX_PATH]) {
    WCHAR windows[MAX_PATH];
    GUID g;
    SECURITY_ATTRIBUTES a = {.nLength = sizeof a};
    if (!GetSystemWindowsDirectoryW(windows, MAX_PATH) || CoCreateGuid(&g)) return ERROR_GEN_FAILURE;
    swprintf(dir, MAX_PATH, L"%ls\\Temp\\blooddesk-%08lx%04x%04x", windows, g.Data1, g.Data2, g.Data3);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAD:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", SDDL_REVISION_1, &a.lpSecurityDescriptor, NULL)) return last_error();
    DWORD e = CreateDirectoryW(dir, &a) ? 0 : last_error();
    LocalFree(a.lpSecurityDescriptor);
    return e;
}

static void drop_folder(const WCHAR *dir) {
    static const WCHAR *const FILES[] = {INF, DLL, CATALOG, L"list.cdf"};
    WCHAR path[MAX_PATH];
    for (int i = 0; i < 4; i++) join(path, dir, FILES[i]), DeleteFileW(path);
    RemoveDirectoryW(dir);
}

static DWORD take_down(void) {
    DWORD e = each_device(remove_device, NULL);
    distrust();
    return e;
}

static DWORD put_up(void) {
    WCHAR dir[MAX_PATH], path[MAX_PATH], kept[MAX_PATH] = {0}, *name = NULL;
    const CERT_CONTEXT *cert = NULL;
    DWORD e = take_down(); // an older one
    if (!e) e = make_folder(dir);
    if (e) return e;
    e = make_package(dir, &cert);
    if (!e) e = trust(cert);
    join(path, dir, INF);
    if (!e && !SetupCopyOEMInfW(path, NULL, SPOST_PATH, 0, kept, MAX_PATH, NULL, &name)) e = last_error();
    if (!e) e = add_device(path);
    if (e && name) SetupUninstallOEMInfW(name, SUOI_FORCEDELETE, NULL);
    if (e) distrust();
    if (cert) CertFreeCertificateContext(cert);
    drop_folder(dir);
    return e;
}

// Whether a driver of that version is the one in this program, which its INF states as `DriverVer = date,version`.
static BOOL is_ours(const char *version) {
    Part inf = part(L"MONITOR_INF");
    const char *text = inf.data;
    char line[48];
    int n = snprintf(line, sizeof line, ",%s", version);
    for (DWORD i = 0; n > 0 && i + (DWORD)n < inf.size; i++) {
        if (!memcmp(text + i, line, (size_t)n) && (text[i + (DWORD)n] == '\r' || text[i + (DWORD)n] == '\n')) return TRUE;
    }
    return !text; // a program without a driver in it has nothing better
}

static DWORD look_at_device(HDEVINFO all, SP_DEVINFO_DATA *d, void *state) {
    WCHAR wide[32] = {0};
    char version[32] = {0};
    DEVPROPTYPE type;
    SetupDiGetDevicePropertyW(all, d, &DEVPKEY_Device_DriverVersion, &type, (BYTE *)wide, sizeof wide - sizeof *wide, NULL, 0);
    for (int i = 0; i < 31; i++) version[i] = (char)wide[i];
    ULONG n = 0;
    BOOL works = CM_Get_Device_Interface_List_SizeW(&n, (GUID *)&DOOR, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS && n > 1;
    *(uint32_t *)state = works && is_ours(version) ? BD_MONITOR_READY : BD_MONITOR_OLD;
    return 0;
}

uint32_t bd_monitor_state(void) {
    uint32_t state = BD_MONITOR_NONE;
    each_device(look_at_device, &state);
    return state == BD_MONITOR_NONE && part(L"MONITOR_DLL").data && bd_is_bare() == 1 ? BD_MONITOR_OFFERED : state;
}

uint32_t bd_monitor_setup(uint32_t on) {
    if (bd_is_admin()) return on ? put_up() : take_down();
    return bd_as_admin(on ? L"monitor on" : L"monitor off");
}
