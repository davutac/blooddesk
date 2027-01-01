// Windows host: Desktop Duplication -> video processor -> hardware encoder, or the one of Windows itself where the chip
// has none, system sound, input injection, pointer shapes.
#include "../bd_bits.h"
#include "../bd_hand.h"
#include "../bd_keys.h"
#include "../bd_spend.h"
#include "../bd_sound.h"
#include "bd_helper.h"
#include "bd_monitor.h"
#include "bd_win.h"
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <mmsystem.h>
#include <roapi.h>
#include <winstring.h>

BdQueue bd_queues[BD_SIDES] = {[0 ... BD_SIDES - 1] = BD_QUEUE_INIT};

int32_t bd_wait(uint32_t side, BdEvent *ev, uint32_t timeout_ms) { return side < BD_SIDES && bd_queue_wait(&bd_queues[side], ev, timeout_ms); }
void bd_take(uint32_t side, uint8_t *buf, size_t len) {
    if (side < BD_SIDES) bd_queue_take(&bd_queues[side], buf, len);
}
void bd_poke(uint32_t side) {
    if (side < BD_SIDES) bd_push(&bd_queues[side], (BdEvent){.kind = BD_POKE}, NULL, 0);
}

static BdQueue *const out = &bd_queues[BD_HOST];

uint32_t bd_us(int64_t ticks) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return (uint32_t)(uint64_t)(ticks / f.QuadPart * 1000000 + ticks % f.QuadPart * 1000000 / f.QuadPart);
}

uint32_t bd_clock_us(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return bd_us(t.QuadPart);
}

// Milliseconds from now until `at`, rounded up. 0 once it has passed.
static DWORD until(uint32_t at) {
    int32_t left = (int32_t)(at - bd_clock_us());
    return left > 0 ? (DWORD)(left + 999) / 1000 : 0;
}

// ---------------------------------------------------------------- pictures

static BOOL CALLBACK start_media(INIT_ONCE *once, void *param, void **result) {
    (void)once, (void)param, (void)result;
    // Keeps COM ready on every thread that never asked for it.
    CO_MTA_USAGE_COOKIE cookie;
    CoIncrementMTAUsage(&cookie);
    return SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
}

int bd_start_media(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    return InitOnceExecuteOnce(&once, start_media, NULL, NULL);
}

void bd_close_gpu(BdGpu *g) {
    DROP(g->manager);
    DROP(g->blits);
    DROP(g->video);
    DROP(g->context);
    DROP(g->device);
}

int bd_open_gpu(BdGpu *g, IDXGIAdapter *on) {
    *g = (BdGpu){0};
    static const D3D_FEATURE_LEVEL LEVELS[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    // The helper only copies pictures.
    if (bd_helping) return SUCCEEDED(D3D11CreateDevice(on, on ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, LEVELS, 2, D3D11_SDK_VERSION, &g->device, NULL, &g->context));
    UINT token = 0;
    ID3D11Multithread *many = NULL;
    int ok = bd_start_media()
        && SUCCEEDED(D3D11CreateDevice(on, on ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, LEVELS, 2, D3D11_SDK_VERSION, &g->device, NULL, &g->context))
        && SUCCEEDED(ID3D11Device_QueryInterface(g->device, &IID_ID3D11VideoDevice, (void **)&g->video))
        && SUCCEEDED(ID3D11DeviceContext_QueryInterface(g->context, &IID_ID3D11VideoContext, (void **)&g->blits))
        && SUCCEEDED(ID3D11DeviceContext_QueryInterface(g->context, &IID_ID3D11Multithread, (void **)&many))
        && SUCCEEDED(MFCreateDXGIDeviceManager(&token, &g->manager))
        && SUCCEEDED(IMFDXGIDeviceManager_ResetDevice(g->manager, (IUnknown *)g->device, token));
    // Encoders and decoders use the device from threads of their own.
    if (many) ID3D11Multithread_SetMultithreadProtected(many, TRUE);
    DROP(many);
    if (!ok) bd_close_gpu(g);
    return ok;
}

void bd_close_blit(BdBlit *b) {
    DROP(b->unit);
    DROP(b->about);
    *b = (BdBlit){0};
}

int bd_blit(BdGpu *g, BdBlit *b, const BdPicture *p) {
    D3D11_TEXTURE2D_DESC in, to;
    ID3D11Texture2D_GetDesc(p->from, &in);
    ID3D11Texture2D_GetDesc(p->to, &to);
    if (!b->unit || b->in_w != in.Width || b->in_h != in.Height || b->out_w != to.Width || b->out_h != to.Height) {
        bd_close_blit(b);
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC d = {
            .InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, .InputFrameRate = {60, 1}, .InputWidth = in.Width, .InputHeight = in.Height,
            .OutputFrameRate = {60, 1}, .OutputWidth = to.Width, .OutputHeight = to.Height, .Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL,
        };
        if (FAILED(ID3D11VideoDevice_CreateVideoProcessorEnumerator(g->video, &d, &b->about)) || FAILED(ID3D11VideoDevice_CreateVideoProcessor(g->video, b->about, 0, &b->unit))) {
            bd_close_blit(b);
            return 0;
        }
        b->in_w = in.Width, b->in_h = in.Height, b->out_w = to.Width, b->out_h = to.Height;
        // No sharpening or smoothing of its own: this is text, not a film.
        ID3D11VideoContext_VideoProcessorSetStreamAutoProcessingMode(g->blits, b->unit, 0, FALSE);
        ID3D11VideoContext_VideoProcessorSetStreamFrameFormat(g->blits, b->unit, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    }
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE cin = {.RGB_Range = 0, .YCbCr_Matrix = 1, .Nominal_Range = p->from_full ? 2 : 1}, cout = {.RGB_Range = 0, .YCbCr_Matrix = 1, .Nominal_Range = p->to_rgb ? 2 : 1};
    if (p->from_rgb) cin.Nominal_Range = 2;
    ID3D11VideoContext_VideoProcessorSetStreamColorSpace(g->blits, b->unit, 0, &cin);
    ID3D11VideoContext_VideoProcessorSetOutputColorSpace(g->blits, b->unit, &cout);
    ID3D11VideoContext_VideoProcessorSetStreamSourceRect(g->blits, b->unit, 0, TRUE, &p->part);
    ID3D11VideoContext_VideoProcessorSetStreamDestRect(g->blits, b->unit, 0, TRUE, &p->place);
    if (p->turn > DXGI_MODE_ROTATION_IDENTITY) ID3D11VideoContext_VideoProcessorSetStreamRotation(g->blits, b->unit, 0, TRUE, (D3D11_VIDEO_PROCESSOR_ROTATION)(p->turn - 1));
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC vi = {.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D, .Texture2D = {.ArraySlice = p->slice}};
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC vo = {.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D};
    ID3D11VideoProcessorInputView *from = NULL;
    ID3D11VideoProcessorOutputView *onto = NULL;
    HRESULT hr = ID3D11VideoDevice_CreateVideoProcessorInputView(g->video, (ID3D11Resource *)p->from, b->about, &vi, &from);
    if (SUCCEEDED(hr)) hr = ID3D11VideoDevice_CreateVideoProcessorOutputView(g->video, (ID3D11Resource *)p->to, b->about, &vo, &onto);
    if (SUCCEEDED(hr)) {
        D3D11_VIDEO_PROCESSOR_STREAM s = {.Enable = TRUE, .pInputSurface = from};
        hr = ID3D11VideoContext_VideoProcessorBlt(g->blits, b->unit, onto, 0, 1, &s);
    }
    DROP(onto);
    DROP(from);
    return SUCCEEDED(hr);
}

// ---------------------------------------------------------------- displays

typedef struct {
    IDXGIAdapter1 *adapter;
    IDXGIOutput1 *output;
    RECT at; // in the pixels of the whole desktop
    uint32_t hz;
    BOOL hdr;
    uint32_t key; // as in BdDisplay
    WCHAR name[CCHDEVICENAME];
} Screen;

#define SCREENS 16

static void drop_screens(Screen *s, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        DROP(s[i].output);
        DROP(s[i].adapter);
    }
}

static BOOL is_hdr(IDXGIOutput *o) {
    IDXGIOutput6 *more = NULL;
    DXGI_OUTPUT_DESC1 d = {0};
    BOOL on = SUCCEEDED(IDXGIOutput_QueryInterface(o, &IID_IDXGIOutput6, (void **)&more)) && SUCCEEDED(IDXGIOutput6_GetDesc1(more, &d)) && d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    DROP(more);
    return on;
}

typedef struct {
    WCHAR screen[CCHDEVICENAME]; // the display it is part of
    WCHAR path[128];             // empty: there is no monitor
    WCHAR name[64];
} Monitor;

// What is connected to the displays. While Windows does not say, as it may on another desktop, that is nothing.
static uint32_t find_monitors(Monitor m[SCREENS]) {
    UINT32 n = 0, k = 0;
    uint32_t found = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n, &k) != ERROR_SUCCESS || !n) return 0;
    DISPLAYCONFIG_PATH_INFO *paths = calloc(n, sizeof *paths);
    DISPLAYCONFIG_MODE_INFO *modes = calloc(k ? k : 1, sizeof *modes);
    if (!paths || !modes || QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n, paths, &k, modes, NULL) != ERROR_SUCCESS) n = 0;
    for (UINT32 i = 0; found < SCREENS && i < n; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME s = {.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof s, paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id}};
        DISPLAYCONFIG_TARGET_DEVICE_NAME t = {.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof t, paths[i].targetInfo.adapterId, paths[i].targetInfo.id}};
        if (DisplayConfigGetDeviceInfo(&s.header) != ERROR_SUCCESS || DisplayConfigGetDeviceInfo(&t.header) != ERROR_SUCCESS) continue;
        Monitor *it = &m[found++];
        memcpy(it->screen, s.viewGdiDeviceName, sizeof it->screen);
        memcpy(it->path, t.monitorDevicePath, sizeof it->path);
        memcpy(it->name, t.monitorFriendlyDeviceName, sizeof it->name);
    }
    free(paths);
    free(modes);
    return found;
}

// Where several monitors show the same, the first one stands for them.
static const Monitor *monitor_of(const WCHAR *screen, const Monitor *m, uint32_t n) {
    for (uint32_t i = 0; i < n; i++)
        if (!wcscmp(m[i].screen, screen)) return &m[i];
    return NULL;
}

static uint32_t key_of(const Monitor *m) {
    if (!m) return BD_DISPLAY_UNKNOWN;
    if (!m->path[0] || wcsstr(m->path, BD_MONITOR_NAME)) return BD_DISPLAY_NOBODYS;
    return bd_display_key((const uint8_t *)m->path, wcsnlen(m->path, ARRAYSIZE(m->path)) * sizeof *m->path);
}

// Every display, the main one first. Give them back with drop_screens.
static uint32_t find_screens(Screen s[SCREENS]) {
    // Positions and sizes in real pixels, whatever this thread's windows are told.
    DPI_AWARENESS_CONTEXT was = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    IDXGIFactory1 *f = NULL;
    IDXGIAdapter1 *a = NULL;
    uint32_t n = 0;
    Monitor monitors[SCREENS];
    uint32_t known = find_monitors(monitors);
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f))) f = NULL;
    for (UINT i = 0; f && SUCCEEDED(IDXGIFactory1_EnumAdapters1(f, i, &a)); i++) {
        IDXGIOutput *o = NULL;
        for (UINT k = 0; n < SCREENS && SUCCEEDED(IDXGIAdapter1_EnumOutputs(a, k, &o)); k++) {
            DXGI_OUTPUT_DESC d;
            Screen it = {0};
            if (SUCCEEDED(IDXGIOutput_GetDesc(o, &d)) && d.AttachedToDesktop && SUCCEEDED(IDXGIOutput_QueryInterface(o, &IID_IDXGIOutput1, (void **)&it.output))) {
                DEVMODEW m = {.dmSize = sizeof m};
                it.adapter = a, it.at = d.DesktopCoordinates, it.hdr = is_hdr(o);
                memcpy(it.name, d.DeviceName, sizeof it.name);
                it.key = key_of(monitor_of(it.name, monitors, known));
                it.hz = EnumDisplaySettingsW(d.DeviceName, ENUM_CURRENT_SETTINGS, &m) && m.dmDisplayFrequency > 1 ? m.dmDisplayFrequency : 60;
                IDXGIAdapter1_AddRef(a);
                s[n++] = it;
                if (!it.at.left && !it.at.top) s[n - 1] = s[0], s[0] = it;
            }
            DROP(o);
        }
        DROP(a);
    }
    DROP(f);
    if (was) SetThreadDpiAwarenessContext(was);
    return n;
}

uint32_t bd_displays(BdDisplay *list, size_t max) {
    Screen s[SCREENS];
    uint32_t n = find_screens(s);
    for (uint32_t i = 0; i < n && i < max; i++) {
        BdPlace at = {s[i].at.left, s[i].at.top, s[i].at.right - s[i].at.left, s[i].at.bottom - s[i].at.top};
        list[i] = (BdDisplay){(uint32_t)at.w, (uint32_t)at.h, s[i].hz, s[i].hdr, s[i].key, at};
    }
    drop_screens(s, n);
    return n;
}

uint32_t bd_display_name(uint32_t key, uint8_t *buf, size_t len) {
    Monitor m[SCREENS];
    uint32_t n = find_monitors(m);
    for (uint32_t i = 0; i < n; i++) {
        if (key_of(&m[i]) != key || !m[i].name[0]) continue;
        int got = WideCharToMultiByte(CP_UTF8, 0, m[i].name, (int)wcsnlen(m[i].name, ARRAYSIZE(m[i].name)), (char *)buf, (int)len, NULL, NULL);
        return got > 0 ? (uint32_t)got : 0;
    }
    return 0;
}

void bd_screen(BdDisplay *d) {
    BdDisplay all[SCREENS] = {{.w = 1920, .h = 1080, .hz = 60}};
    uint32_t n = bd_displays(all, SCREENS);
    *d = all[0];
    // The window can go to any of them.
    for (uint32_t i = 1; i < n && i < SCREENS; i++) d->hdr |= all[i].hdr;
}

// ---------------------------------------------------------------- sizes

// How many displays there are, and the name of one of them.
static BOOL name_screen(uint32_t display, WCHAR name[CCHDEVICENAME]) {
    Screen s[SCREENS];
    uint32_t n = find_screens(s);
    if (display < n) memcpy(name, s[display].name, sizeof s->name);
    drop_screens(s, n);
    return display < n;
}

// A mode someone could work in.
static BOOL is_usable(const DEVMODEW *m) {
    return m->dmBitsPerPel == 32 && m->dmPelsWidth >= 800 && m->dmPelsHeight >= 600 && !(m->dmDisplayFlags & DM_INTERLACED);
}

uint32_t bd_sizes(uint32_t display, BdDisplay *list, size_t max) {
    WCHAR name[CCHDEVICENAME];
    if (!name_screen(display, name)) return 0;
    uint32_t n = 0;
    DEVMODEW m = {.dmSize = sizeof m};
    for (DWORD i = 0; EnumDisplaySettingsW(name, i, &m); i++) {
        if (!is_usable(&m)) continue;
        BdDisplay it = {.w = m.dmPelsWidth, .h = m.dmPelsHeight, .hz = m.dmDisplayFrequency};
        uint32_t at = 0;
        while (at < n && (list[at].w > it.w || (list[at].w == it.w && list[at].h > it.h))) at++;
        if (at < n && list[at].w == it.w && list[at].h == it.h) {
            if (it.hz > list[at].hz) list[at].hz = it.hz;
            continue;
        }
        // Full: the smallest gives way.
        if (n < max) n++;
        else if (at == n) continue;
        memmove(&list[at + 1], &list[at], (n - 1 - at) * sizeof *list);
        list[at] = it;
    }
    return n;
}

// Displays with a size of our choosing, and what they had before. Only the thread that serves the
// visitor changes sizes.
static struct {
    WCHAR name[CCHDEVICENAME];
    uint32_t w, h, hz;
} resized[SCREENS];
static uint32_t resized_count;

// Temporary: Windows itself undoes it should this program end without doing so.
static BOOL set_mode(const WCHAR *name, uint32_t w, uint32_t h, uint32_t hz) {
    DEVMODEW m = {.dmSize = sizeof m, .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY, .dmPelsWidth = w, .dmPelsHeight = h, .dmDisplayFrequency = hz};
    return ChangeDisplaySettingsExW(name, &m, NULL, CDS_FULLSCREEN, NULL) == DISP_CHANGE_SUCCESSFUL;
}

// Back to what the owner has set, unless the display was already showing something else. What fails, as
// it may while the screen is locked, is tried again after the next visit.
static BOOL undo(uint32_t at) {
    const WCHAR *name = resized[at].name;
    uint32_t w = resized[at].w, h = resized[at].h;
    DEVMODEW own = {.dmSize = sizeof own};
    BOOL same = EnumDisplaySettingsW(name, ENUM_REGISTRY_SETTINGS, &own) && own.dmPelsWidth == w && own.dmPelsHeight == h;
    BOOL ok = (same && ChangeDisplaySettingsExW(name, NULL, NULL, 0, NULL) == DISP_CHANGE_SUCCESSFUL) || set_mode(name, w, h, resized[at].hz);
    if (ok) resized[at] = resized[--resized_count];
    return ok;
}

int32_t bd_resize(uint32_t display, uint32_t w, uint32_t h) {
    WCHAR name[CCHDEVICENAME];
    DEVMODEW now = {.dmSize = sizeof now}, m = {.dmSize = sizeof m};
    if (!name_screen(display, name) || !EnumDisplaySettingsW(name, ENUM_CURRENT_SETTINGS, &now)) return 0;
    uint32_t hz = 0, at = 0;
    while (at < resized_count && wcscmp(resized[at].name, name)) at++;
    if (!w) return at == resized_count || undo(at);
    if (now.dmPelsWidth == w && now.dmPelsHeight == h) return 1;
    for (DWORD i = 0; EnumDisplaySettingsW(name, i, &m); i++) {
        if (is_usable(&m) && m.dmPelsWidth == w && m.dmPelsHeight == h && m.dmDisplayFrequency > hz) hz = m.dmDisplayFrequency;
    }
    if (!hz || at == SCREENS || !set_mode(name, w, h, hz)) return 0;
    if (at == resized_count) {
        memcpy(resized[at].name, name, sizeof name);
        resized[at].w = now.dmPelsWidth, resized[at].h = now.dmPelsHeight, resized[at].hz = now.dmDisplayFrequency;
        resized_count++;
    }
    return 1;
}

void bd_resize_undo(void) {
    for (uint32_t i = resized_count; i-- > 0;) undo(i);
}

int32_t bd_is_bare(void) {
    UINT32 n = 0, k = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n, &k) != ERROR_SUCCESS || !n) return -1;
    DISPLAYCONFIG_PATH_INFO *paths = calloc(n, sizeof *paths);
    DISPLAYCONFIG_MODE_INFO *modes = calloc(k ? k : 1, sizeof *modes);
    int32_t bare = paths && modes && QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n, paths, &k, modes, NULL) == ERROR_SUCCESS && n ? 1 : -1;
    for (UINT32 i = 0; bare == 1 && i < n; i++) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME t = {.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof t, paths[i].targetInfo.adapterId, paths[i].targetInfo.id}};
        // Windows keeps a desktop going on an output with nothing on it, and that has no monitor to name.
        if (DisplayConfigGetDeviceInfo(&t.header) != ERROR_SUCCESS) bare = -1;
        else if (t.monitorDevicePath[0] && !wcsstr(t.monitorDevicePath, BD_MONITOR_NAME)) bare = 0;
    }
    free(paths);
    free(modes);
    return bare;
}

// ---------------------------------------------------------------- encoder

#define FRAMES 5 // one more than can be inside, being filled and waiting

typedef struct {
    IMFActivate *maker;
    IMFTransform *unit;
    ICodecAPI *knobs;
    IMFMediaEventGenerator *news;
    HANDLE listener;
    uint32_t codec, w, h, fps;
    uint32_t key;         // of the display it is for
    volatile LONG room;   // frames it asked for
    volatile LONG inside; // frames it has not answered yet
    BdGpu *gpu;
    BdBlit blit;
    BdPaint paint;
    ID3D11Texture2D *frames[FRAMES];
    uint32_t next;
    LONGLONG time; // microseconds that never wrap, equal to the capture time in the low 32 bits
    BOOL soft;       // the processor does it, on the thread that calls. Then the second of `frames` is one it can read
    uint32_t began;  // when it began with this one
    uint32_t took;   // and how long the last one took
    BdSpend spend;
    uint8_t last[240 * 135]; // a few pixels of the last picture, which is no larger than src/rate.blood allows
    BOOL whole;     // it is a key frame
    uint32_t bytes; // of it
} Encoder;

static HANDLE wake; // something changed for the capture thread

void bd_wake(void) {
    if (wake) SetEvent(wake);
}

// From codecapi.h, whose names only work in C++ with some headers.
static const GUID KNOB_MODE = {0x1c0608e9, 0x370c, 0x4710, {0x8a, 0x58, 0xcb, 0x61, 0x81, 0xc4, 0x24, 0x23}};      // AVEncCommonRateControlMode
static const GUID KNOB_RATE = {0xf7222374, 0x2144, 0x4815, {0xb5, 0x50, 0xa3, 0x7f, 0x8e, 0x12, 0xee, 0x52}};      // AVEncCommonMeanBitRate
static const GUID KNOB_HASTE = {0x9c27891a, 0xed7a, 0x40e1, {0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee}};     // AVLowLatencyMode
static const GUID KNOB_B_FRAMES = {0x8d390aac, 0xdc5c, 0x4200, {0xb5, 0x7f, 0x81, 0x4d, 0x04, 0xba, 0xba, 0xb2}};  // AVEncMPVDefaultBPictureCount
static const GUID KNOB_KEY_EVERY = {0x95f31b26, 0x95a4, 0x41aa, {0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1}}; // AVEncMPVGOPSize
static const GUID KNOB_KEY_NOW = {0x398c1b98, 0x8353, 0x475a, {0x9e, 0xf2, 0x8f, 0x26, 0x5d, 0x26, 0x03, 0x45}};   // AVEncVideoForceKeyFrame
static const GUID KNOB_QP = {0x2cb5696b, 0x23fb, 0x4ce1, {0xa0, 0xf9, 0xef, 0x5b, 0x90, 0xfd, 0x55, 0xca}};        // AVEncVideoEncodeQP
static const GUID KNOB_THREADS = {0xb0c8bf60, 0x16f7, 0x4951, {0xa3, 0x0b, 0x1d, 0xb1, 0x60, 0x92, 0x93, 0xd6}};   // AVEncNumWorkerThreads
static const GUID KNOB_CARE = {0x98332df8, 0x03cd, 0x476b, {0x89, 0xfa, 0x3f, 0x9e, 0x44, 0x2d, 0xec, 0x9f}};      // AVEncCommonQualityVsSpeed
static const GUID KNOB_CABAC = {0xee6cad62, 0xd305, 0x4248, {0xa5, 0x0e, 0xe1, 0xb2, 0x55, 0xf7, 0xca, 0xf8}};     // AVEncH264VCABACEnable

static GUID type_of(uint32_t codec) { return codec & (BD_AV1 | BD_AV1_HDR) ? MFVideoFormat_AV1 : codec & BD_AVC ? MFVideoFormat_H264 : MFVideoFormat_HEVC; }
static GUID frame_type(uint32_t codec) { return codec & BD_HDR ? MFVideoFormat_P010 : MFVideoFormat_NV12; }

static BOOL turn_knob(Encoder *e, const GUID *what, VARTYPE type, uint32_t value) {
    VARIANT v = {0};
    v.vt = type;
    if (type == VT_BOOL) v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    else v.ulVal = value;
    return e->knobs && SUCCEEDED(ICodecAPI_SetValue(e->knobs, what, &v));
}

// The encoder in the processor takes nothing but this type.
static BOOL turn_fineness(Encoder *e, uint32_t qp) {
    VARIANT v = {0};
    v.vt = VT_UI8, v.ullVal = qp;
    return e->knobs && SUCCEEDED(ICodecAPI_SetValue(e->knobs, &KNOB_QP, &v));
}

static uint32_t labor(const Encoder *e) {
    uint32_t took = e->soft ? bd_clock_us() - e->began : 0;
    return e->soft && !took ? 1 : took;
}

// Hands one encoded frame on: units with their length in front, instead of start codes between them.
static void send_frame(Encoder *e, const uint8_t *data, size_t len, BOOL key, uint32_t ts) {
    if (e->codec & (BD_AV1 | BD_AV1_HDR)) {
        bd_push(out, (BdEvent){.kind = BD_VIDEO, .a = key, .b = e->codec, .c = e->key, .ts = ts}, data, len);
        return;
    }
    uint8_t head[1024];
    UINT32 head_len = 0;
    const uint8_t *unit;
    size_t at = 0, n = 0, count = 0;
    BOOL has_sets = FALSE, h264 = (e->codec & BD_AVC) != 0;
    while (bd_annexb_next(data, len, &at, &unit, &n)) count++, has_sets |= n && bd_unit_type(unit[0], h264) == (h264 ? BD_H264_SPS : BD_HEVC_SPS);
    // Some encoders keep the parameter sets to themselves.
    IMFMediaType *type = NULL;
    if (key && !has_sets && SUCCEEDED(IMFTransform_GetOutputCurrentType(e->unit, 0, &type))) {
        if (FAILED(IMFMediaType_GetBlob(type, &MF_MT_MPEG_SEQUENCE_HEADER, head, sizeof head, &head_len))) head_len = 0;
        IMFMediaType_Release(type);
    }
    // A start code is at least three bytes and becomes four.
    uint8_t *buf = malloc(head_len + len + count + 8), *p = buf;
    if (!buf) return;
    const struct { const uint8_t *data; size_t len; } parts[] = {{head, head_len}, {data, len}};
    for (int i = 0; i < 2; i++)
        for (at = 0; bd_annexb_next(parts[i].data, parts[i].len, &at, &unit, &n);) {
            if (n < 2 || bd_unit_type(unit[0], h264) == (h264 ? BD_H264_AUD : BD_HEVC_AUD)) continue; // access unit delimiters say nothing
            p[0] = (uint8_t)(n >> 24), p[1] = (uint8_t)(n >> 16), p[2] = (uint8_t)(n >> 8), p[3] = (uint8_t)n;
            memcpy(p + 4, unit, n);
            p += 4 + n;
        }
    if (p == buf) free(buf);
    else bd_push_owned(out, (BdEvent){.kind = BD_VIDEO, .a = key, .b = e->codec, .c = e->key, .d = labor(e), .ts = ts, .len = (uint32_t)(p - buf)}, buf);
}

static void collect(Encoder *e) {
    MFT_OUTPUT_STREAM_INFO info = {0};
    MFT_OUTPUT_DATA_BUFFER o = {0};
    DWORD status = 0;
    IMFMediaBuffer *b = NULL;
    IMFTransform_GetOutputStreamInfo(e->unit, 0, &info);
    if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
        if (FAILED(MFCreateSample(&o.pSample)) || FAILED(MFCreateMemoryBuffer(info.cbSize ? info.cbSize : 4 << 20, &b))) {
            DROP(o.pSample);
            return;
        }
        IMFSample_AddBuffer(o.pSample, b);
        DROP(b);
    }
    HRESULT hr = IMFTransform_ProcessOutput(e->unit, 0, 1, &o, &status);
    if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
        IMFMediaType *t = NULL;
        if (SUCCEEDED(IMFTransform_GetOutputAvailableType(e->unit, 0, 0, &t))) {
            IMFTransform_SetOutputType(e->unit, 0, t, 0);
            IMFMediaType_Release(t);
        }
    } else {
        InterlockedDecrement(&e->inside);
        SetEvent(wake);
    }
    BYTE *data = NULL;
    DWORD len = 0;
    if (SUCCEEDED(hr) && o.pSample && SUCCEEDED(IMFSample_ConvertToContiguousBuffer(o.pSample, &b)) && SUCCEEDED(IMFMediaBuffer_Lock(b, &data, NULL, &len))) {
        UINT32 key = 0;
        LONGLONG t = 0;
        IMFSample_GetUINT32(o.pSample, &MFSampleExtension_CleanPoint, &key);
        IMFSample_GetSampleTime(o.pSample, &t);
        e->bytes = len, e->whole = key != 0;
        if (len) send_frame(e, data, len, key != 0, (uint32_t)(uint64_t)(t / 10));
        IMFMediaBuffer_Unlock(b);
    }
    DROP(b);
    DROP(o.pEvents);
    DROP(o.pSample);
}

static DWORD WINAPI listen(void *ctx) {
    Encoder *e = ctx;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    for (;;) {
        IMFMediaEvent *ev = NULL;
        MediaEventType type = MEUnknown;
        // Fails once the encoder shuts down.
        if (FAILED(IMFMediaEventGenerator_GetEvent(e->news, 0, &ev))) return 0;
        IMFMediaEvent_GetType(ev, &type);
        IMFMediaEvent_Release(ev);
        if (type == METransformNeedInput) {
            InterlockedIncrement(&e->room);
            SetEvent(wake);
        } else if (type == METransformHaveOutput) collect(e);
        else if (type == MEError) {
            bd_push(out, (BdEvent){.kind = BD_CAPTURE_LOST}, NULL, 0);
            return 0;
        }
    }
}

static void close_encoder(Encoder **which) {
    Encoder *e = *which;
    *which = NULL;
    if (!e) return;
    // A fault in NVIDIA's driver (seen in 32.0.16.2147): what its encoder still does with a picture, on a thread of
    // Windows, does not keep the encoder alive. Freed too early, it crashes the program. So it first answers them all,
    // which takes milliseconds. One that does not is shut down, but its memory is never freed.
    HANDLE either[] = {e->listener, wake}; // the listener sets the second for every answer
    for (ULONGLONG now = GetTickCount64(), last = now + 500; e->inside > 0 && now < last; now = GetTickCount64())
        if (WaitForMultipleObjects(2, either, FALSE, (DWORD)(last - now)) != WAIT_OBJECT_0 + 1) break;
    if (e->inside > 0) IMFTransform_AddRef(e->unit);
    if (e->unit) IMFTransform_ProcessMessage(e->unit, MFT_MESSAGE_COMMAND_FLUSH, 0);
    IMFShutdown *end = NULL;
    if (e->unit && SUCCEEDED(IMFTransform_QueryInterface(e->unit, &IID_IMFShutdown, (void **)&end))) IMFShutdown_Shutdown(end);
    DROP(end);
    if (e->maker) IMFActivate_ShutdownObject(e->maker);
    if (e->listener) {
        // A driver that never answers may keep its memory; it must not keep the program.
        BOOL gone = WaitForSingleObject(e->listener, 2000) == WAIT_OBJECT_0;
        CloseHandle(e->listener);
        if (!gone) return;
    }
    DROP(e->news);
    DROP(e->knobs);
    DROP(e->unit);
    DROP(e->maker);
    for (int i = 0; i < FRAMES; i++) DROP(e->frames[i]);
    bd_close_blit(&e->blit);
    bd_close_paint(&e->paint);
    free(e);
}

// An encoder spends its bits per frame. When fewer come than it was told, each may have more of them.
static uint32_t bits(const Encoder *e, const BdCapture *c) {
    uint32_t told = c->fps >= 10 && c->fps < e->fps ? e->fps : c->fps;
    uint64_t rate = (uint64_t)c->kbps * 1000 * told / (c->fps ? c->fps : 1), most = e->codec == BD_H264 ? 50000000 : UINT32_MAX; // as in src/rate.blood
    return (uint32_t)(rate < most ? rate : most);
}

static IMFMediaType *video_type(GUID sub, const Encoder *e) {
    IMFMediaType *t = NULL;
    if (FAILED(MFCreateMediaType(&t))) return NULL;
    IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, &sub);
    IMFMediaType_SetUINT64(t, &MF_MT_FRAME_SIZE, (UINT64)e->w << 32 | e->h);
    IMFMediaType_SetUINT64(t, &MF_MT_FRAME_RATE, (UINT64)e->fps << 32 | 1);
    IMFMediaType_SetUINT64(t, &MF_MT_PIXEL_ASPECT_RATIO, (UINT64)1 << 32 | 1);
    IMFMediaType_SetUINT32(t, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT32(t, &MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    BOOL hdr = (e->codec & BD_HDR) != 0;
    IMFMediaType_SetUINT32(t, &MF_MT_YUV_MATRIX, hdr ? MFVideoTransferMatrix_BT2020_10 : MFVideoTransferMatrix_BT709);
    IMFMediaType_SetUINT32(t, &MF_MT_VIDEO_PRIMARIES, hdr ? MFVideoPrimaries_BT2020 : MFVideoPrimaries_BT709);
    IMFMediaType_SetUINT32(t, &MF_MT_TRANSFER_FUNCTION, hdr ? MFVideoTransFunc_2084 : MFVideoTransFunc_709);
    return t;
}

// The one in the processor. How finely it draws has to be set before the types, or the first picture ignores it.
static BOOL set_up_soft(Encoder *e, const BdCapture *c) {
    SYSTEM_INFO cores;
    GetSystemInfo(&cores);
    uint32_t half = cores.dwNumberOfProcessors / 2;
    if (bd_looks(c->w, c->h) > sizeof e->last) return FALSE;
    bd_spend_start(&e->spend, c->kbps, c->fps, c->w, c->h);
    // The others are for the people who sit there.
    turn_knob(e, &KNOB_THREADS, VT_UI4, half < 1 ? 1 : half > 4 ? 4 : half);
    // Never 100, the quickest: with that it writes pictures that no decoder can read.
    turn_knob(e, &KNOB_CARE, VT_UI4, 33);
    turn_knob(e, &KNOB_CABAC, VT_BOOL, 1);
    return turn_knob(e, &KNOB_MODE, VT_UI4, eAVEncCommonRateControlMode_Quality) && turn_fineness(e, bd_spend_qp(&e->spend, TRUE));
}

static BOOL set_up(Encoder *e, const BdCapture *c) {
    IMFAttributes *at = NULL;
    if (FAILED(IMFActivate_ActivateObject(e->maker, &IID_IMFTransform, (void **)&e->unit)) || (FAILED(IMFTransform_GetAttributes(e->unit, &at)) && !e->soft)) return FALSE;
    if (at) {
        if (!e->soft) IMFAttributes_SetUINT32(at, &MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
        IMFAttributes_SetUINT32(at, &MF_LOW_LATENCY, TRUE);
        IMFAttributes_Release(at);
    }
    // Fails for an encoder on another graphics card than the display.
    if (!e->soft && FAILED(IMFTransform_ProcessMessage(e->unit, MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)e->gpu->manager))) return FALSE;
    if (FAILED(IMFTransform_QueryInterface(e->unit, &IID_ICodecAPI, (void **)&e->knobs))) e->knobs = NULL;
    // Not every encoder has every knob. What it cannot do it does its own way.
    if (e->soft) {
        if (!set_up_soft(e, c)) return FALSE;
    } else {
        if (!turn_knob(e, &KNOB_MODE, VT_UI4, eAVEncCommonRateControlMode_LowDelayVBR)) turn_knob(e, &KNOB_MODE, VT_UI4, eAVEncCommonRateControlMode_CBR);
        turn_knob(e, &KNOB_RATE, VT_UI4, c->kbps * 1000);
    }
    turn_knob(e, &KNOB_HASTE, VT_BOOL, 1);
    turn_knob(e, &KNOB_B_FRAMES, VT_UI4, 0);
    // Key frames only when the viewer needs one.
    if (!turn_knob(e, &KNOB_KEY_EVERY, VT_UI4, UINT32_MAX)) turn_knob(e, &KNOB_KEY_EVERY, VT_UI4, 65535);
    IMFMediaType *to = video_type(type_of(e->codec), e), *from = video_type(frame_type(e->codec), e);
    BOOL ok = to && from;
    if (ok) {
        IMFMediaType_SetUINT32(to, &MF_MT_AVG_BITRATE, c->kbps * 1000);
        // Main in eight bits, and in ten. AV1 counts them the same way, but only wants to hear of ten.
        BOOL h264 = (e->codec & BD_AVC) != 0;
        if (e->codec != BD_AV1) IMFMediaType_SetUINT32(to, &MF_MT_MPEG2_PROFILE, e->soft ? eAVEncH264VProfile_Main : h264 ? eAVEncH264VProfile_High : e->codec & BD_HDR ? eAVEncH265VProfile_Main_420_10 : eAVEncH265VProfile_Main_420_8);
        ok = SUCCEEDED(IMFTransform_SetOutputType(e->unit, 0, to, 0));
        // Not every old one has the profile with the best picture.
        if (!ok && h264) ok = SUCCEEDED(IMFMediaType_SetUINT32(to, &MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main)) && SUCCEEDED(IMFTransform_SetOutputType(e->unit, 0, to, 0));
        ok = ok && SUCCEEDED(IMFTransform_SetInputType(e->unit, 0, from, 0));
    }
    DROP(to);
    DROP(from);
    return ok && (e->soft || SUCCEEDED(IMFTransform_QueryInterface(e->unit, &IID_IMFMediaEventGenerator, (void **)&e->news)));
}

static BOOL make_frames(Encoder *e) {
    D3D11_TEXTURE2D_DESC d = {.Width = e->w, .Height = e->h, .MipLevels = 1, .ArraySize = 1, .Format = e->codec & BD_HDR ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, .SampleDesc = {.Count = 1}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_VIDEO_ENCODER};
    if (e->soft) {
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(ID3D11Device_CreateTexture2D(e->gpu->device, &d, NULL, &e->frames[0]))) return FALSE;
        d.BindFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(ID3D11Device_CreateTexture2D(e->gpu->device, &d, NULL, &e->frames[1]));
    }
    for (int i = 0; i < FRAMES; i++) {
        if (SUCCEEDED(ID3D11Device_CreateTexture2D(e->gpu->device, &d, NULL, &e->frames[i]))) continue;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(ID3D11Device_CreateTexture2D(e->gpu->device, &d, NULL, &e->frames[i]))) return FALSE;
    }
    return TRUE;
}

// The hardware encoders for this, only those of the chip itself where Windows can tell: starting one of another maker
// takes a quarter of a second, and then it fails.
static UINT32 find_encoders(BdGpu *gpu, uint32_t codec, IMFActivate ***list) {
    MFT_REGISTER_TYPE_INFO from = {MFMediaType_Video, frame_type(codec)}, to = {MFMediaType_Video, type_of(codec)};
    const UINT32 kind = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;
    IMFAttributes *only = NULL;
    IDXGIDevice *device = NULL;
    IDXGIAdapter *chip = NULL;
    DXGI_ADAPTER_DESC d;
    UINT32 n = 0;
    if (SUCCEEDED(ID3D11Device_QueryInterface(gpu->device, &IID_IDXGIDevice, (void **)&device)) && SUCCEEDED(IDXGIDevice_GetAdapter(device, &chip)) && SUCCEEDED(IDXGIAdapter_GetDesc(chip, &d)) && SUCCEEDED(MFCreateAttributes(&only, 1)) &&
        SUCCEEDED(IMFAttributes_SetBlob(only, &MFT_ENUM_ADAPTER_LUID, (const UINT8 *)&d.AdapterLuid, sizeof d.AdapterLuid)) && FAILED(MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER, kind, &from, &to, only, list, &n))) n = 0;
    DROP(only);
    DROP(chip);
    DROP(device);
    if (n) return n;
    // An old driver may not say which chip it is for.
    CoTaskMemFree(*list);
    *list = NULL;
    return SUCCEEDED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, kind, &from, &to, list, &n)) ? n : 0;
}

static BOOL has_encoder(BdGpu *gpu, uint32_t codec) {
    IMFActivate **list = NULL;
    UINT32 n = find_encoders(gpu, codec, &list);
    for (UINT32 i = 0; i < n; i++) IMFActivate_Release(list[i]);
    CoTaskMemFree(list);
    return n > 0;
}

// The one that Windows has for any computer.
static UINT32 find_soft_encoders(IMFActivate ***list) {
    MFT_REGISTER_TYPE_INFO from = {MFMediaType_Video, MFVideoFormat_NV12}, to = {MFMediaType_Video, MFVideoFormat_H264};
    UINT32 n = 0;
    return SUCCEEDED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &from, &to, list, &n)) ? n : 0;
}

// Opens the first encoder that works on `gpu`, or with BD_SOFT in the processor. `trial` only finds out whether there
// is one.
static Encoder *open_encoder(BdGpu *gpu, const BdCapture *c, BOOL trial) {
    IMFActivate **list = NULL;
    BOOL soft = (c->codec & BD_SOFT) != 0;
    UINT32 n = soft ? find_soft_encoders(&list) : find_encoders(gpu, c->codec, &list);
    Encoder *e = NULL;
    for (UINT32 i = 0; i < n; i++) {
        if (e || !(e = calloc(1, sizeof *e))) {
            IMFActivate_Release(list[i]);
            continue;
        }
        e->maker = list[i], e->gpu = gpu, e->codec = c->codec & ~(uint32_t)BD_SOFT, e->soft = soft, e->w = c->w, e->h = c->h, e->fps = c->fps;
        if (!set_up(e, c)) close_encoder(&e);
    }
    CoTaskMemFree(list);
    if (!e || trial) return e;
    BOOL ok = make_frames(e) && SUCCEEDED(IMFTransform_ProcessMessage(e->unit, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)) && SUCCEEDED(IMFTransform_ProcessMessage(e->unit, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
    if (ok && soft) e->room = 1; // for good: it is done with one before it gets the next
    else if (ok) e->listener = CreateThread(NULL, 0, listen, e, 0, NULL);
    if (!ok || (!soft && !e->listener)) close_encoder(&e);
    return e;
}

// A frame in ordinary memory, where the processor can get at it.
static HRESULT fetch(Encoder *e, ID3D11Texture2D *frame, IMFMediaBuffer **b) {
    ID3D11Resource *flat = (ID3D11Resource *)e->frames[1];
    D3D11_MAPPED_SUBRESOURCE from;
    BYTE *to = NULL;
    DWORD len = e->w * e->h / 2 * 3;
    HRESULT hr = MFCreateMemoryBuffer(len, b);
    if (FAILED(hr)) return hr;
    ID3D11DeviceContext_CopyResource(e->gpu->context, flat, (ID3D11Resource *)frame);
    if (FAILED(hr = ID3D11DeviceContext_Map(e->gpu->context, flat, 0, D3D11_MAP_READ, 0, &from))) return hr;
    // Waiting for the chip is no work.
    e->began = bd_clock_us();
    if (SUCCEEDED(hr = IMFMediaBuffer_Lock(*b, &to, NULL, NULL))) {
        // The colours follow the last line, half as many lines as there are.
        for (uint32_t y = 0; y < e->h / 2 * 3; y++) memcpy(to + (size_t)y * e->w, (const BYTE *)from.pData + (size_t)y * from.RowPitch, e->w);
        e->spend.changed = bd_changed(e->last, to, e->w, e->h, e->w);
        IMFMediaBuffer_Unlock(*b);
        IMFMediaBuffer_SetCurrentLength(*b, len);
    }
    ID3D11DeviceContext_Unmap(e->gpu->context, flat, 0);
    return hr;
}

typedef enum { SENT, BEHIND, BROKEN } Fate;

// `white` is that of a picture in HDR.
static Fate encode(Encoder *e, ID3D11Texture2D *picture, float white, DXGI_MODE_ROTATION turn, uint32_t ts, BOOL key) {
    // Behind already: waiting for the next picture costs less delay than queueing this one.
    if (e->room < 1 || e->inside > 2 || bd_queue_videos(out) > 3) return BEHIND;
    ID3D11Texture2D *frame = e->frames[e->next];
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(picture, &d);
    BdPicture p = {.from = picture, .part = {0, 0, (LONG)d.Width, (LONG)d.Height}, .from_rgb = 1, .turn = turn, .to = frame, .place = {0, 0, (LONG)e->w, (LONG)e->h}};
    if (e->codec & BD_HDR ? !bd_to_hdr(e->gpu, &e->paint, picture, white, turn, frame) : !bd_blit(e->gpu, &e->blit, &p)) return BROKEN;
    ID3D11DeviceContext_Flush(e->gpu->context);
    // Encoders want time to pass.
    uint32_t step = ts - (uint32_t)(uint64_t)e->time;
    e->time = e->time ? e->time + (step && step < 0xF0000000u ? step : 1) : ts;
    IMFSample *s = NULL;
    IMFMediaBuffer *b = NULL;
    IMF2DBuffer *flat = NULL;
    HRESULT hr = MFCreateSample(&s);
    if (SUCCEEDED(hr) && e->soft) hr = fetch(e, frame, &b);
    else if (SUCCEEDED(hr)) hr = MFCreateDXGISurfaceBuffer(&IID_ID3D11Texture2D, (IUnknown *)frame, 0, FALSE, &b);
    if (SUCCEEDED(hr) && !e->soft && SUCCEEDED(IMFMediaBuffer_QueryInterface(b, &IID_IMF2DBuffer, (void **)&flat))) {
        DWORD len = 0;
        if (SUCCEEDED(IMF2DBuffer_GetContiguousLength(flat, &len))) IMFMediaBuffer_SetCurrentLength(b, len);
    }
    if (SUCCEEDED(hr)) hr = IMFSample_AddBuffer(s, b);
    if (SUCCEEDED(hr)) {
        IMFSample_SetSampleTime(s, e->time * 10);
        IMFSample_SetSampleDuration(s, 10000000 / (e->fps ? e->fps : 60));
        if (key) turn_knob(e, &KNOB_KEY_NOW, VT_UI4, 1);
        if (e->soft) turn_fineness(e, bd_spend_qp(&e->spend, key)), e->bytes = 0;
        else InterlockedDecrement(&e->room);
        InterlockedIncrement(&e->inside);
        hr = IMFTransform_ProcessInput(e->unit, 0, s, 0);
        if (FAILED(hr)) InterlockedDecrement(&e->inside);
        if (!e->soft) e->next = (e->next + 1) % FRAMES;
        // It may first say what comes out, which is not a picture yet.
        for (int i = 0; SUCCEEDED(hr) && e->soft && e->inside && i < 4; i++) collect(e);
        if (e->soft) e->inside = 0, e->took = labor(e), bd_spend_took(&e->spend, e->bytes, e->whole, step);
    }
    DROP(flat);
    DROP(b);
    DROP(s);
    return SUCCEEDED(hr) ? SENT : BROKEN;
}

static volatile LONG softened; // as bd_soften has it

int32_t bd_soften(uint32_t what) {
    InterlockedExchange(&softened, (LONG)what);
    bd_encoders_forget();
    return 1;
}
int bd_is_softened(uint32_t what) { return ((uint32_t)softened & what) != 0; }

static uint32_t try_encoders(IDXGIAdapter *on) {
    uint32_t found = 0;
    BdGpu g;
    if (!bd_open_gpu(&g, on)) return 0;
    static const uint32_t ALL[] = {BD_HEVC, BD_AV1, BD_HEVC_HDR, BD_AV1_HDR, BD_H264, BD_H264_LARGE};
    for (size_t i = 0; i < ARRAYSIZE(ALL) && !bd_is_softened(1); i++) {
        BdCapture c = {.codec = ALL[i], .w = 1920, .h = 1080, .fps = 60, .kbps = 20000};
        if (ALL[i] == BD_H264_LARGE) c.w = 4096, c.h = 2160, c.fps = 28; // as many as src/rate.blood asks for
        Encoder *e = open_encoder(&g, &c, TRUE);
        if (e) found |= ALL[i];
        close_encoder(&e);
    }
    // Only a chip without any H.264 leaves that to the processor. One that has it and fails may just be busy, as some
    // take only so many videos at a time, and will do it later.
    if (!(found & BD_AVC) && (bd_is_softened(1) || !has_encoder(&g, BD_H264))) {
        Encoder *e = open_encoder(&g, &(BdCapture){.codec = BD_H264 | BD_SOFT, .w = 1920, .h = 1080, .fps = 30, .kbps = 10000}, TRUE);
        if (e) found |= BD_H264 | BD_SOFT;
        close_encoder(&e);
    }
    bd_close_gpu(&g);
    return found;
}

static SRWLOCK trying = SRWLOCK_INIT; // guards these
static struct {
    LUID chip;
    uint32_t codecs;
    ULONGLONG retry_at;
} known[8];
static uint32_t known_count;
static volatile LONG capturing; // the capture thread is there

void bd_encoders_forget(void) {
    AcquireSRWLockExclusive(&trying);
    known_count = 0;
    ReleaseSRWLockExclusive(&trying);
}

// Those of the graphics chip that draws the main display, which changes when a display on another chip
// takes its place. Windows can start the host at the sign-in screen before the driver is ready.
// Keep working encoders, but let a later connection retry a failed probe on the very same chip. The one in the processor
// is no reason to stop looking for a better one, except during a visit.
uint32_t bd_encoders(void) {
    AcquireSRWLockExclusive(&trying);
    if (!wake) wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    Screen s[SCREENS];
    uint32_t n = find_screens(s), i = 0;
    DXGI_ADAPTER_DESC1 d = {0};
    if (n) IDXGIAdapter1_GetDesc1(s[0].adapter, &d);
    while (i < known_count && memcmp(&known[i].chip, &d.AdapterLuid, sizeof(LUID))) i++;
    uint32_t codecs = i < known_count ? known[i].codecs : 0;
    if (i == known_count || (known[i].retry_at && GetTickCount64() >= known[i].retry_at && !(known[i].codecs & BD_SOFT && capturing))) {
        codecs = try_encoders(n ? (IDXGIAdapter *)s[0].adapter : NULL);
        if (i < ARRAYSIZE(known)) {
            known[i].chip = d.AdapterLuid;
            known[i].codecs = codecs;
            // Every visit needs a codec that also works with HDR off.
            known[i].retry_at = codecs & (BD_HEVC | BD_AV1 | BD_AVC) && !(codecs & BD_SOFT) ? 0 : GetTickCount64() + 1000;
            if (i == known_count) known_count++;
        }
    }
    drop_screens(s, n);
    ReleaseSRWLockExclusive(&trying);
    return codecs;
}

// ---------------------------------------------------------------- sound

static const GUID ENUMERATOR = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID IID_ENUMERATOR = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID IID_CLIENT = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const GUID BD_IID_RENDER = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};
const GUID BD_IID_CAPTURE = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};

static IMMDevice *speakers(void) {
    IMMDeviceEnumerator *all = NULL;
    IMMDevice *d = NULL;
    if (!bd_start_media() || FAILED(CoCreateInstance(&ENUMERATOR, NULL, CLSCTX_ALL, &IID_ENUMERATOR, (void **)&all))) return NULL;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(all, eRender, eConsole, &d))) d = NULL;
    IMMDeviceEnumerator_Release(all);
    return d;
}

static BOOL name_of(IMMDevice *d, WCHAR *id, size_t len) {
    WCHAR *s = NULL;
    if (FAILED(IMMDevice_GetId(d, &s))) return FALSE;
    lstrcpynW(id, s, (int)len);
    CoTaskMemFree(s);
    return TRUE;
}

int bd_sound_moved(const WCHAR *id) {
    WCHAR now[256] = {0};
    IMMDevice *d = speakers();
    BOOL known = d && name_of(d, now, 256);
    DROP(d);
    return known && lstrcmpW(now, id) != 0;
}

struct IAudioClient *bd_open_sound(HANDLE turn, int loop, WCHAR *id, size_t id_len) {
    IMMDevice *d = speakers();
    IAudioClient *c = NULL;
    WAVEFORMATEX f = {.wFormatTag = WAVE_FORMAT_PCM, .nChannels = 2, .nSamplesPerSec = 48000, .wBitsPerSample = 16, .nBlockAlign = 4, .nAvgBytesPerSec = 192000};
    DWORD how = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | (loop ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0);
    BOOL ok = d && name_of(d, id, id_len) && SUCCEEDED(IMMDevice_Activate(d, &IID_CLIENT, CLSCTX_ALL, NULL, (void **)&c)) && SUCCEEDED(IAudioClient_Initialize(c, AUDCLNT_SHAREMODE_SHARED, how, 0, 0, &f, NULL)) && SUCCEEDED(IAudioClient_SetEventHandle(c, turn));
    DROP(d);
    if (!ok) DROP(c);
    return c;
}

static HANDLE hearing, deaf; // the thread, and the event that ends it
static BdCutter cutter;

static void pass_on(int cut) {
    if (cut) bd_push(&bd_queues[BD_SOUND], (BdEvent){.kind = BD_AUDIO}, cutter.at, cut == BD_CUT_BLOCK ? sizeof cutter.at : 0);
}

// What is heard after this has nothing to do with what was heard before, and may be for someone else. Only while nobody
// listens.
static void end_sound(void) {
    cutter = (BdCutter){0};
    pass_on(BD_CUT_END);
}

static void hear(const int16_t *from, UINT32 frames) {
    for (UINT32 i = 0; i < frames; i++) pass_on(bd_hear(&cutter, from ? from[i * 2] : 0, from ? from[i * 2 + 1] : 0));
}

// Once nothing plays any more nothing comes, not even silence.
static void hear_nothing(void) {
    while (cutter.n) hear(NULL, 1);
    if (cutter.awake) pass_on(BD_CUT_END);
    cutter.awake = 0;
}

static DWORD WINAPI hear_all(void *unused) {
    (void)unused;
    HANDLE turn = CreateEventW(NULL, FALSE, FALSE, NULL), either[] = {deaf, turn};
    DWORD index = 0;
    HANDLE pro = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
    while (turn && WaitForSingleObject(deaf, 0) == WAIT_TIMEOUT) {
        WCHAR id[256];
        IAudioCaptureClient *in = NULL;
        IAudioClient *c = bd_open_sound(turn, 1, id, 256);
        BOOL ok = c && SUCCEEDED(IAudioClient_GetService(c, &BD_IID_CAPTURE, (void **)&in)) && SUCCEEDED(IAudioClient_Start(c));
        // Without a speaker there is nothing to hear. One may be plugged in later.
        if (!ok) WaitForSingleObject(deaf, 1000);
        for (uint32_t looked = bd_clock_us(); ok;) {
            DWORD r = WaitForMultipleObjects(2, either, FALSE, cutter.awake ? 60 : 200);
            if (r == WAIT_OBJECT_0) break;
            if (r == WAIT_TIMEOUT) hear_nothing();
            BYTE *data;
            UINT32 n = 0;
            DWORD flags = 0;
            HRESULT hr;
            while ((hr = IAudioCaptureClient_GetBuffer(in, &data, &n, &flags, NULL, NULL)) == S_OK) {
                hear(flags & AUDCLNT_BUFFERFLAGS_SILENT ? NULL : (const int16_t *)data, n);
                IAudioCaptureClient_ReleaseBuffer(in, n);
            }
            if (FAILED(hr)) break;
            if (bd_clock_us() - looked > 1000000) {
                looked = bd_clock_us();
                if (bd_sound_moved(id)) break;
            }
        }
        if (c) IAudioClient_Stop(c);
        DROP(in);
        DROP(c);
    }
    if (pro) AvRevertMmThreadCharacteristics(pro);
    if (turn) CloseHandle(turn);
    return 0;
}

static void set_hearing(BOOL on) {
    if (on == (hearing != NULL)) return;
    if (on) {
        deaf = CreateEventW(NULL, TRUE, FALSE, NULL);
        hearing = deaf ? CreateThread(NULL, 0, hear_all, NULL, 0, NULL) : NULL;
        return;
    }
    SetEvent(deaf);
    WaitForSingleObject(hearing, INFINITE);
    CloseHandle(hearing);
    CloseHandle(deaf);
    hearing = deaf = NULL;
    end_sound();
}

// ---------------------------------------------------------------- pointer shape

#define POINTER_MAX 256

// Draws `c` on black or on white, as BGRA.
static BOOL draw_pointer(HCURSOR c, uint32_t w, uint32_t h, uint32_t ground, uint32_t *to) {
    BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = (LONG)w, .biHeight = -(LONG)h, .biPlanes = 1, .biBitCount = 32}};
    void *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP map = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    BOOL ok = FALSE;
    if (map && bits) {
        HGDIOBJ was = SelectObject(dc, map);
        for (uint32_t i = 0; i < w * h; i++) ((uint32_t *)bits)[i] = ground;
        ok = DrawIconEx(dc, 0, 0, c, (int)w, (int)h, 0, NULL, DI_NORMAL);
        GdiFlush();
        memcpy(to, bits, (size_t)w * h * 4);
        SelectObject(dc, was);
    }
    if (map) DeleteObject(map);
    if (dc) DeleteDC(dc);
    return ok;
}

typedef struct {
    HCURSOR of;
    uint32_t w, h, hot_x, hot_y;
    uint8_t rgba[POINTER_MAX * POINTER_MAX * 4]; // premultiplied
} Shape;

// What a pointer looks like. NULL: there is no telling.
static const Shape *shape_of(HCURSOR c) {
    static Shape s;
    static uint32_t dark[POINTER_MAX * POINTER_MAX], light[POINTER_MAX * POINTER_MAX];
    if (c == s.of) return &s;
    ICONINFO info;
    BITMAP map = {0};
    if (!GetIconInfo(c, &info)) return NULL;
    GetObjectW(info.hbmColor ? info.hbmColor : info.hbmMask, sizeof map, &map);
    // Without colours the mask holds two pictures, one above the other.
    uint32_t w = (uint32_t)map.bmWidth, h = (uint32_t)(info.hbmColor ? map.bmHeight : map.bmHeight / 2);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    if (!w || !h || w > POINTER_MAX || h > POINTER_MAX) return NULL;
    if (!draw_pointer(c, w, h, 0, dark) || !draw_pointer(c, w, h, 0xFFFFFF, light)) return NULL;
    // What differs between the two grounds is how much shines through.
    enum { CLEAR, INVERTS = 1 };
    for (uint32_t i = 0; i < w * h; i++) {
        int d = (int)(dark[i] >> 8 & 255), l = (int)(light[i] >> 8 & 255);
        uint8_t *px = s.rgba + i * 4;
        // Pixels that invert what is under them turn black, with a white edge around them.
        BOOL inverts = l < d;
        px[0] = inverts ? 0 : (uint8_t)(dark[i] >> 16), px[1] = inverts ? 0 : (uint8_t)d, px[2] = inverts ? 0 : (uint8_t)dark[i];
        px[3] = inverts ? 255 : (uint8_t)(255 - (l - d));
        light[i] = inverts ? INVERTS : CLEAR;
    }
    for (uint32_t i = 0; i < w * h; i++) {
        uint32_t x = i % w, y = i / w;
        if (light[i] == INVERTS || s.rgba[i * 4 + 3]) continue;
        if ((x && light[i - 1]) || (x + 1 < w && light[i + 1]) || (y && light[i - w]) || (y + 1 < h && light[i + w])) memset(s.rgba + i * 4, 255, 4);
    }
    s.of = c, s.w = w, s.h = h, s.hot_x = info.xHotspot, s.hot_y = info.yHotspot;
    return &s;
}

static uint64_t pointer_hash;

static void tell_pointer(BdEvent e, const void *rgba, uint32_t len) {
    if (bd_helping) bd_helper_tell(e, rgba, len);
    else bd_push(out, e, rgba, len);
}

// Without a mouse Windows keeps no pointer, so there is no shape to send. With Mouse Keys on it does. Turns
// them on for as long as a visitor uses the mouse, and then back to how they were. Nothing is saved, so
// signing out undoes it too.
static void keep_pointer(BOOL on) {
    static MOUSEKEYS before;
    static BOOL changed;
    if (on == changed) return;
    if (!on) {
        changed = FALSE;
        SystemParametersInfoW(SPI_SETMOUSEKEYS, sizeof before, &before, 0);
        return;
    }
    if (GetSystemMetrics(SM_MOUSEPRESENT)) return;
    before = (MOUSEKEYS){.cbSize = sizeof before};
    if (!SystemParametersInfoW(SPI_GETMOUSEKEYS, sizeof before, &before, 0) || before.dwFlags & MKF_MOUSEKEYSON) return;
    MOUSEKEYS next = before;
    next.dwFlags |= MKF_AVAILABLE | MKF_MOUSEKEYSON;
    next.dwFlags &= ~(DWORD)MKF_REPLACENUMBERS; // with Num Lock on, the number pad still types numbers
    changed = SystemParametersInfoW(SPI_SETMOUSEKEYS, sizeof next, &next, 0);
}

static void send_pointer(void) {
    CURSORINFO now = {.cbSize = sizeof now};
    if (!GetCursorInfo(&now)) return;
    // Mouse Keys may be of no help, or not yet. The visitor has a mouse, so an arrow is better than nothing.
    if (!now.flags && !GetSystemMetrics(SM_MOUSEPRESENT)) now.flags = CURSOR_SHOWING, now.hCursor = LoadCursorW(NULL, IDC_ARROW);
    static HCURSOR last;
    if (!(now.flags & CURSOR_SHOWING) || !now.hCursor) {
        // Pen and touch put it away too, but the visitor still has a mouse.
        if (now.flags & CURSOR_SUPPRESSED || pointer_hash == 1) return;
        pointer_hash = 1, last = NULL;
        tell_pointer((BdEvent){.kind = BD_CURSOR}, NULL, 0);
        return;
    }
    if (now.hCursor == last && pointer_hash > 1) return;
    const Shape *s = shape_of(now.hCursor);
    if (!s) return;
    last = now.hCursor;
    uint64_t hash = 1469598103934665603ull ^ ((uint64_t)s->w << 32 | s->h);
    for (uint32_t i = 0; i < s->w * s->h * 4; i++) hash = (hash ^ s->rgba[i]) * 1099511628211ull;
    if (hash == pointer_hash) return;
    pointer_hash = hash;
    // Pointers come as large as the system's scale makes them.
    uint32_t scale = (GetDpiForSystem() + 48) / 96;
    BdEvent ev = {.kind = BD_CURSOR, .a = s->w << 16 | s->h, .b = s->hot_x << 16 | s->hot_y, .c = scale ? scale : 1};
    tell_pointer(ev, s->rgba, s->w * s->h * 4);
}

// ---------------------------------------------------------------- graphics capture

// The other way to copy a display. Without a monitor Windows still draws the desktop but shows it to
// nobody, and then Desktop Duplication, which copies what is shown, never has a picture. This takes
// it from where it is drawn. The headers differ between toolchains, hence these tables.
#define UNKNOWN(T) HRESULT (STDMETHODCALLTYPE *QueryInterface)(T *, REFIID, void **); ULONG (STDMETHODCALLTYPE *AddRef)(T *); ULONG (STDMETHODCALLTYPE *Release)(T *)
#define INSPECTABLE(T) UNKNOWN(T); void *about[3]
typedef struct { INT32 w, h; } Extent;
typedef struct Items Items;     // IGraphicsCaptureItemInterop
typedef struct Pools Pools;     // IDirect3D11CaptureFramePoolStatics2
typedef struct Pool Pool;       // IDirect3D11CaptureFramePool
typedef struct Taken Taken;     // IDirect3D11CaptureFrame
typedef struct Session Session; // IGraphicsCaptureSession
typedef struct Switch Switch;   // IGraphicsCaptureSession2 and 3: one yes or no each
typedef struct Pace Pace;       // IGraphicsCaptureSession5
typedef struct Texture Texture; // IDirect3DDxgiInterfaceAccess
typedef struct Closable Closable;
struct Items { const struct { UNKNOWN(Items); void *window; HRESULT (STDMETHODCALLTYPE *CreateForMonitor)(Items *, HMONITOR, REFIID, void **); } *lpVtbl; };
struct Pools { const struct { INSPECTABLE(Pools); HRESULT (STDMETHODCALLTYPE *CreateFreeThreaded)(Pools *, IUnknown *device, INT32 format, INT32 count, Extent, Pool **); } *lpVtbl; };
struct Pool { const struct { INSPECTABLE(Pool); void *Recreate; HRESULT (STDMETHODCALLTYPE *TryGetNextFrame)(Pool *, Taken **); void *arrived[2]; HRESULT (STDMETHODCALLTYPE *CreateCaptureSession)(Pool *, IUnknown *item, Session **); } *lpVtbl; };
struct Taken { const struct { INSPECTABLE(Taken); HRESULT (STDMETHODCALLTYPE *Surface)(Taken *, IUnknown **); HRESULT (STDMETHODCALLTYPE *Time)(Taken *, INT64 *); HRESULT (STDMETHODCALLTYPE *Size)(Taken *, Extent *); } *lpVtbl; };
struct Session { const struct { INSPECTABLE(Session); HRESULT (STDMETHODCALLTYPE *StartCapture)(Session *); } *lpVtbl; };
struct Switch { const struct { INSPECTABLE(Switch); void *get; HRESULT (STDMETHODCALLTYPE *put)(Switch *, BYTE); } *lpVtbl; };
struct Pace { const struct { INSPECTABLE(Pace); void *get; HRESULT (STDMETHODCALLTYPE *put)(Pace *, INT64); } *lpVtbl; };
struct Texture { const struct { UNKNOWN(Texture); HRESULT (STDMETHODCALLTYPE *GetInterface)(Texture *, REFIID, void **); } *lpVtbl; };
struct Closable { const struct { INSPECTABLE(Closable); HRESULT (STDMETHODCALLTYPE *Close)(Closable *); } *lpVtbl; };
static const GUID IID_ITEMS = {0x3628E81B, 0x3CAC, 0x4C60, {0xB7, 0xF4, 0x23, 0xCE, 0x0E, 0x0C, 0x33, 0x56}};
static const GUID IID_ITEM = {0x79C3F95B, 0x31F7, 0x4EC2, {0xA4, 0x64, 0x63, 0x2E, 0xF5, 0xD3, 0x07, 0x60}};
static const GUID IID_POOLS = {0x589B103F, 0x6BBC, 0x5DF5, {0xA9, 0x91, 0x02, 0xE2, 0x8B, 0x3B, 0x66, 0xD5}};
static const GUID IID_POINTER = {0x2C39AE40, 0x7D2E, 0x5044, {0x80, 0x4E, 0x8B, 0x67, 0x99, 0xD4, 0xCF, 0x9E}};
static const GUID IID_BORDER = {0xF2CDD966, 0x22AE, 0x5EA1, {0x95, 0x96, 0x3A, 0x28, 0x93, 0x44, 0xC3, 0xBE}};
static const GUID IID_PACE = {0x67C0EA62, 0x1F85, 0x5061, {0x92, 0x5A, 0x23, 0x9B, 0xE0, 0xAC, 0x09, 0xCB}};
static const GUID IID_TEXTURE = {0xA9B3D012, 0x3DF2, 0x4EE3, {0xB8, 0xD1, 0x86, 0x95, 0xF4, 0x57, 0xD3, 0xC1}};
static const GUID IID_CLOSABLE = {0x30D5A829, 0x7FA4, 0x4026, {0x83, 0xBB, 0xD7, 0x5B, 0xAE, 0x4E, 0xA9, 0x9E}};
STDAPI CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice *on, IUnknown **device);

typedef struct {
    HMONITOR monitor; // none: not in use
    Pool *pool;
    Session *session;
    Switch *pointer;
    uint32_t w, h;
} Grab;

static void close_part(void *part) {
    Closable *c = NULL;
    if (!part || FAILED(IUnknown_QueryInterface((IUnknown *)part, &IID_CLOSABLE, (void **)&c))) return;
    c->lpVtbl->Close(c);
    c->lpVtbl->Release(c);
}

static void close_grab(Grab *g) {
    close_part(g->session);
    close_part(g->pool);
    DROP(g->pointer);
    DROP(g->session);
    DROP(g->pool);
    *g = (Grab){0};
}

static void *factory(const WCHAR *name, const GUID *iid) {
    HSTRING_HEADER head;
    HSTRING text = NULL;
    void *f = NULL;
    if (FAILED(WindowsCreateStringReference(name, (UINT32)wcslen(name), &head, &text)) || FAILED(RoGetActivationFactory(text, iid, &f))) return NULL;
    return f;
}

static BOOL open_grab(Grab *g, BdGpu *gpu, RECT at, BOOL pointer) {
    Items *items = factory(L"Windows.Graphics.Capture.GraphicsCaptureItem", &IID_ITEMS);
    Pools *pools = factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", &IID_POOLS);
    IUnknown *item = NULL, *device = NULL;
    IDXGIDevice *on = NULL;
    Switch *border = NULL;
    Pace *pace = NULL;
    *g = (Grab){.monitor = MonitorFromRect(&at, MONITOR_DEFAULTTONULL), .w = (uint32_t)(at.right - at.left), .h = (uint32_t)(at.bottom - at.top)};
    BOOL ok = g->monitor && items && pools
        && SUCCEEDED(items->lpVtbl->CreateForMonitor(items, g->monitor, &IID_ITEM, (void **)&item))
        && SUCCEEDED(ID3D11Device_QueryInterface(gpu->device, &IID_IDXGIDevice, (void **)&on))
        && SUCCEEDED(CreateDirect3D11DeviceFromDXGIDevice(on, &device))
        && SUCCEEDED(pools->lpVtbl->CreateFreeThreaded(pools, device, DXGI_FORMAT_B8G8R8A8_UNORM, 2, (Extent){(INT32)g->w, (INT32)g->h}, &g->pool))
        && SUCCEEDED(g->pool->lpVtbl->CreateCaptureSession(g->pool, item, &g->session));
    if (ok) {
        // Older systems lack some of these: they draw a yellow frame, or stop at 60 pictures a second.
        if (SUCCEEDED(g->session->lpVtbl->QueryInterface(g->session, &IID_POINTER, (void **)&g->pointer))) g->pointer->lpVtbl->put(g->pointer, pointer != 0);
        if (SUCCEEDED(g->session->lpVtbl->QueryInterface(g->session, &IID_BORDER, (void **)&border))) border->lpVtbl->put(border, FALSE);
        if (SUCCEEDED(g->session->lpVtbl->QueryInterface(g->session, &IID_PACE, (void **)&pace))) pace->lpVtbl->put(pace, 10000);
        ok = SUCCEEDED(g->session->lpVtbl->StartCapture(g->session));
    }
    DROP(pace);
    DROP(border);
    DROP(device);
    DROP(on);
    DROP(item);
    DROP(pools);
    DROP(items);
    if (!ok) close_grab(g);
    return ok;
}

// The display went, or has another size by now.
static BOOL grab_moved(const Grab *g) {
    MONITORINFO now = {.cbSize = sizeof now};
    return !GetMonitorInfoW(g->monitor, &now) || (uint32_t)(now.rcMonitor.right - now.rcMonitor.left) != g->w || (uint32_t)(now.rcMonitor.bottom - now.rcMonitor.top) != g->h;
}

// The newest picture since the last call, or NULL. Its texture is good until it is released.
static Taken *take_grab(Grab *g) {
    Taken *t = NULL, *next = NULL;
    while (SUCCEEDED(g->pool->lpVtbl->TryGetNextFrame(g->pool, &next)) && next) {
        DROP(t);
        t = next, next = NULL;
    }
    return t;
}

static ID3D11Texture2D *texture_of(Taken *t) {
    IUnknown *surface = NULL;
    Texture *inside = NULL;
    ID3D11Texture2D *picture = NULL;
    if (FAILED(t->lpVtbl->Surface(t, &surface)) || FAILED(IUnknown_QueryInterface(surface, &IID_TEXTURE, (void **)&inside)) || FAILED(inside->lpVtbl->GetInterface(inside, &IID_ID3D11Texture2D, (void **)&picture))) picture = NULL;
    DROP(inside);
    DROP(surface);
    return picture;
}

// ---------------------------------------------------------------- capture

static void aim(RECT at);

typedef struct {
    BdGpu gpu;
    IDXGIOutput1 *output;
    IDXGIOutputDuplication *copy;
    BOOL seen;                    // it has had a picture
    uint32_t since;               // when it was opened
    Grab grab;                    // instead of `copy`, if that has none
    BOOL by_hand;                 // the same for the helper: see look_by_hand
    BOOL away;                    // the screen is on another desktop, which only the helper sees
    ID3D11Texture2D *canvas;      // shared between the helper and the one it helps
    IDXGIKeyedMutex *brush;       // whoever has it may touch `canvas`
    DXGI_MODE_ROTATION turn;
    uint32_t mode_w, mode_h;
    BOOL hdr;                     // whoever looks can show HDR, so `clean` keeps it
    BOOL deep;                    // `copy` has HDR pictures
    BdPaint paint;
    float white;                  // of ordinary windows in those, in nits
    uint32_t white_at;            // when to ask again
    WCHAR name[CCHDEVICENAME];
    uint32_t key;                 // of the display, as in BdDisplay
    uint32_t shows;               // of the one in `clean`. The helper says so itself
    ID3D11Texture2D *clean;       // the last picture, as the panel has it: a turned display's lies on its side
    ID3D11Texture2D *drawn;       // the same with the pointer on it
    RECT at;
    uint32_t w, h, hz;            // of `clean`
    uint32_t painted, tick;       // test pictures so far, and when the next is due
} Source;

static void drop_canvas(Source *s) {
    DROP(s->brush);
    DROP(s->canvas);
}

static void close_source(Source *s) {
    drop_canvas(s);
    close_grab(&s->grab);
    DROP(s->copy);
    DROP(s->output);
    DROP(s->clean);
    DROP(s->drawn);
    bd_close_paint(&s->paint);
    bd_close_gpu(&s->gpu);
    *s = (Source){0};
}

// A display that is on has its first picture at once.
#define PATIENCE 250000

static BOOL duplicate(Source *s) {
    // An HDR display comes as it is only if one says that one can take it.
    static const DXGI_FORMAT TAKES[] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM};
    close_grab(&s->grab);
    DROP(s->copy);
    IDXGIOutput5 *more = NULL;
    HRESULT hr = IDXGIOutput1_QueryInterface(s->output, &IID_IDXGIOutput5, (void **)&more);
    if (SUCCEEDED(hr)) hr = IDXGIOutput5_DuplicateOutput1(more, (IUnknown *)s->gpu.device, 0, ARRAYSIZE(TAKES), TAKES, &s->copy);
    DROP(more);
    if (FAILED(hr)) hr = IDXGIOutput1_DuplicateOutput(s->output, (IUnknown *)s->gpu.device, &s->copy);
    if (FAILED(hr)) {
        s->copy = NULL;
        return FALSE;
    }
    // It may well have pictures now, even if the last one had none.
    s->seen = s->by_hand = FALSE, s->since = bd_clock_us();
    DXGI_OUTDUPL_DESC d;
    IDXGIOutputDuplication_GetDesc(s->copy, &d);
    s->turn = d.Rotation, s->mode_w = d.ModeDesc.Width, s->mode_h = d.ModeDesc.Height, s->deep = d.ModeDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    return TRUE;
}

// Prompts for an administrator, the lock screen and the like have a desktop of their own.
static BOOL is_elsewhere(void) {
    WCHAR name[64] = {0};
    HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!d) return TRUE;
    // In the background, before anyone has signed in, this program may open that one too.
    GetUserObjectInformationW(d, UOI_NAME, name, sizeof name - sizeof *name, NULL);
    CloseDesktop(d);
    return !_wcsicmp(name, L"Winlogon");
}

// How much Windows trusts a program.
static DWORD rank_of(DWORD process) {
    union { TOKEN_MANDATORY_LABEL label; BYTE room[64]; } l;
    DWORD n = 0, rank = MAXDWORD; // of one that may not even be asked
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process), t = NULL;
    if (!p && GetLastError() == ERROR_INVALID_PARAMETER) return 0; // it has just ended
    if (p && OpenProcessToken(p, TOKEN_QUERY, &t) && GetTokenInformation(t, TokenIntegrityLevel, &l, sizeof l, &n)) rank = *GetSidSubAuthority(l.label.Label.Sid, (DWORD)(*GetSidSubAuthorityCount(l.label.Label.Sid) - 1));
    if (t) CloseHandle(t);
    if (p) CloseHandle(p);
    return rank;
}

// While a program that runs as administrator is in front, Windows drops the input of all others.
static BOOL is_blocked(void) {
    static HWND last;
    static BOOL blocked;
    HWND front = GetForegroundWindow();
    DWORD process = 0;
    if (front == last) return blocked;
    if (front) GetWindowThreadProcessId(front, &process);
    last = front, blocked = process && rank_of(process) > rank_of(GetCurrentProcessId());
    return blocked;
}

static void go_far(Source *s, const BdCapture *c) {
    close_grab(&s->grab);
    DROP(s->copy);
    s->away = TRUE, s->seen = FALSE, s->since = bd_clock_us();
    bd_helper_ask((BdEvent){.kind = HELP_LOOK, .a = 1, .b = c->display, .c = c->cursor, .d = s->key});
}

static void come_back(Source *s) {
    if (!s->away) return;
    bd_helper_ask((BdEvent){.kind = HELP_LOOK});
    drop_canvas(s);
    s->away = FALSE;
    pointer_hash = 0;
}

static BOOL make_pictures(Source *s, uint32_t w, uint32_t h, DXGI_FORMAT format) {
    DROP(s->clean);
    DROP(s->drawn);
    s->w = w, s->h = h;
    D3D11_TEXTURE2D_DESC d = {.Width = w, .Height = h, .MipLevels = 1, .ArraySize = 1, .Format = format, .SampleDesc = {.Count = 1}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
    if (FAILED(ID3D11Device_CreateTexture2D(s->gpu.device, &d, NULL, &s->clean))) return FALSE;
    if (format == DXGI_FORMAT_B8G8R8A8_UNORM) d.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
    if (FAILED(ID3D11Device_CreateTexture2D(s->gpu.device, &d, NULL, &s->drawn))) s->drawn = NULL;
    return TRUE;
}

// The display to share. Never another one than was asked for: whoever looks may not be allowed to see it.
static Screen *pick_screen(Screen *all, uint32_t n, const BdCapture *c) {
    BOOL keyed = FALSE;
    // Several displays can be nobody's.
    if (c->display < n && all[c->display].key && all[c->display].key == c->key) return &all[c->display];
    for (uint32_t i = 0; i < n; i++) {
        if (all[i].key && all[i].key == c->key) return &all[i];
        keyed |= all[i].key != BD_DISPLAY_UNKNOWN;
    }
    if (!n || (keyed && c->key && !c->synthetic)) return NULL;
    return &all[c->display < n ? c->display : 0];
}

static BOOL open_source(Source *s, const BdCapture *c) {
    Screen all[SCREENS];
    uint32_t n = find_screens(all);
    Screen *it = pick_screen(all, n, c);
    BOOL ok = (it || c->synthetic) && bd_open_gpu(&s->gpu, it ? (IDXGIAdapter *)it->adapter : NULL);
    s->turn = DXGI_MODE_ROTATION_IDENTITY;
    s->tick = s->white_at = bd_clock_us();
    s->white = 80, s->hdr = !bd_helping && c->codec & BD_HDR;
    if (ok && c->synthetic) {
        s->hz = 1000, s->key = c->key;
        ok = make_pictures(s, c->w, c->h, DXGI_FORMAT_B8G8R8A8_UNORM);
    } else if (ok) {
        s->output = it->output, s->at = it->at, s->hz = it->hz, s->key = it->key;
        memcpy(s->name, it->name, sizeof s->name);
        IDXGIOutput1_AddRef(s->output);
        aim(s->at);
        ok = duplicate(s);
        if (!ok && !bd_helping && is_elsewhere()) go_far(s, c), ok = TRUE;
    }
    s->shows = s->key;
    drop_screens(all, n);
    return ok;
}

// Rows of something like text, moving: dark runs on a light page.
static void paint(Source *s) {
    static uint32_t *page;
    static uint32_t page_w;
    if (page_w != s->w) {
        free(page);
        page = malloc((size_t)s->w * 128 * 4);
        page_w = page ? s->w : 0;
        for (uint32_t l = 0; page && l < 128; l++)
            for (uint32_t x = 0; x < s->w; x++) page[l * s->w + x] = l % 16 < 11 && ((x / 5 * 2654435761u + l % 64 / 3 * 40503u) >> 15) % 5 < 2 ? 0xFF1E1E1E : 0xFFF5F5F5;
    }
    if (!page) return;
    uint32_t from = s->painted++ * 6 % 64;
    for (uint32_t y = 0; y < s->h; y += 64) {
        D3D11_BOX box = {0, y, 0, s->w, y + 64 < s->h ? y + 64 : s->h, 1};
        ID3D11DeviceContext_UpdateSubresource(s->gpu.context, (ID3D11Resource *)s->clean, 0, &box, page + (size_t)from * s->w, s->w * 4, 0);
    }
}

typedef enum { NOTHING, FRESH, MOVED, LOST } News;

static BOOL keep(Source *s, ID3D11Texture2D *t) {
    D3D11_TEXTURE2D_DESC d, have = {0};
    ID3D11Texture2D_GetDesc(t, &d);
    if (s->clean) ID3D11Texture2D_GetDesc(s->clean, &have);
    BOOL deep = d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    DXGI_FORMAT format = deep && s->hdr ? d.Format : DXGI_FORMAT_B8G8R8A8_UNORM;
    if ((have.Width != d.Width || have.Height != d.Height || have.Format != format) && !make_pictures(s, d.Width, d.Height, format)) return FALSE;
    s->shows = s->key;
    // The owner can make white brighter at any time.
    if (deep && !until(s->white_at)) s->white = bd_white(s->name), s->white_at = bd_clock_us() + 1000000;
    if (deep && !s->hdr) return bd_to_sdr(&s->gpu, &s->paint, t, s->white, s->clean);
    ID3D11DeviceContext_CopyResource(s->gpu.context, (ID3D11Resource *)s->clean, (ID3D11Resource *)t);
    return TRUE;
}

static News look_at_test(Source *s, const BdCapture *c, DWORD ms, uint32_t *ts) {
    DWORD left = until(s->tick);
    if (left > ms) {
        WaitForSingleObject(wake, ms);
        return NOTHING;
    }
    if (left) Sleep(left);
    s->tick += 1000000 / c->fps;
    if ((int32_t)(bd_clock_us() - s->tick) > 100000) s->tick = bd_clock_us();
    paint(s);
    *ts = bd_clock_us();
    return FRESH;
}

// When a picture was made. Windows may name the moment it is meant for, a little ahead.
static uint32_t made_at(uint32_t at) { return until(at) ? bd_clock_us() : at; }

static News look_at_grab(Source *s, DWORD ms, uint32_t *ts) {
    Taken *t = take_grab(&s->grab);
    if (!t) {
        if (grab_moved(&s->grab)) return LOST;
        if (ms) WaitForSingleObject(wake, 2);
        return NOTHING;
    }
    Extent size = {0};
    INT64 time = 0;
    News news = LOST;
    t->lpVtbl->Size(t, &size);
    t->lpVtbl->Time(t, &time);
    if ((uint32_t)size.w == s->grab.w && (uint32_t)size.h == s->grab.h) {
        ID3D11Texture2D *picture = texture_of(t);
        news = NOTHING;
        // The time is the performance counter's, in tenths of microseconds.
        if (picture && keep(s, picture)) *ts = made_at((uint32_t)(uint64_t)(time / 10)), news = FRESH;
        DROP(picture);
    }
    DROP(t);
    return news;
}

// The newest picture from the helper.
static News look_far(Source *s, DWORD ms, uint32_t *ts) {
    BdHelped p;
    if (!bd_helper_picture(&p)) {
        if (ms) WaitForSingleObject(wake, ms);
        return NOTHING;
    }
    if (p.canvas) {
        ID3D11Device1 *device = NULL;
        drop_canvas(s);
        if (SUCCEEDED(ID3D11Device_QueryInterface(s->gpu.device, &IID_ID3D11Device1, (void **)&device)) && SUCCEEDED(ID3D11Device1_OpenSharedResource1(device, p.canvas, &IID_ID3D11Texture2D, (void **)&s->canvas))) {
            if (FAILED(ID3D11Texture2D_QueryInterface(s->canvas, &IID_IDXGIKeyedMutex, (void **)&s->brush))) DROP(s->canvas);
        }
        DROP(device);
        CloseHandle(p.canvas);
        s->turn = (DXGI_MODE_ROTATION)p.turn;
    }
    if (!s->canvas || IDXGIKeyedMutex_AcquireSync(s->brush, 0, 100) != S_OK) return NOTHING;
    BOOL ok = keep(s, s->canvas);
    IDXGIKeyedMutex_ReleaseSync(s->brush, 0);
    if (ok) s->shows = p.key;
    if (!ok) return NOTHING;
    s->seen = TRUE;
    *ts = made_at(p.ts);
    return FRESH;
}

// What the helper does without a monitor, when nothing else can copy its desktop. It is slow.
static News look_by_hand(Source *s, DWORD ms, uint32_t *ts) {
    if (until(s->tick)) {
        WaitForSingleObject(wake, until(s->tick) < ms ? until(s->tick) : ms);
        return NOTHING;
    }
    s->tick = bd_clock_us() + 66000;
    int w = s->at.right - s->at.left, h = s->at.bottom - s->at.top;
    if (!(s->drawn && s->w == (uint32_t)w && s->h == (uint32_t)h) && !make_pictures(s, (uint32_t)w, (uint32_t)h, DXGI_FORMAT_B8G8R8A8_UNORM)) return LOST;
    IDXGISurface1 *flat = NULL;
    HDC to = NULL, from = GetDC(NULL);
    BOOL ok = FALSE;
    if (from && s->drawn && SUCCEEDED(ID3D11Texture2D_QueryInterface(s->drawn, &IID_IDXGISurface1, (void **)&flat)) && SUCCEEDED(IDXGISurface1_GetDC(flat, TRUE, &to))) {
        ok = BitBlt(to, 0, 0, w, h, from, s->at.left, s->at.top, SRCCOPY | CAPTUREBLT);
        IDXGISurface1_ReleaseDC(flat, NULL);
    }
    DROP(flat);
    if (from) ReleaseDC(NULL, from);
    if (!ok) return NOTHING;
    ID3D11DeviceContext_CopyResource(s->gpu.context, (ID3D11Resource *)s->clean, (ID3D11Resource *)s->drawn);
    *ts = bd_clock_us();
    return FRESH;
}

// Waits up to `ms` for the display to change, and copies it.
static News look(Source *s, const BdCapture *c, DWORD ms, uint32_t *ts) {
    if (c->synthetic) return look_at_test(s, c, ms, ts);
    if (s->away) return look_far(s, ms, ts);
    if (!s->grab.pool && !s->by_hand && !s->seen && bd_clock_us() - s->since > PATIENCE) {
        s->since = bd_clock_us();
        BOOL grabs = !bd_helping && open_grab(&s->grab, &s->gpu, s->at, c->cursor);
        // Windows does not let itself grab, only the people who use it.
        if (!grabs && (bd_helping || bd_is_system())) s->by_hand = TRUE, s->tick = s->since;
        if (grabs || s->by_hand) {
            DROP(s->copy);
            s->turn = DXGI_MODE_ROTATION_IDENTITY;
        }
    }
    if (s->by_hand) return look_by_hand(s, ms, ts);
    if (s->grab.pool) return look_at_grab(s, ms, ts);
    IDXGIResource *r = NULL;
    DXGI_OUTDUPL_FRAME_INFO info = {0};
    HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(s->copy, ms, &info, &r);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return NOTHING;
    if (FAILED(hr)) return LOST;
    News news = info.LastMouseUpdateTime.QuadPart ? MOVED : NOTHING;
    if (info.LastPresentTime.QuadPart) {
        ID3D11Texture2D *t = NULL;
        if (SUCCEEDED(IDXGIResource_QueryInterface(r, &IID_ID3D11Texture2D, (void **)&t))) {
            if (keep(s, t)) *ts = made_at(bd_us(info.LastPresentTime.QuadPart)), news = FRESH, s->seen = TRUE;
            ID3D11Texture2D_Release(t);
        }
    }
    IDXGIResource_Release(r);
    IDXGIOutputDuplication_ReleaseFrame(s->copy);
    return news;
}

// The picture to send: with the pointer on it for visitors who only watch.
static ID3D11Texture2D *dress(Source *s, const BdCapture *c) {
    CURSORINFO now = {.cbSize = sizeof now};
    if (!c->cursor || c->synthetic || !s->drawn || s->away || s->grab.pool || s->turn > DXGI_MODE_ROTATION_IDENTITY || !GetCursorInfo(&now) || !(now.flags & CURSOR_SHOWING)) return s->clean;
    ICONINFO shape;
    IDXGISurface1 *flat = NULL;
    HDC dc = NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(s->drawn, &d);
    ID3D11DeviceContext_CopyResource(s->gpu.context, (ID3D11Resource *)s->drawn, (ID3D11Resource *)s->clean);
    if (d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        // Windows itself does not draw on these.
        const Shape *it = shape_of(now.hCursor);
        return it && bd_stamp(&s->gpu, &s->paint, it->rgba, it->w, it->h, now.ptScreenPos.x - s->at.left - (int)it->hot_x, now.ptScreenPos.y - s->at.top - (int)it->hot_y, s->white, s->drawn) ? s->drawn : s->clean;
    }
    if (!GetIconInfo(now.hCursor, &shape)) return s->clean;
    if (SUCCEEDED(ID3D11Texture2D_QueryInterface(s->drawn, &IID_IDXGISurface1, (void **)&flat)) && SUCCEEDED(IDXGISurface1_GetDC(flat, FALSE, &dc))) {
        DrawIconEx(dc, now.ptScreenPos.x - s->at.left - (int)shape.xHotspot, now.ptScreenPos.y - s->at.top - (int)shape.yHotspot, now.hCursor, 0, 0, 0, NULL, DI_NORMAL);
        IDXGISurface1_ReleaseDC(flat, NULL);
    }
    DROP(flat);
    if (shape.hbmColor) DeleteObject(shape.hbmColor);
    if (shape.hbmMask) DeleteObject(shape.hbmMask);
    return s->drawn;
}

static SRWLOCK orders = SRWLOCK_INIT; // guards these four
static BdCapture want;
static BOOL key_wanted, ending;
static volatile LONG synthetic; // measuring must not touch the real machine

static SRWLOCK starting = SRWLOCK_INIT; // held to start and stop the thread
static HANDLE worker;

// A sleeping screen has no picture. Only input wakes it.
static void wake_screen(void) {
    if (bd_helper_ask((BdEvent){.kind = HELP_WAKE})) return;
    INPUT i[2] = {{.type = INPUT_MOUSE, .mi = {.dx = 1, .dwFlags = MOUSEEVENTF_MOVE}}, {.type = INPUT_MOUSE, .mi = {.dx = -1, .dwFlags = MOUSEEVENTF_MOVE}}};
    SendInput(2, i, sizeof i[0]);
}

// The display switched modes or went to another desktop, or something took it for a moment. Often it is
// back at once.
static BOOL regain(Source *s, const BdCapture *c) {
    uint32_t w = s->mode_w, h = s->mode_h;
    DXGI_MODE_ROTATION turn = s->turn;
    BOOL deep = s->deep;
    for (int i = 0; i < 20; i++) {
        AcquireSRWLockShared(&orders);
        BOOL end = ending;
        ReleaseSRWLockShared(&orders);
        if (end) return FALSE;
        if (is_elsewhere()) {
            go_far(s, c);
            return TRUE;
        }
        // A visit that began on another desktop has not seen this one, and starts over.
        if (duplicate(s)) return s->turn == turn && s->mode_w == w && s->mode_h == h && s->deep == deep;
        Sleep(50);
    }
    return FALSE;
}

static DWORD WINAPI capture(void *unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    timeBeginPeriod(1);
    Source s = {0};
    Encoder *e = NULL;
    BdCapture c = {0};
    BOOL key = FALSE, fresh = FALSE, open = FALSE, ok = TRUE;
    uint32_t ts = 0, due = 0, sharpen_at = 0, pointer_at = bd_clock_us(); // the clock wraps, so 0 may be far ahead
    int sharpen = 0, told = -1, why = 0; // the last two: BD_AWAY, as the visitor knows it and as it is
    uint32_t why_at = 0;
    while (ok) {
        AcquireSRWLockExclusive(&orders);
        BdCapture next = want;
        BOOL end = ending, asked = key_wanted, again_from_now = FALSE;
        key_wanted = FALSE;
        ReleaseSRWLockExclusive(&orders);
        if (end) break;
        if (!open || next.display != c.display || next.key != c.key || next.synthetic != c.synthetic || !(next.codec & BD_HDR) != !(c.codec & BD_HDR) || (next.synthetic && (next.w != c.w || next.h != c.h))) {
            close_encoder(&e);
            close_source(&s);
            // Nothing is left of the last picture, so none can be sent again.
            ts = 0, fresh = FALSE, sharpen = 0;
            if (!next.synthetic) {
                SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
                wake_screen();
            }
            ok = open = open_source(&s, &next);
            if (!ok) break;
            due = bd_clock_us();
        }
        // What it still has inside belongs to the display it was opened for.
        if (e && e->key != s.shows) close_encoder(&e);
        // An encoder of a chip spends its bits per frame, so it has to know roughly how many there will be.
        if (e && ((next.codec & ~(uint32_t)BD_SOFT) != e->codec || !(next.codec & BD_SOFT) != !e->soft || next.w != e->w || next.h != e->h || (!e->soft && (next.fps > e->fps || (next.fps >= 10 && next.fps * 2 < e->fps))))) close_encoder(&e);
        if (e && e->soft) bd_spend_rate(&e->spend, next.kbps, next.fps);
        else if (e && (next.kbps != c.kbps || next.fps != c.fps)) turn_knob(e, &KNOB_RATE, VT_UI4, bits(e, &next));
        if (s.grab.pointer && next.cursor != c.cursor) s.grab.pointer->lpVtbl->put(s.grab.pointer, next.cursor != 0);
        if (s.away && next.cursor != c.cursor) go_far(&s, &next);
        c = next;
        if (!e) {
            ok = (e = open_encoder(&s.gpu, &c, FALSE)) != NULL;
            if (!ok) break;
            e->key = s.shows;
            key = again_from_now = TRUE;
            // Copying the screen takes next to nothing. Encoding must not come before what the people here do.
            SetThreadPriority(GetCurrentThread(), e->soft ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_HIGHEST);
        }
        if (asked) {
            // On a still screen no new frame is coming, so send the last one again.
            key = again_from_now = TRUE, due = bd_clock_us();
            pointer_hash = 0;
        }
        // It is on its way since now, however long ago it first appeared. One that has yet to go out keeps its time.
        if (again_from_now && ts && !fresh) ts = bd_clock_us(), fresh = TRUE;
        set_hearing(c.audio && !c.synthetic);
        if (!c.synthetic && !until(pointer_at)) {
            pointer_at = bd_clock_us() + 33000;
            // Someone who only looks has no use for the shape.
            keep_pointer(!c.cursor);
            BOOL moved = is_elsewhere() != s.away;
            if (!moved && !s.away) send_pointer();
            // The visitor should know why nothing happens. The helper may take a moment to come, though.
            int now = s.away ? !s.seen : !c.cursor && !bd_helper_here() && is_blocked() ? 2 : 0;
            if (now != why) why = now, why_at = bd_clock_us();
            if (why != told && (!why || bd_clock_us() - why_at > 2000000)) told = why, bd_push(out, (BdEvent){.kind = BD_AWAY, .a = (uint32_t)told}, NULL, 0);
            if (moved) {
                come_back(&s);
                ok = regain(&s, &c);
                if (ok) continue;
                bd_push(out, (BdEvent){.kind = BD_DISPLAYS}, NULL, 0);
                break;
            }
        }
        // Until the next frame is due the display may change as often as it likes: the last state counts.
        DWORD wait = until(due);
        if (wait) {
            WaitForSingleObject(wake, wait < 16 ? wait : 16);
            continue;
        }
        News news = look(&s, &c, fresh ? 0 : 16, &ts);
        if (news == LOST) {
            if (regain(&s, &c)) continue;
            bd_push(out, (BdEvent){.kind = BD_DISPLAYS}, NULL, 0);
            ok = FALSE;
            break;
        }
        // The one for this display starts with this picture.
        if (e->key != s.shows) continue;
        uint32_t now = bd_clock_us();
        if (news == MOVED && c.cursor && ts) news = FRESH, ts = now;
        if (news == FRESH) fresh = TRUE, sharpen = 5;
        // Once the picture stops moving, send it again a few times so that it sharpens to full quality.
        BOOL again = !fresh && sharpen > 0 && ts && !until(sharpen_at);
        if (!s.clean || (!fresh && !again)) {
            fresh = FALSE;
            due = now; // or it would lie in the future once the clock has gone half way round
            continue;
        }
        if (again) sharpen--, ts = now;
        Fate f = encode(e, dress(&s, &c), s.white, s.turn, ts, key);
        if (f == BROKEN) {
            ok = FALSE;
            break;
        }
        if (f == BEHIND) {
            if (again) sharpen++;
            WaitForSingleObject(wake, 2);
            continue;
        }
        key = fresh = FALSE;
        sharpen_at = now + 60000;
        // A display that is no faster than we may send needs no holding back.
        if (c.fps + 1 < s.hz && !c.synthetic) {
            uint32_t period = 1000000 / c.fps;
            due = (int32_t)(now - due) > (int32_t)period ? now + period : due + period;
        } else due = now;
        // The processor also has others to serve. It rests as long as it worked, so on a slow one fewer pictures come,
        // and none of them has to wait.
        if (e->soft && until(bd_clock_us() + e->took) > until(due)) due = bd_clock_us() + e->took;
        if (c.audio && c.synthetic && s.painted % 2) {
            int16_t pcm[BD_BLOCK * 2];
            // Not silence, which would not be sent, but nothing anyone could hear.
            for (int i = 0; i < BD_BLOCK * 2; i++) pcm[i] = 1;
            bd_push(&bd_queues[BD_SOUND], (BdEvent){.kind = BD_AUDIO}, pcm, sizeof pcm);
        }
    }
    set_hearing(FALSE);
    keep_pointer(FALSE);
    close_encoder(&e);
    come_back(&s);
    close_source(&s);
    SetThreadExecutionState(ES_CONTINUOUS);
    timeEndPeriod(1);
    // Whoever started this ends it, and may start over.
    if (!ok) bd_push(out, (BdEvent){.kind = BD_CAPTURE_LOST}, NULL, 0);
    return 0;
}

void bd_screen_on(void) {
    SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    wake_screen();
}

int32_t bd_capture_start(const BdCapture *c) {
    if (!bd_encoders()) return 0;
    AcquireSRWLockExclusive(&starting);
    AcquireSRWLockExclusive(&orders);
    want = *c;
    if (!want.fps) want.fps = 60;
    ending = FALSE;
    InterlockedExchange(&synthetic, want.synthetic != 0);
    ReleaseSRWLockExclusive(&orders);
    if (!synthetic) bd_helper_want(TRUE), bd_hand_watch(TRUE);
    if (!worker) {
        pointer_hash = 0;
        worker = CreateThread(NULL, 0, capture, NULL, 0, NULL);
        InterlockedExchange(&capturing, worker != NULL);
    } else SetEvent(wake);
    BOOL ok = worker != NULL;
    ReleaseSRWLockExclusive(&starting);
    return ok;
}

void bd_capture_stop(void) {
    AcquireSRWLockExclusive(&starting);
    if (worker) {
        AcquireSRWLockExclusive(&orders);
        ending = TRUE;
        ReleaseSRWLockExclusive(&orders);
        SetEvent(wake);
        WaitForSingleObject(worker, INFINITE);
        CloseHandle(worker);
        worker = NULL;
        InterlockedExchange(&capturing, FALSE);
    }
    ReleaseSRWLockExclusive(&starting);
    bd_input_release(3);
    bd_helper_want(FALSE);
    bd_hand_watch(FALSE);
    bd_queue_clear(out);
    bd_queue_clear(&bd_queues[BD_SOUND]);
    end_sound();
}

int bd_is_shared(void) {
    AcquireSRWLockShared(&starting);
    BOOL on = worker && !synthetic;
    ReleaseSRWLockShared(&starting);
    return on;
}

void bd_key_frame(void) {
    AcquireSRWLockExclusive(&orders);
    key_wanted = TRUE;
    ReleaseSRWLockExclusive(&orders);
    if (wake) SetEvent(wake);
}

// ---------------------------------------------------------------- input

static SRWLOCK input_lock = SRWLOCK_INIT;
static RECT target; // the shared display
static BYTE keys_down[256];
static uint32_t buttons_down;
static int wheel_x, wheel_y; // what is left over, in tenths of a point
static enum { FREE, HERE, THERE } carries; // files hang from the left button, which was pressed from here, or by the helper
static ULONGLONG rests_until; // the pointer stays where they were let go

static void aim(RECT at) {
    AcquireSRWLockExclusive(&input_lock);
    target = at;
    ReleaseSRWLockExclusive(&input_lock);
}

static void press_key(uint32_t hid, BOOL down) {
    for (size_t i = 0; i < BD_KEY_COUNT; i++) {
        uint16_t code = BD_KEYS[i].win;
        if (BD_KEYS[i].hid != hid || code == 0xFF) continue;
        keys_down[hid] = down != 0;
        INPUT in = {.type = INPUT_KEYBOARD, .ki = {.wScan = code & 0xFF, .dwFlags = KEYEVENTF_SCANCODE | (code >> 8 ? KEYEVENTF_EXTENDEDKEY : 0)}};
        // These two share a scan code, and only their names tell them apart.
        if (hid == 0x53) in.ki = (KEYBDINPUT){.wVk = VK_NUMLOCK, .wScan = 0x45, .dwFlags = KEYEVENTF_EXTENDEDKEY};
        if (hid == 0x48) in.ki = (KEYBDINPUT){.wVk = VK_PAUSE, .wScan = 0x45};
        if (!down) in.ki.dwFlags |= KEYEVENTF_KEYUP;
        SendInput(1, &in, sizeof in);
        return;
    }
}

// Programs get the character itself, whatever keyboard there is.
static void type(uint32_t c) {
    WCHAR units[2] = {(WCHAR)c};
    if (c > 0xFFFF) units[0] = (WCHAR)(0xD7C0 + (c >> 10)), units[1] = (WCHAR)(0xDC00 | (c & 0x3FF));
    for (int i = 0; i < (c > 0xFFFF ? 2 : 1); i++) {
        INPUT in[2] = {{.type = INPUT_KEYBOARD, .ki = {.wScan = units[i], .dwFlags = KEYEVENTF_UNICODE}}, {.type = INPUT_KEYBOARD, .ki = {.wScan = units[i], .dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP}}};
        SendInput(2, in, sizeof in[0]);
    }
}

static void press_button(uint32_t b, BOOL down) {
    static const DWORD DOWN[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_XDOWN, MOUSEEVENTF_XDOWN};
    static const DWORD UP[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_XUP, MOUSEEVENTF_XUP};
    if (b > 4 || (!down && !(buttons_down & 1u << b))) return;
    buttons_down = down ? buttons_down | 1u << b : buttons_down & ~(1u << b);
    // Someone who is left-handed may have the buttons swapped here. The visitor means what it shows.
    if (b < 2 && GetSystemMetrics(SM_SWAPBUTTON)) b ^= 1;
    INPUT in = {.type = INPUT_MOUSE, .mi = {.dwFlags = (down ? DOWN : UP)[b], .mouseData = b == 3 ? XBUTTON1 : b == 4 ? XBUTTON2 : 0}};
    SendInput(1, &in, sizeof in);
}

// From 65535ths of the shared display to pixels of the whole desktop.
static POINT place_of(int32_t x, int32_t y) {
    return (POINT){target.left + MulDiv(x, target.right - target.left - 1, 65535), target.top + MulDiv(y, target.bottom - target.top - 1, 65535)};
}

int bd_shared_place(int32_t x, int32_t y, POINT *at, RECT *screen) {
    AcquireSRWLockShared(&input_lock);
    BOOL ok = !synthetic && target.right > target.left;
    *at = place_of(x, y), *screen = target;
    ReleaseSRWLockShared(&input_lock);
    return ok;
}

static BOOL way_to(int px, int py, INPUT *in) {
    int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (w < 2 || h < 2) return FALSE;
    // The middle of the pixel, so that rounding cannot end up next to it.
    *in = (INPUT){.type = INPUT_MOUSE, .mi = {.dx = (LONG)(((int64_t)(px - left) * 2 + 1) * 32768 / w), .dy = (LONG)(((int64_t)(py - top) * 2 + 1) * 32768 / h), .dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK}};
    return TRUE;
}

static void move_to(int px, int py) {
    INPUT in;
    if (way_to(px, py, &in)) SendInput(1, &in, sizeof in);
}

// Presses the left button there, or lets go of it, `there` or where the pointer is. `buttons_down` knows nothing of this,
// so nothing else lets go of it.
static void hang(BOOL on, BOOL there, int px, int py) {
    static BOOL swapped;
    INPUT in[2] = {0};
    if (on) swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    // Both in one go, or the pointer could move on in between, and hit something else.
    int moves = there && way_to(px, py, &in[0]);
    if (on && !moves) return;
    in[moves].type = INPUT_MOUSE, in[moves].mi.dwFlags = swapped ? (on ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP) : on ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    SendInput((UINT)moves + 1, in, sizeof in[0]);
}

static void let_go(uint32_t what) {
    for (uint32_t k = 0; what & 2 && k < 256; k++)
        if (keys_down[k]) press_key(k, FALSE);
    for (uint32_t b = 0; what & 1 && b < 5; b++) press_button(b, FALSE);
}

// With the lock held.
static void act(const BdEvent *e) {
    DPI_AWARENESS_CONTEXT was = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (e->kind == BD_KEY) press_key(e->a & 0xFF, e->b != 0);
    if (e->kind == BD_TYPED) type(e->a);
    if (e->kind == BD_MOVE || e->kind == BD_BUTTON) move_to((int)e->c, (int)e->d);
    if (e->kind == BD_BUTTON) press_button(e->a, e->b != 0);
    if (e->kind == HELP_RELEASE) let_go(e->a);
    if (e->kind == HELP_CARRY) hang(e->a != 0, e->b != 0, (int)e->c, (int)e->d);
    if (e->kind == HELP_WAKE) wake_screen();
    if (e->kind == BD_WHEEL) {
        // A notch is 120 here and 48 points on the way.
        wheel_x += (int32_t)e->a, wheel_y += (int32_t)e->b;
        INPUT in = {.type = INPUT_MOUSE, .mi = {.mouseData = (DWORD)(-wheel_x / 4), .dwFlags = MOUSEEVENTF_HWHEEL}};
        if (wheel_x / 4) SendInput(1, &in, sizeof in);
        in.mi.mouseData = (DWORD)(wheel_y / 4), in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        if (wheel_y / 4) SendInput(1, &in, sizeof in);
        wheel_x %= 4, wheel_y %= 4;
    }
    if (was) SetThreadDpiAwarenessContext(was);
}

void bd_act(const BdEvent *e) {
    AcquireSRWLockExclusive(&input_lock);
    act(e);
    ReleaseSRWLockExclusive(&input_lock);
}

void bd_input(uint32_t kind, int32_t a, int32_t b, int32_t c, int32_t d) {
    if (synthetic) return;
    AcquireSRWLockExclusive(&input_lock);
    // While files hang from that button, only bd_carry lets go of it. The pointer still goes where the visitor means.
    if (carries && kind == BD_BUTTON && !a) kind = BD_MOVE;
    BdEvent e = {.kind = kind, .a = (uint32_t)a, .b = (uint32_t)b};
    BOOL ok = kind != BD_MOVE || GetTickCount64() >= rests_until;
    if (kind == BD_MOVE || kind == BD_BUTTON) {
        POINT p = place_of(c, d);
        e.c = (uint32_t)p.x, e.d = (uint32_t)p.y;
        ok = ok && target.right > target.left;
    }
    // The helper reaches every window. A button that was pressed from here is let go from here, though.
    if (ok && (buttons_down || carries == HERE || !bd_helper_ask(e))) act(&e);
    ReleaseSRWLockExclusive(&input_lock);
}

void bd_input_release(uint32_t what) {
    AcquireSRWLockExclusive(&input_lock);
    bd_helper_ask((BdEvent){.kind = HELP_RELEASE, .a = what});
    let_go(what);
    ReleaseSRWLockExclusive(&input_lock);
}

static void put_down(void) { bd_carry(0, NULL); }

int bd_carry(int on, const POINT *at) {
    static BOOL promised;
    AcquireSRWLockExclusive(&input_lock);
    BOOL ok = on ? at && !carries && !synthetic : carries != FREE;
    if (ok && on) {
        // Whoever sits here could not even click any more if this program ended before it let go.
        if (!promised) promised = !atexit(put_down);
        // What the visitor holds would be let go later on, and the files with it.
        bd_helper_ask((BdEvent){.kind = HELP_RELEASE, .a = 1});
        let_go(1);
    }
    if (ok) {
        // This goes the same way as the moves before it. On another one it could overtake them, and the files would end
        // up where the pointer was a moment ago.
        BdEvent e = {.kind = HELP_CARRY, .a = on != 0, .b = at != NULL, .c = at ? (uint32_t)at->x : 0, .d = at ? (uint32_t)at->y : 0};
        BOOL there = carries != HERE && bd_helper_ask(e);
        if (!there) act(&e);
        carries = !on ? FREE : there ? THERE : HERE;
        // Windows looks where the pointer is only after it has heard of the button.
        if (!on) rests_until = GetTickCount64() + 120;
    }
    ReleaseSRWLockExclusive(&input_lock);
    return ok;
}

// ---------------------------------------------------------------- the helper's eyes

static BdEvent asked; // HELP_LOOK, guarded by `orders`

static BdEvent now_asked(void) {
    AcquireSRWLockShared(&orders);
    BdEvent e = asked;
    ReleaseSRWLockShared(&orders);
    return e;
}

// Copies the last picture to where the one who asked can see it. `number`: as they asked.
static void show(Source *s, ID3D11Texture2D *from, uint32_t ts, uint32_t number) {
    D3D11_TEXTURE2D_DESC d;
    if (s->canvas) ID3D11Texture2D_GetDesc(s->canvas, &d);
    if (!s->canvas || d.Width != s->w || d.Height != s->h) {
        IDXGIResource1 *shared = NULL;
        HANDLE mine = NULL;
        drop_canvas(s);
        d = (D3D11_TEXTURE2D_DESC){.Width = s->w, .Height = s->h, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = {.Count = 1}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, .MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX};
        BOOL ok = SUCCEEDED(ID3D11Device_CreateTexture2D(s->gpu.device, &d, NULL, &s->canvas))
            && SUCCEEDED(ID3D11Texture2D_QueryInterface(s->canvas, &IID_IDXGIKeyedMutex, (void **)&s->brush))
            && SUCCEEDED(ID3D11Texture2D_QueryInterface(s->canvas, &IID_IDXGIResource1, (void **)&shared))
            && SUCCEEDED(IDXGIResource1_CreateSharedHandle(shared, NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &mine));
        DROP(shared);
        uint32_t theirs = ok ? bd_helper_give(mine) : 0;
        if (!theirs) {
            drop_canvas(s);
            return;
        }
        bd_helper_tell((BdEvent){.kind = HELP_CANVAS, .a = theirs, .b = s->turn, .c = s->key, .d = number}, NULL, 0);
    }
    if (IDXGIKeyedMutex_AcquireSync(s->brush, 0, 100) != S_OK) return;
    ID3D11DeviceContext_CopyResource(s->gpu.context, (ID3D11Resource *)s->canvas, (ID3D11Resource *)from);
    IDXGIKeyedMutex_ReleaseSync(s->brush, 0);
    bd_helper_tell((BdEvent){.kind = HELP_PICTURE, .c = s->key, .d = number, .ts = ts}, NULL, 0);
}

// Copies one display of one desktop, until either changes or nobody wants it any more.
static DWORD WINAPI watch_desktop(void *unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HDESK desk = NULL;
    BdEvent e = now_asked();
    BdCapture c = {.display = e.b, .cursor = e.c, .key = e.d, .fps = 60};
    Source s = {0};
    uint32_t ts = 0, pointer_at = bd_clock_us(), number = e.a;
    pointer_hash = 0;
    BOOL ok = bd_follow(&desk) && open_source(&s, &c);
    while (ok) {
        e = now_asked();
        if (e.a != number || e.b != c.display || e.c != c.cursor || e.d != c.key) break;
        if (!until(pointer_at)) {
            pointer_at = bd_clock_us() + 33000;
            if (bd_follow(&desk) != 1) break;
            send_pointer();
        }
        News news = look(&s, &c, 16, &ts);
        if (news == LOST) break;
        if (news == MOVED && c.cursor && ts) news = FRESH, ts = bd_clock_us();
        if (news == FRESH) show(&s, dress(&s, &c), ts, number);
    }
    close_source(&s);
    return 0;
}

// Only a thread without windows can change its desktop, and a graphics driver may make some. So every
// desktop gets a thread of its own.
static DWORD WINAPI keep_watching(void *unused) {
    (void)unused;
    for (;;) {
        if (!now_asked().a) {
            WaitForSingleObject(wake, INFINITE);
            continue;
        }
        HANDLE t = CreateThread(NULL, 0, watch_desktop, NULL, 0, NULL);
        if (t) WaitForSingleObject(t, INFINITE), CloseHandle(t);
        Sleep(20);
    }
}

void bd_look(const BdEvent *e) {
    AcquireSRWLockExclusive(&orders);
    asked = *e;
    ReleaseSRWLockExclusive(&orders);
    if (!wake) {
        wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        CloseHandle(CreateThread(NULL, 0, keep_watching, NULL, 0, NULL));
    }
    SetEvent(wake);
}
