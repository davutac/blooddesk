// BloodDesk's virtual monitor, for Windows computers without a real one: an indirect display driver. It
// runs as an ordinary process of Windows, not in the kernel. Windows draws a desktop for it at the full
// rate. The driver itself keeps none of the pictures, and BloodDesk captures it like any other display.
#include "idd.h"
#include "../bd_monitor.h"
#include <avrt.h>

static Fn *wdf;             // the framework's functions
static void *wdf_globals;
static Fn idd[IDD_COUNT];   // the extension's
static void *idd_globals;
static BOOL hdr;            // this Windows has the version that knows HDR

#define WDF(place, result, ...) ((result(*)(void *, __VA_ARGS__))wdf[place])
#define IDD(place, result, ...) ((result(*)(void *, __VA_ARGS__))idd[place])

// The compiler may call these on its own account, and there is no C library here.
void *memset(void *to, int c, size_t n) {
    for (volatile unsigned char *p = to; n--;) *p++ = (unsigned char)c;
    return to;
}
void *memcpy(void *to, const void *from, size_t n) {
    const unsigned char *f = from;
    for (volatile unsigned char *p = to; n--;) *p++ = *f++;
    return to;
}

static void delete_object(void *o) { WDF(WDF_OBJECT_DELETE, void, void *)(wdf_globals, o); }

// ---------------------------------------------------------------- modes

#define MODES 14

// The wished size first. Real monitors offer the usual ones too, so someone may still choose.
static UINT list_modes(const BdWish *w, BdWish out[MODES]) {
    static const uint16_t USUAL[][2] = {{5120, 2880}, {3840, 2160}, {3440, 1440}, {2560, 1600}, {2560, 1440}, {1920, 1200}, {1920, 1080}, {1680, 1050}, {1600, 900}, {1440, 900}, {1280, 800}, {1280, 720}, {1024, 768}};
    UINT n = 0;
    out[n++] = *w;
    for (UINT i = 0; i < ARRAYSIZE(USUAL); i++) {
        if (USUAL[i][0] != w->w || USUAL[i][1] != w->h) out[n++] = (BdWish){USUAL[i][0], USUAL[i][1], w->hz};
    }
    return n;
}

static BOOL is_sane(const BdWish *w) {
    return w->w >= 640 && w->w <= 8192 && w->h >= 480 && w->h <= 8192 && w->hz >= 24 && w->hz <= 240;
}

// What a monitor of that size says about itself. Our own block in it carries the wish, so that every
// question Windows asks can be answered from the description alone. Answers how long it is.
static UINT describe(const BdWish *w, BOOL bright, uint8_t e[256]) {
    static const uint8_t HEAD[] = {
        0, 255, 255, 255, 255, 255, 255, 0,
        0x09, 0x84, 1, 0,                                           // BLD, product 1
        0, 0, 0, 0, 1, 36, 1, 4,                                    // serial, week 1 of 2026, EDID 1.4
        0xA5, 0, 0, 0x78, 0x06,                                     // digital, 8 bits; size; gamma 2.2; sRGB
        0xEE, 0x91, 0xA3, 0x54, 0x4C, 0x99, 0x26, 0x0F, 0x50, 0x54, // the colours of sRGB
        0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    };
    memset(e, 0, 256);
    memcpy(e, HEAD, sizeof HEAD);
    if (bright) e[20] = 0xB5; // 10 bits
    // As its own serial number a size keeps the settings Windows remembers for a monitor.
    e[12] = (uint8_t)w->w, e[13] = (uint8_t)(w->w >> 8), e[14] = (uint8_t)w->h, e[15] = (uint8_t)(w->h >> 8);
    // As dense as a desktop monitor, about 109 pixels to the inch. Text gets its usual size from that.
    uint32_t mm_w = (w->w * 233 + 500) / 1000, mm_h = (w->h * 233 + 500) / 1000;
    e[21] = (uint8_t)min((mm_w + 5) / 10, 255), e[22] = (uint8_t)min((mm_h + 5) / 10, 255);

    // The first timing, with reduced blanking. It has no room for more than this.
    BdWish t = *w;
    uint64_t rows = 460ull * t.h * t.hz / (1000000 - 460 * t.hz) + 1;
    if (t.w > 4095 || t.h > 4095 || (t.w + 160ull) * (t.h + rows) * t.hz / 10000 > 65535) t = (BdWish){1920, 1080, 60}, rows = 31;
    uint32_t clock = (uint32_t)((t.w + 160ull) * (t.h + rows) * t.hz / 10000), blank = (uint32_t)rows;
    uint8_t *d = e + 54;
    d[0] = (uint8_t)clock, d[1] = (uint8_t)(clock >> 8);
    d[2] = (uint8_t)t.w, d[3] = 160, d[4] = (uint8_t)(t.w >> 8 << 4);
    d[5] = (uint8_t)t.h, d[6] = (uint8_t)blank, d[7] = (uint8_t)(t.h >> 8 << 4 | blank >> 8);
    d[8] = 48, d[9] = 32, d[10] = 3 << 4 | 5;
    d[12] = (uint8_t)mm_w, d[13] = (uint8_t)mm_h, d[14] = (uint8_t)((mm_w >> 8 & 15) << 4 | (mm_h >> 8 & 15));
    d[17] = 0x1A;

    d = e + 72;
    d[3] = 0x0F, d[5] = 'B', d[6] = 'D';
    d[7] = (uint8_t)w->w, d[8] = (uint8_t)(w->w >> 8), d[9] = (uint8_t)w->h, d[10] = (uint8_t)(w->h >> 8), d[11] = (uint8_t)w->hz;

    static const uint8_t RANGE[] = {0, 0, 0, 0xFD, 0, 24, 240, 15, 255, 255, 1, 10, 32, 32, 32, 32, 32, 32};
    static const uint8_t NAME[] = {0, 0, 0, 0xFC, 0, 'B', 'l', 'o', 'o', 'd', 'D', 'e', 's', 'k', 10, 32, 32, 32};
    memcpy(e + 90, RANGE, sizeof RANGE);
    memcpy(e + 108, NAME, sizeof NAME);
    // The colours of BT.2020; and HDR with the PQ curve, up to 1000 nits, 600 across the whole screen.
    // The rest is what every such monitor has to say.
    static const uint8_t HDR[] = {2, 3, 20, 0x80, 0x41, 1, 0xE3, 5, 0xC0, 0, 0xE6, 6, 5, 1, 138, 115, 5, 0xE2, 0, 0x40};
    if (bright) e[126] = 1, memcpy(e + 128, HDR, sizeof HDR);
    for (int part = 0; part < 256; part += 128) {
        uint8_t sum = 0;
        for (int i = 0; i < 127; i++) sum = (uint8_t)(sum + e[part + i]);
        e[part + 127] = (uint8_t)-sum;
    }
    return bright ? 256 : 128;
}

static BOOL read_wish(const Description *d, BdWish *w) {
    const uint8_t *e = d->Data;
    if (!e || d->DataSize < 128 || e[75] != 0x0F || e[77] != 'B' || e[78] != 'D') return FALSE;
    *w = (BdWish){e[79] | (uint32_t)e[80] << 8, e[81] | (uint32_t)e[82] << 8, e[83]};
    return is_sane(w);
}

static DISPLAYCONFIG_VIDEO_SIGNAL_INFO signal_of(const BdWish *m, UINT32 divider) {
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO s = {
        .pixelRate = (UINT64)m->hz * m->w * m->h,
        .hSyncFreq = {m->hz * m->h, 1},
        .vSyncFreq = {m->hz, 1},
        .activeSize = {m->w, m->h},
        .totalSize = {m->w, m->h},
        .scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE,
    };
    s.AdditionalSignalInfo.videoStandard = 255; // none
    s.AdditionalSignalInfo.vSyncFreqDivider = divider;
    return s;
}

static NTSTATUS on_parse(const ParseIn *in, ParseOut *out) {
    BdWish w, all[MODES];
    if (!read_wish(&in->Description, &w)) return ST_INVALID_PARAMETER;
    out->Count = list_modes(&w, all);
    out->Preferred = 0;
    if (!in->Count) return ST_SUCCESS; // it only asked how many
    if (in->Count < out->Count) return ST_TOO_SMALL;
    for (UINT i = 0; i < out->Count; i++) in->Modes[i] = (MonitorMode){sizeof(MonitorMode), 1, signal_of(&all[i], 0)};
    return ST_SUCCESS;
}

static NTSTATUS on_query(IDDCX_MONITOR m, const QueryIn *in, QueryOut *out) {
    (void)m;
    BdWish w, all[MODES];
    if (!read_wish(&in->Description, &w)) return ST_INVALID_PARAMETER;
    out->Count = list_modes(&w, all);
    if (in->Count < out->Count) return in->Count ? ST_TOO_SMALL : ST_SUCCESS;
    for (UINT i = 0; i < out->Count; i++) in->Modes[i] = (TargetMode){sizeof(TargetMode), {signal_of(&all[i], 1)}, 0};
    return ST_SUCCESS;
}

// The same two where Windows knows HDR. Every mode comes in 8 and in 10 bits.
static const Depths BOTH = {.Rgb = 2 | 4};

static NTSTATUS on_parse2(const ParseIn2 *in, ParseOut *out) {
    BdWish w, all[MODES];
    if (!read_wish(&in->Description, &w)) return ST_INVALID_PARAMETER;
    out->Count = list_modes(&w, all);
    out->Preferred = 0;
    if (!in->Count) return ST_SUCCESS;
    if (in->Count < out->Count) return ST_TOO_SMALL;
    for (UINT i = 0; i < out->Count; i++) in->Modes[i] = (MonitorMode2){sizeof(MonitorMode2), 1, signal_of(&all[i], 0), BOTH};
    return ST_SUCCESS;
}

static NTSTATUS on_query2(IDDCX_MONITOR m, const QueryIn2 *in, QueryOut *out) {
    (void)m;
    BdWish w, all[MODES];
    if (!read_wish(&in->Description, &w)) return ST_INVALID_PARAMETER;
    out->Count = list_modes(&w, all);
    if (in->Count < out->Count) return in->Count ? ST_TOO_SMALL : ST_SUCCESS;
    for (UINT i = 0; i < out->Count; i++) in->Modes[i] = (TargetMode2){sizeof(TargetMode2), {signal_of(&all[i], 1)}, 0, BOTH};
    return ST_SUCCESS;
}

static NTSTATUS on_target(IDDCX_ADAPTER a, const void *in, TargetInfo *out) {
    (void)a, (void)in;
    *out = (TargetInfo){1 | 2, BOTH};
    return ST_SUCCESS;
}

// How to show colours is the business of whoever shows them.
static NTSTATUS on_colours(IDDCX_MONITOR m, const void *in) {
    (void)m, (void)in;
    return ST_SUCCESS;
}

// Only for monitors without a description. Ours has one.
static NTSTATUS on_default(IDDCX_MONITOR m, const void *in, ParseOut *out) {
    (void)m, (void)in, (void)out;
    return ST_NOT_IMPLEMENTED;
}

static NTSTATUS on_commit(IDDCX_ADAPTER a, const void *in) {
    (void)a, (void)in;
    return ST_SUCCESS;
}

// ---------------------------------------------------------------- pictures

typedef struct {
    IDDCX_SWAPCHAIN chain;
    HANDLE available, stop;
    ID3D11Device *device;
} Drain;

static SRWLOCK draining = SRWLOCK_INIT; // guards these three
static Drain drain;
static HANDLE drainer, cursor_changed;

static HRESULT next_picture(IDDCX_SWAPCHAIN chain, IDXGIResource **picture) {
    HRESULT hr;
    if (hdr) {
        NextIn in = {.Size = sizeof in};
        Buffer2 b = {.Size = sizeof b};
        hr = IDD(IDD_CHAIN_NEXT2, HRESULT, IDDCX_SWAPCHAIN, const NextIn *, Buffer2 *)(idd_globals, chain, &in, &b);
        *picture = b.Surface;
    } else {
        Buffer b = {0};
        hr = IDD(IDD_CHAIN_NEXT, HRESULT, IDDCX_SWAPCHAIN, Buffer *)(idd_globals, chain, &b);
        *picture = b.Surface;
    }
    return hr;
}

// Windows draws the next picture only once the last one is taken.
static void take_pictures(const Drain *d) {
    IDXGIDevice *device = NULL;
    if (FAILED(d->device->lpVtbl->QueryInterface(d->device, &IID_IDXGIDevice, (void **)&device))) return;
    HRESULT hr = IDD(IDD_CHAIN_SET_DEVICE, HRESULT, IDDCX_SWAPCHAIN, IDXGIDevice **)(idd_globals, d->chain, &device);
    device->lpVtbl->Release(device);
    while (SUCCEEDED(hr) && WaitForSingleObject(d->stop, 0) == WAIT_TIMEOUT) {
        IDXGIResource *picture = NULL;
        hr = next_picture(d->chain, &picture);
        if (hr == E_PENDING) {
            HANDLE either[] = {d->available, d->stop};
            DWORD woke = WaitForMultipleObjects(2, either, FALSE, 16);
            hr = woke == WAIT_OBJECT_0 || woke == WAIT_TIMEOUT ? S_OK : E_ABORT;
            continue;
        }
        if (FAILED(hr)) break;
        if (picture) picture->lpVtbl->Release(picture);
        hr = IDD(IDD_CHAIN_DONE, HRESULT, IDDCX_SWAPCHAIN)(idd_globals, d->chain);
    }
}

static DWORD WINAPI run_drain(void *unused) {
    (void)unused;
    Drain d = drain; // stays as it is until this thread has ended
    DWORD task = 0;
    HANDLE boost = AvSetMmThreadCharacteristicsW(L"Distribution", &task);
    take_pictures(&d);
    // Without it Windows makes a new one, should the monitor still be there.
    delete_object(d.chain);
    if (boost) AvRevertMmThreadCharacteristics(boost);
    return 0;
}

static void stop_drain(void) {
    if (!drainer) return;
    SetEvent(drain.stop);
    WaitForSingleObject(drainer, INFINITE);
    CloseHandle(drainer);
    CloseHandle(drain.stop);
    drain.device->lpVtbl->Release(drain.device);
    drainer = NULL;
}

static ID3D11Device *open_device(LUID render) {
    IDXGIFactory4 *f = NULL;
    IDXGIAdapter *a = NULL;
    ID3D11Device *d = NULL;
    if (SUCCEEDED(CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&f)) && SUCCEEDED(f->lpVtbl->EnumAdapterByLuid(f, render, &IID_IDXGIAdapter, (void **)&a))) {
        if (FAILED(D3D11CreateDevice(a, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &d, NULL, NULL))) d = NULL;
    }
    if (a) a->lpVtbl->Release(a);
    if (f) f->lpVtbl->Release(f);
    return d;
}

static NTSTATUS on_assign(IDDCX_MONITOR m, const SwapChainIn *in) {
    AcquireSRWLockExclusive(&draining);
    stop_drain();
    drain = (Drain){.chain = in->Chain, .available = in->Available, .device = open_device(in->Render)};
    if (drain.device) drain.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (drain.stop) drainer = CreateThread(NULL, 0, run_drain, NULL, 0, NULL);
    if (!drainer) {
        if (drain.stop) CloseHandle(drain.stop);
        if (drain.device) drain.device->lpVtbl->Release(drain.device);
    }
    BOOL ok = drainer != NULL;
    ReleaseSRWLockExclusive(&draining);
    if (!ok) {
        // Windows then tries again with a new one.
        delete_object(in->Chain);
        return ST_SUCCESS;
    }
    // Keeps the pointer out of the pictures, as real monitors do. Viewers draw their own.
    if (!cursor_changed) cursor_changed = CreateEventW(NULL, FALSE, FALSE, NULL);
    CursorSetup c = {{sizeof(CursorCaps), 2, TRUE, 256, 256}, cursor_changed};
    if (cursor_changed) IDD(IDD_MONITOR_CURSOR, NTSTATUS, IDDCX_MONITOR, const CursorSetup *)(idd_globals, m, &c);
    return ST_SUCCESS;
}

static NTSTATUS on_unassign(IDDCX_MONITOR m) {
    (void)m;
    AcquireSRWLockExclusive(&draining);
    stop_drain();
    ReleaseSRWLockExclusive(&draining);
    return ST_SUCCESS;
}

// ---------------------------------------------------------------- the monitor

static SRWLOCK plugging = SRWLOCK_INIT; // guards these. Taken before `draining`, never after
static BOOL awake, starting;            // the device, and the adapter
static IDDCX_ADAPTER adapter;           // once it is ready
static IDDCX_MONITOR monitor;
static BdWish shown, wanted;
static ULONGLONG until;                 // how long the last wish holds
static PTP_TIMER timer;

static Attributes plain(void) { return (Attributes){.Size = sizeof(Attributes), .ExecutionLevel = 1, .SynchronizationScope = 1}; }

static void unplug(void) {
    if (monitor) IDD(IDD_MONITOR_DEPARTURE, NTSTATUS, IDDCX_MONITOR)(idd_globals, monitor);
    monitor = NULL;
}

static NTSTATUS plug(const BdWish *w) {
    uint8_t edid[256];
    UINT len = describe(w, hdr, edid);
    Attributes attributes = plain();
    MonitorInfo info = {
        .Size = sizeof info,
        .Technology = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI,
        .Description = {sizeof(Description), 1, len, edid},
        .Container = {0x2E5D8B14 ^ (w->w << 16 | w->h), 0x7F3A, 0x4D21, {0xA6, 0x0C, 0x5B, 0x19, 0xE8, 0x73, 0xD4, 0x02}},
    };
    MonitorCreate in = {&attributes, &info};
    IDDCX_MONITOR m = NULL;
    NTSTATUS st = IDD(IDD_MONITOR_CREATE, NTSTATUS, IDDCX_ADAPTER, const MonitorCreate *, IDDCX_MONITOR *)(idd_globals, adapter, &in, &m);
    if (!OK(st)) return st;
    MonitorArrival where = {0};
    st = IDD(IDD_MONITOR_ARRIVAL, NTSTATUS, IDDCX_MONITOR, MonitorArrival *)(idd_globals, m, &where);
    if (!OK(st)) {
        delete_object(m);
        return st;
    }
    monitor = m, shown = *w;
    return st;
}

static void set_timer(DWORD ms) {
    ULARGE_INTEGER in = {.QuadPart = (ULONGLONG)-((LONGLONG)ms * 10000)};
    FILETIME due = {in.LowPart, in.HighPart};
    SetThreadpoolTimer(timer, &due, 0, 100);
}

static void CALLBACK on_timer(PTP_CALLBACK_INSTANCE i, void *unused, PTP_TIMER t) {
    (void)i, (void)unused, (void)t;
    AcquireSRWLockExclusive(&plugging);
    ULONGLONG now = GetTickCount64();
    if (monitor && awake && now >= until) unplug();
    else if (monitor && awake) set_timer((DWORD)(until - now) + 50);
    ReleaseSRWLockExclusive(&plugging);
}

// Plugs in what is wanted, once there is an adapter to plug it into.
static NTSTATUS grant(void) {
    if (!adapter || GetTickCount64() >= until) return ST_SUCCESS;
    if (monitor && shown.w == wanted.w && shown.h == wanted.h && shown.hz == wanted.hz) return ST_SUCCESS;
    unplug();
    return plug(&wanted);
}

// Windows hears of a graphics adapter only once someone wants a monitor on it. From then on it is there
// until the device stops, asleep or not, and Windows allows no second one.
static NTSTATUS start_adapter(WDFDEVICE d) {
    EndpointVersion version = {.Size = sizeof version, .Major = 1};
    AdapterCaps caps = {
        .Size = sizeof caps,
        .Flags = hdr ? TAKES_HDR : 0,
        .MaxMonitors = 1,
        .Endpoint = {sizeof(Endpoint), 3, L"BloodDesk monitor", L"BloodDesk monitor", L"BloodDesk", &version, &version, 1},
    };
    Attributes attributes = plain();
    AdapterInit in = {d, &caps, &attributes};
    IDDCX_ADAPTER a = NULL; // it is only usable once on_ready says so
    return IDD(IDD_ADAPTER_INIT, NTSTATUS, const AdapterInit *, IDDCX_ADAPTER *)(idd_globals, &in, &a);
}

static NTSTATUS on_ready(IDDCX_ADAPTER a, const NTSTATUS *result) {
    AcquireSRWLockExclusive(&plugging);
    starting = FALSE;
    adapter = OK(*result) ? a : NULL;
    if (awake) grant();
    ReleaseSRWLockExclusive(&plugging);
    return ST_SUCCESS;
}

static NTSTATUS on_wish(WDFDEVICE d, const BdWish *w) {
    if (w->w && !is_sane(w)) return ST_INVALID_PARAMETER;
    if (!timer) return ST_NOT_READY;
    AcquireSRWLockExclusive(&plugging);
    NTSTATUS st = ST_SUCCESS;
    BOOL start = FALSE;
    if (w->w) {
        wanted = *w, until = GetTickCount64() + BD_MONITOR_HOLD;
        set_timer(BD_MONITOR_HOLD + 50);
        st = grant();
        start = !adapter && !starting;
        if (start) starting = TRUE;
    } else {
        until = 0;
        unplug();
    }
    ReleaseSRWLockExclusive(&plugging);
    if (!start) return st;
    // Not under the lock, which on_ready takes.
    st = start_adapter(d);
    if (!OK(st)) {
        AcquireSRWLockExclusive(&plugging);
        starting = FALSE;
        ReleaseSRWLockExclusive(&plugging);
    }
    return st;
}

static void on_control(WDFDEVICE d, WDFREQUEST r, size_t out, size_t in, ULONG code) {
    (void)out, (void)in;
    BdWish *given = NULL;
    NTSTATUS st = ST_INVALID_REQUEST;
    if (code == BD_MONITOR_WISH) st = WDF(WDF_REQUEST_INPUT, NTSTATUS, WDFREQUEST, size_t, void **, size_t *)(wdf_globals, r, sizeof *given, (void **)&given, NULL);
    if (OK(st)) {
        BdWish w = *given;
        st = on_wish(d, &w);
    }
    WDF(WDF_REQUEST_COMPLETE, void, WDFREQUEST, NTSTATUS)(wdf_globals, r, st);
}

// ---------------------------------------------------------------- the device

static NTSTATUS on_wake(WDFDEVICE d, ULONG before) {
    (void)d, (void)before;
    AcquireSRWLockExclusive(&plugging);
    awake = TRUE;
    // Whoever wanted the monitor may be long gone.
    if (monitor) set_timer(BD_MONITOR_HOLD);
    ReleaseSRWLockExclusive(&plugging);
    return ST_SUCCESS;
}

static NTSTATUS on_sleep(WDFDEVICE d, ULONG after) {
    (void)d;
    AcquireSRWLockExclusive(&plugging);
    awake = FALSE;
    // The extension takes the adapter and its monitor away by itself, but only when the device stops.
    if (after == D3_FINAL) starting = FALSE, adapter = NULL, monitor = NULL;
    ReleaseSRWLockExclusive(&plugging);
    return after == D3_FINAL ? on_unassign(NULL) : ST_SUCCESS;
}

static NTSTATUS on_add(WDFDRIVER driver, WDFDEVICE_INIT *init) {
    (void)driver;
    PowerCallbacks power = {.Size = sizeof power, .D0Entry = on_wake, .D0Exit = on_sleep};
    WDF(WDF_DEVICE_INIT_SET_POWER_CALLBACKS, void, WDFDEVICE_INIT *, PowerCallbacks *)(wdf_globals, init, &power);
    ClientConfig config = {
        .Size = CONFIG_1_2,
        .DeviceIoControl = on_control,
        .AdapterReady = on_ready,
        .DefaultModes = on_default,
        .AssignSwapChain = on_assign,
        .UnassignSwapChain = on_unassign,
    };
    if (hdr) {
        config.Size = sizeof config;
        config.ParseDescription2 = on_parse2, config.QueryModes2 = on_query2, config.CommitModes2 = on_commit;
        config.TargetInfo = on_target, config.DefaultHdr = config.SetGamma = on_colours;
    } else config.ParseDescription = on_parse, config.QueryModes = on_query, config.CommitModes = on_commit;
    NTSTATUS st = IDD(IDD_DEVICE_INIT_CONFIG, NTSTATUS, WDFDEVICE_INIT *, const ClientConfig *)(idd_globals, init, &config);
    if (!OK(st)) return st;
    Attributes attributes = plain();
    WDFDEVICE device = NULL;
    st = WDF(WDF_DEVICE_CREATE, NTSTATUS, WDFDEVICE_INIT **, Attributes *, WDFDEVICE *)(wdf_globals, &init, &attributes, &device);
    if (!OK(st)) return st;
    static const GUID DOOR = BD_MONITOR_INTERFACE;
    st = WDF(WDF_DEVICE_CREATE_INTERFACE, NTSTATUS, WDFDEVICE, const GUID *, const UNICODE_STRING *)(wdf_globals, device, &DOOR, NULL);
    if (!OK(st)) return st;
    if (!timer) timer = CreateThreadpoolTimer(on_timer, NULL, NULL);
    return IDD(IDD_DEVICE_INITIALIZE, NTSTATUS, WDFDEVICE)(idd_globals, device);
}

// What Windows calls to start the driver: connects it to the framework and to the extension.
__declspec(dllexport) NTSTATUS FxDriverEntryUm(const Loader *l, void *context, void *object, UNICODE_STRING *registry) {
    static BindInfo info = {sizeof info, L"WUDFx02000", {2, 15, 0}, WDF_COUNT, &wdf, NULL};
    static ClassBindInfo extension = {.Size = sizeof extension, .ClassName = L"IddCx", .Version = {1, 10, 0}, .FunctionTable = idd, .FunctionTableCount = IDD_COUNT, .ClassBindInfo = &idd_globals};
    if (!l || l->Size < sizeof *l) return ST_INVALID_PARAMETER;
    NTSTATUS st = l->VersionBind(context, &info, &wdf_globals);
    if (!OK(st)) return st;
    st = l->VersionBindClass(context, &info, wdf_globals, &extension);
    hdr = OK(st);
    if (!hdr) {
        // An older Windows. Its version does without HDR.
        extension.Version = (Version){1, 2, 0}, extension.FunctionTableCount = IDD_COUNT_1_2;
        st = l->VersionBindClass(context, &info, wdf_globals, &extension);
    }
    if (!OK(st)) return st;
    DriverConfig config = {.Size = sizeof config, .DeviceAdd = on_add};
    Attributes attributes = plain();
    return WDF(WDF_DRIVER_CREATE, NTSTATUS, void *, UNICODE_STRING *, Attributes *, DriverConfig *, WDFDRIVER *)(wdf_globals, object, registry, &attributes, &config, NULL);
}

BOOL WINAPI DllMain(HINSTANCE me, DWORD why, void *unused) {
    (void)unused;
    if (why == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(me);
    return TRUE;
}
