// Windows viewer: Media Foundation -> video processor, under what the toolkit draws in its window;
// keyboard and mouse, the window's own frame, sound.
#include "../bd_bits.h"
#include "../bd_corner.h"
#include "../bd_keys.h"
#include "../bd_layout.h"
#include "../bd_sound.h"
#include "bd_canvas.h"
#include "bd_win.h"
#include <audioclient.h>
#include <avrt.h>
#include <imm.h>
#include <math.h>
#include <windowsx.h>

// One remote screen. Its session's thread opens, feeds and closes it; the main thread shows it.
typedef struct {
    BdView view;
    volatile LONG allowed;
    volatile LONG counting; // the numbers over the picture need BD_SHOWN
    // Session thread.
    IMFTransform *decoder;
    uint32_t codec, stream_w, stream_h;
    LONGLONG time; // microseconds that never wrap, equal to the capture time in the low 32 bits
    SRWLOCK lock;  // guards the rest, up to the main thread's part
    BdGpu gpu;
    BdBlit blit;
    BdPaint paint;
    IMFSample *sample; // keeps the decoder from drawing over the picture
    ID3D11Texture2D *picture;
    UINT slice;
    int full; // the picture uses the full range
    BOOL hdr;
    uint32_t picture_ts, decoded_us;
    double picture_w, picture_h;
    IDXGISwapChain1 *chain;
    LONG chain_w, chain_h;
    BOOL chain_hdr;
    float white;       // of ordinary windows on the screen the window is on, in nits
    uint32_t white_at; // when that was asked
    uint32_t serial; // of the chain
    BOOL drawn;      // there is something on it
    double mouse_x, mouse_y;
    struct { UINT count; uint32_t ts, decoded; } sent[16]; // pictures on their way to the screen
    // Main thread.
    HCURSOR cursor;
    BOOL has_cursor;
    BOOL held[256];
    uint32_t buttons;
} Pane;

static Pane panes[BD_VIEWS + 1] = {[0 ... BD_VIEWS] = {.lock = SRWLOCK_INIT}};
static volatile LONG front; // written by the main thread. 0: none

static Pane *pane_of(uint32_t view) { return &panes[view && view <= BD_VIEWS ? view : 0]; }
static uint32_t side_of(const Pane *p) { return (uint32_t)(p - panes); }
static BOOL is_front(const Pane *p) { return front == (LONG)side_of(p); }
static BOOL is_measured(const Pane *p) { return p->view.measure || p->counting; }

static void tell(Pane *p, uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    bd_push(&bd_queues[side_of(p)], (BdEvent){.kind = kind, .a = a, .b = b, .c = c, .d = d}, NULL, 0);
}

static HWND window;                         // the toolkit's
static volatile LONG room_w, room_h, room_top; // its inside, and how much of that the band takes
enum { SHOW = WM_APP + 0x240, CURSOR };  // messages to ourselves

static void post(UINT msg, WPARAM w, LPARAM l) {
    HWND to = window;
    if (to) PostMessageW(to, msg, w, l);
}

// ---------------------------------------------------------------- picture

// Tells how long pictures took to reach the screen. The lock is held.
static void report(Pane *p) {
    DXGI_FRAME_STATISTICS now;
    if (FAILED(IDXGISwapChain1_GetFrameStatistics(p->chain, &now))) return;
    for (int i = 0; i < 16; i++) {
        if (!p->sent[i].count || p->sent[i].count > now.PresentCount) continue;
        BOOL exact = p->sent[i].count == now.PresentCount;
        bd_push(&bd_queues[side_of(p)], (BdEvent){.kind = BD_SHOWN, .ts = p->sent[i].ts, .a = p->sent[i].decoded, .b = exact ? bd_us(now.SyncQPCTime.QuadPart) : 0}, NULL, 0);
        p->sent[i].count = 0;
    }
}

static BdRect rect_in(const Pane *p, double w, double h) { return bd_layout(p->view.scale, w, h, p->picture_w, p->picture_h, p->mouse_x, p->mouse_y); }

// HDR goes to the screen as light, where 1 is 80 nits. Windows fits that to any screen.
static BOOL suit_chain(Pane *p, LONG w, LONG h) {
    if (p->chain_w == w && p->chain_h == h && p->chain_hdr == p->hdr) return TRUE;
    ID3D11DeviceContext_Flush(p->gpu.context);
    if (FAILED(IDXGISwapChain1_ResizeBuffers(p->chain, 0, (UINT)w, (UINT)h, p->hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM, 0))) return FALSE;
    IDXGISwapChain3 *more = NULL;
    if (p->chain_hdr != p->hdr && SUCCEEDED(IDXGISwapChain1_QueryInterface(p->chain, &IID_IDXGISwapChain3, (void **)&more))) IDXGISwapChain3_SetColorSpace1(more, p->hdr ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    DROP(more);
    p->chain_w = w, p->chain_h = h, p->chain_hdr = p->hdr;
    return TRUE;
}

// The window may move to another screen, and its owner can make white brighter at any time.
static float white_here(Pane *p) {
    MONITORINFOEXW m = {.cbSize = sizeof m};
    if (p->white && bd_clock_us() - p->white_at < 1000000) return p->white;
    p->white = GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), (MONITORINFO *)&m) ? bd_white(m.szDevice) : 80;
    p->white_at = bd_clock_us();
    return p->white;
}

// Draws the latest picture. The lock is held.
static void draw(Pane *p) {
    LONG w = room_w, h = room_h, top = room_top;
    if (!p->chain || !p->picture || !is_front(p) || w < 1 || h <= top) return;
    if (!suit_chain(p, w, h)) return;
    BdRect r = rect_in(p, w, h - top);
    if (r.w < 1 || r.h < 1) return;
    double x0 = fmax(r.x, 0), y0 = fmax(r.y, 0), x1 = fmin(r.x + r.w, w), y1 = fmin(r.y + r.h, h - top);
    double kx = p->picture_w / r.w, ky = p->picture_h / r.h;
    ID3D11Texture2D *back = NULL;
    if (FAILED(IDXGISwapChain1_GetBuffer(p->chain, 0, &IID_ID3D11Texture2D, (void **)&back))) return;
    BdPicture q = {
        .from = p->picture, .slice = p->slice, .from_full = p->full, .to = back, .to_rgb = 1,
        .part = {(LONG)lround((x0 - r.x) * kx), (LONG)lround((y0 - r.y) * ky), (LONG)lround((x1 - r.x) * kx), (LONG)lround((y1 - r.y) * ky)},
        .place = {(LONG)lround(x0), top + (LONG)lround(y0), (LONG)lround(x1), top + (LONG)lround(y1)},
    };
    BOOL ok = p->hdr ? bd_from_hdr(&p->gpu, &p->paint, &q, white_here(p)) : bd_blit(&p->gpu, &p->blit, &q);
    ID3D11Texture2D_Release(back);
    // Whatever is newest when the screen refreshes is what it shows. Nothing waits here.
    if (!ok || FAILED(IDXGISwapChain1_Present(p->chain, 0, 0))) return;
    p->drawn = TRUE;
    if (!is_measured(p) || !p->picture_ts) return;
    UINT count = 0;
    IDXGISwapChain1_GetLastPresentCount(p->chain, &count);
    int i = count % 16;
    // Windows never said when the one before it got there. With no screen on, it does not.
    if (p->sent[i].count) bd_push(&bd_queues[side_of(p)], (BdEvent){.kind = BD_SHOWN, .ts = p->sent[i].ts, .a = p->sent[i].decoded}, NULL, 0);
    p->sent[i].count = count, p->sent[i].ts = p->picture_ts, p->sent[i].decoded = p->decoded_us;
    report(p);
}

static void draw_again(Pane *p) {
    AcquireSRWLockExclusive(&p->lock);
    draw(p);
    ReleaseSRWLockExclusive(&p->lock);
}

// The lock is held.
static BOOL open_chain(Pane *p) {
    IDXGIDevice *d = NULL;
    IDXGIAdapter *a = NULL;
    IDXGIFactory2 *f = NULL;
    p->chain_w = room_w > 0 ? room_w : 1280, p->chain_h = room_h > 0 ? room_h : 720;
    DXGI_SWAP_CHAIN_DESC1 c = {
        .Width = (UINT)p->chain_w, .Height = (UINT)p->chain_h, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = {.Count = 1}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
        .BufferCount = 3, .Scaling = DXGI_SCALING_STRETCH, .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD, .AlphaMode = DXGI_ALPHA_MODE_IGNORE,
    };
    if (SUCCEEDED(ID3D11Device_QueryInterface(p->gpu.device, &IID_IDXGIDevice, (void **)&d)) && SUCCEEDED(IDXGIDevice_GetAdapter(d, &a)) && SUCCEEDED(IDXGIAdapter_GetParent(a, &IID_IDXGIFactory2, (void **)&f)) && FAILED(IDXGIFactory2_CreateSwapChainForComposition(f, (IUnknown *)p->gpu.device, &c, NULL, &p->chain))) p->chain = NULL;
    DROP(f);
    DROP(a);
    DROP(d);
    p->serial++;
    p->drawn = p->chain_hdr = FALSE;
    memset(p->sent, 0, sizeof p->sent);
    return p->chain != NULL;
}

// The lock is held.
static void drop_picture(Pane *p) {
    DROP(p->picture);
    DROP(p->sample);
}

// ---------------------------------------------------------------- decoder

static void close_decoder(Pane *p) {
    if (!p->decoder) return;
    IMFTransform_ProcessMessage(p->decoder, MFT_MESSAGE_COMMAND_FLUSH, 0);
    DROP(p->decoder);
}

static void close_gpu(Pane *p) {
    close_decoder(p);
    AcquireSRWLockExclusive(&p->lock);
    drop_picture(p);
    DROP(p->chain);
    p->serial++;
    p->drawn = FALSE;
    bd_close_blit(&p->blit);
    bd_close_paint(&p->paint);
    bd_close_gpu(&p->gpu);
    ReleaseSRWLockExclusive(&p->lock);
}

static BOOL open_gpu(Pane *p) {
    AcquireSRWLockExclusive(&p->lock);
    BOOL ok = bd_open_gpu(&p->gpu, NULL) && (p->view.hidden || open_chain(p));
    ReleaseSRWLockExclusive(&p->lock);
    if (!ok) close_gpu(p);
    else post(SHOW, 0, 0);
    return ok;
}

// Takes the first output that will do, or only one in `kind`.
static BOOL take_output(Pane *p, const GUID *kind) {
    IMFMediaType *t = NULL;
    for (DWORD i = 0; SUCCEEDED(IMFTransform_GetOutputAvailableType(p->decoder, 0, i, &t)); i++) {
        GUID sub = {0};
        IMFMediaType_GetGUID(t, &MF_MT_SUBTYPE, &sub);
        BOOL good = (kind ? IsEqualGUID(&sub, kind) : IsEqualGUID(&sub, &MFVideoFormat_NV12) || IsEqualGUID(&sub, &MFVideoFormat_P010)) && SUCCEEDED(IMFTransform_SetOutputType(p->decoder, 0, t, 0));
        UINT32 range = 0;
        IMFMediaType_GetUINT32(t, &MF_MT_VIDEO_NOMINAL_RANGE, &range);
        DROP(t);
        if (!good) continue;
        AcquireSRWLockExclusive(&p->lock);
        p->full = range == MFNominalRange_0_255;
        ReleaseSRWLockExclusive(&p->lock);
        return TRUE;
    }
    return FALSE;
}

// HDR needs ten bits. Before the first frame a decoder may offer only eight, but takes no frame until it
// has some output. It asks again once it has seen what it gets.
static BOOL choose_output(Pane *p, uint32_t codec) { return (codec & BD_HDR && take_output(p, &MFVideoFormat_P010)) || take_output(p, NULL); }

static BOOL is_av1(uint32_t codec) { return codec & (BD_AV1 | BD_AV1_HDR); }
static GUID type_of(uint32_t codec) { return is_av1(codec) ? MFVideoFormat_AV1 : MFVideoFormat_HEVC; }

static UINT32 find_decoders(uint32_t codec, IMFActivate ***list) {
    MFT_REGISTER_TYPE_INFO from = {MFMediaType_Video, type_of(codec)};
    UINT32 n = 0;
    if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &from, NULL, list, &n))) return 0;
    return n;
}

static BOOL try_decoder(Pane *p, IMFActivate *maker, uint32_t codec, const BdHeader *h) {
    IMFAttributes *at = NULL;
    IMFMediaType *t = NULL;
    UINT32 aware = 0;
    if (FAILED(IMFActivate_ActivateObject(maker, &IID_IMFTransform, (void **)&p->decoder))) {
        p->decoder = NULL;
        return FALSE;
    }
    if (SUCCEEDED(IMFTransform_GetAttributes(p->decoder, &at))) {
        IMFAttributes_GetUINT32(at, &MF_SA_D3D11_AWARE, &aware);
        // Hands out every frame at once instead of waiting for later ones.
        IMFAttributes_SetUINT32(at, &MF_LOW_LATENCY, TRUE);
        IMFAttributes_Release(at);
    }
    GUID sub = type_of(codec);
    BOOL ok = aware && SUCCEEDED(IMFTransform_ProcessMessage(p->decoder, MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)p->gpu.manager)) && SUCCEEDED(MFCreateMediaType(&t));
    if (ok) {
        IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, &sub);
        IMFMediaType_SetUINT64(t, &MF_MT_FRAME_SIZE, is_av1(codec) ? (UINT64)h->most_w << 32 | h->most_h : (UINT64)h->w << 32 | h->h);
        IMFMediaType_SetUINT32(t, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        ok = SUCCEEDED(IMFTransform_SetInputType(p->decoder, 0, t, 0));
        // Some know their output only once they have seen a frame. Those ask again.
        if (ok) choose_output(p, codec);
        ok = ok && SUCCEEDED(IMFTransform_ProcessMessage(p->decoder, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)) && SUCCEEDED(IMFTransform_ProcessMessage(p->decoder, MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
        DROP(t);
    }
    if (!ok) close_decoder(p);
    return ok;
}

static BOOL open_decoder(Pane *p, uint32_t codec, const BdHeader *h) {
    close_decoder(p);
    IMFActivate **list = NULL;
    UINT32 n = p->gpu.device ? find_decoders(codec, &list) : 0;
    for (UINT32 i = 0; i < n; i++) {
        if (!p->decoder) try_decoder(p, list[i], codec, h);
        IMFActivate_Release(list[i]);
    }
    CoTaskMemFree(list);
    p->codec = codec, p->stream_w = h->w, p->stream_h = h->h;
    return p->decoder != NULL;
}

// Keeps a decoded frame as the pane's picture. A frame that is not on the GPU was not decoded there.
static BOOL keep(Pane *p, IMFSample *s) {
    IMFMediaBuffer *b = NULL;
    IMFDXGIBuffer *g = NULL;
    ID3D11Texture2D *t = NULL;
    UINT slice = 0;
    LONGLONG at = 0;
    BOOL ok = SUCCEEDED(IMFSample_GetBufferByIndex(s, 0, &b)) && SUCCEEDED(IMFMediaBuffer_QueryInterface(b, &IID_IMFDXGIBuffer, (void **)&g)) && SUCCEEDED(IMFDXGIBuffer_GetResource(g, &IID_ID3D11Texture2D, (void **)&t)) && SUCCEEDED(IMFDXGIBuffer_GetSubresourceIndex(g, &slice));
    IMFSample_GetSampleTime(s, &at);
    DROP(g);
    DROP(b);
    if (!ok) {
        DROP(t);
        return FALSE;
    }
    AcquireSRWLockExclusive(&p->lock);
    drop_picture(p);
    IMFSample_AddRef(s);
    p->sample = s, p->picture = t, p->slice = slice;
    p->picture_w = p->stream_w, p->picture_h = p->stream_h, p->hdr = (p->codec & BD_HDR) != 0;
    p->picture_ts = (uint32_t)(uint64_t)(at / 10), p->decoded_us = bd_clock_us();
    ReleaseSRWLockExclusive(&p->lock);
    if (p->view.hidden && is_measured(p)) bd_push(&bd_queues[side_of(p)], (BdEvent){.kind = BD_SHOWN, .ts = p->picture_ts, .a = p->decoded_us}, NULL, 0);
    return TRUE;
}

// Takes out every frame that is ready. Returns 0 when the decoder is of no more use.
static BOOL drain(Pane *p) {
    BOOL any = FALSE, ok = TRUE;
    while (ok) {
        MFT_OUTPUT_DATA_BUFFER o = {0};
        DWORD status = 0;
        HRESULT hr = IMFTransform_ProcessOutput(p->decoder, 0, 1, &o, &status);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE || hr == MF_E_TRANSFORM_TYPE_NOT_SET) ok = choose_output(p, p->codec);
        else if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) hr = S_FALSE;
        else if (FAILED(hr)) ok = FALSE;
        else if (o.pSample) ok = keep(p, o.pSample), any |= ok;
        DROP(o.pEvents);
        DROP(o.pSample);
        if (hr == S_FALSE) break;
    }
    // Only the last of several matters. Nobody sees the other tabs.
    if (any && is_front(p)) draw_again(p);
    return ok;
}

// Copies a frame into a sample, with start codes where it has lengths. Blood already checked those.
static IMFSample *sample_of(const uint8_t *data, size_t len, uint32_t codec, LONGLONG time) {
    IMFSample *s = NULL;
    IMFMediaBuffer *b = NULL;
    BYTE *to = NULL;
    if (FAILED(MFCreateMemoryBuffer((DWORD)len, &b)) || FAILED(IMFMediaBuffer_Lock(b, &to, NULL, NULL))) {
        DROP(b);
        return NULL;
    }
    memcpy(to, data, len);
    for (size_t at = 0; !is_av1(codec) && at + 4 <= len;) {
        size_t n = (size_t)data[at] << 24 | (size_t)data[at + 1] << 16 | (size_t)data[at + 2] << 8 | data[at + 3];
        to[at] = to[at + 1] = to[at + 2] = 0, to[at + 3] = 1;
        at += 4 + n;
    }
    IMFMediaBuffer_Unlock(b);
    IMFMediaBuffer_SetCurrentLength(b, (DWORD)len);
    if (SUCCEEDED(MFCreateSample(&s))) {
        IMFSample_AddBuffer(s, b);
        IMFSample_SetSampleTime(s, time * 10);
    }
    DROP(b);
    return s;
}

static BOOL read_header(const uint8_t *data, size_t len, uint32_t codec, BdHeader *h) {
    size_t at = 0, n = 0;
    if (is_av1(codec)) {
        const uint8_t *body;
        BOOL ok = FALSE;
        for (int type; (type = bd_av1_next(data, len, &at, &body, &n)) >= 0;) {
            if (type == 1) ok = bd_av1_header(body, n, h);
            // A frame, or its header alone.
            if (type != 3 && type != 6) continue;
            if (ok) bd_av1_size(body, n, h);
            break;
        }
        return ok;
    }
    for (; at + 6 <= len; at += 4 + n) {
        n = (size_t)data[at] << 24 | (size_t)data[at + 1] << 16 | (size_t)data[at + 2] << 8 | data[at + 3];
        if (n > len - at - 4) return FALSE;
        if ((data[at + 4] >> 1 & 0x3F) == 33) return bd_hevc_header(data + at + 4, n, h);
    }
    return FALSE;
}

void bd_view_video(uint32_t view, const uint8_t *data, size_t len, uint32_t codec, uint32_t key, uint32_t ts) {
    Pane *p = pane_of(view);
    if (p == panes || !len || len > 64 << 20) return;
    if (p->gpu.device && FAILED(ID3D11Device_GetDeviceRemovedReason(p->gpu.device))) close_gpu(p); // a new driver, or a reset
    if (!p->gpu.device && !open_gpu(p)) return tell(p, BD_DECODE_FAILED, 0, 0, 0, 0);
    BdHeader h;
    if (key && (!read_header(data, len, codec, &h) || ((!p->decoder || p->codec != codec || p->stream_w != h.w || p->stream_h != h.h) && !open_decoder(p, codec, &h)))) return tell(p, BD_DECODE_FAILED, 0, 0, 0, 0);
    if (!p->decoder) return;
    uint32_t step = ts - (uint32_t)(uint64_t)p->time;
    p->time = p->time ? p->time + (step && step < 0xF0000000u ? step : 1) : ts;
    IMFSample *s = sample_of(data, len, codec, p->time);
    if (!s) return;
    HRESULT hr = IMFTransform_ProcessInput(p->decoder, 0, s, 0);
    if (hr == MF_E_NOTACCEPTING && drain(p)) hr = IMFTransform_ProcessInput(p->decoder, 0, s, 0);
    DROP(s);
    if (SUCCEEDED(hr) && drain(p)) return;
    // Start over at the next key frame.
    close_decoder(p);
    tell(p, BD_DECODE_FAILED, 0, 0, 0, 0);
}

static uint32_t can_decode;

static BOOL CALLBACK ask_decoders(INIT_ONCE *once, void *param, void **result) {
    (void)once, (void)param, (void)result;
    static const GUID HEVC_MAIN = {0x5b11d51b, 0x2f4c, 0x4452, {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}};
    static const GUID HEVC_MAIN10 = {0x107af0e0, 0xef1a, 0x4d19, {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}};
    static const GUID AV1_MAIN = {0xb8be4ccb, 0xcf53, 0x46ba, {0x8d, 0x59, 0xd6, 0xb8, 0xa6, 0xda, 0x5d, 0x2a}};
    BdGpu g;
    if (!bd_open_gpu(&g, NULL)) return TRUE;
    const struct { uint32_t codec; const GUID *profile; } ALL[] = {{BD_HEVC, &HEVC_MAIN}, {BD_AV1, &AV1_MAIN}, {BD_HEVC_HDR, &HEVC_MAIN10}, {BD_AV1_HDR, &AV1_MAIN}};
    for (int i = 0; i < 4; i++) {
        // The graphics card has to know how, and Windows needs a decoder that drives it. HEVC and AV1
        // come from the Microsoft Store when the maker of the computer left them out.
        BOOL can = FALSE;
        IMFActivate **list = NULL;
        if (FAILED(ID3D11VideoDevice_CheckVideoDecoderFormat(g.video, ALL[i].profile, ALL[i].codec & BD_HDR ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, &can)) || !can) continue;
        UINT32 n = find_decoders(ALL[i].codec, &list);
        for (UINT32 k = 0; k < n; k++) IMFActivate_Release(list[k]);
        CoTaskMemFree(list);
        if (n) can_decode |= ALL[i].codec;
    }
    bd_close_gpu(&g);
    return TRUE;
}

uint32_t bd_decoders(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, ask_decoders, NULL, NULL);
    return can_decode;
}

// ---------------------------------------------------------------- sound

static BdSound sound;
static BOOL speaking;
static SRWLOCK sound_lock = SRWLOCK_INIT; // held to feed, start and stop. The speaker never waits for it
static HANDLE speaker, speak_now;         // its thread, and the event that is set while it should play

// When something from a remote computer was last played, for every BloodDesk in this session to see. The
// name lasts only as long as someone has a handle, so nobody closes theirs.
#define ECHO_MS 500
#define ECHO_NAME L"Local\\BloodDesk sound"

void bd_echo_mark(void) {
    static volatile LONG *when;
    if (!when) {
        HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof *when, ECHO_NAME);
        when = map ? MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof *when) : NULL;
    }
    if (when) InterlockedExchange(when, (LONG)GetTickCount() | 1); // 0: never
}

int bd_echo(void) {
    static const volatile LONG *when;
    if (!when) {
        HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, ECHO_NAME);
        when = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof *when) : NULL;
    }
    return when && *when && GetTickCount() - (DWORD)*when + 1 <= ECHO_MS;
}

static DWORD WINAPI speak(void *unused) {
    (void)unused;
    HANDLE turn = CreateEventW(NULL, FALSE, FALSE, NULL);
    DWORD index = 0;
    AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
    while (turn) {
        WaitForSingleObject(speak_now, INFINITE);
        WCHAR id[256];
        IAudioRenderClient *to = NULL;
        IAudioClient *c = bd_open_sound(turn, 0, id, 256);
        UINT32 room = 0;
        BYTE *data;
        BOOL ok = c && SUCCEEDED(IAudioClient_GetBufferSize(c, &room)) && SUCCEEDED(IAudioClient_GetService(c, &BD_IID_RENDER, (void **)&to)) && SUCCEEDED(IAudioClient_Start(c));
        if (!ok) Sleep(500);
        for (uint32_t looked = bd_clock_us(); ok && WaitForSingleObject(speak_now, 0) == WAIT_OBJECT_0;) {
            WaitForSingleObject(turn, 200);
            UINT32 waiting = 0;
            if (FAILED(IAudioClient_GetCurrentPadding(c, &waiting))) break;
            UINT32 n = room - waiting;
            if (n) {
                if (FAILED(IAudioRenderClient_GetBuffer(to, n, &data))) break;
                bd_sound_play(&sound, (int16_t *)data, n);
                IAudioRenderClient_ReleaseBuffer(to, n, 0);
            }
            if (bd_clock_us() - looked > 1000000) {
                looked = bd_clock_us();
                if (bd_sound_moved(id)) break;
            }
        }
        if (c) IAudioClient_Stop(c);
        DROP(to);
        DROP(c);
    }
    return 0;
}

// A speaker that plays silence still keeps the sound hardware awake.
static void hush(void) {
    AcquireSRWLockExclusive(&sound_lock);
    if (speak_now) ResetEvent(speak_now);
    speaking = FALSE;
    bd_sound_drop(&sound);
    ReleaseSRWLockExclusive(&sound_lock);
}

void bd_view_audio(uint32_t view, uint32_t lost, const uint8_t *data, size_t len) {
    Pane *p = pane_of(view);
    if (p->view.hidden || !is_front(p)) return;
    AcquireSRWLockExclusive(&sound_lock);
    if (!speak_now) speak_now = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!speaker && speak_now) speaker = CreateThread(NULL, 0, speak, NULL, 0, NULL);
    if (speaker && !speaking && is_front(p)) {
        speaking = TRUE;
        SetEvent(speak_now);
    }
    if (speaking && bd_sound_put(&sound, data, (uint32_t)(len / 4), lost)) bd_echo_mark();
    ReleaseSRWLockExclusive(&sound_lock);
}

void bd_sound_told(BdHeard *out) { *out = (BdHeard){bd_sound_get(&sound.held) * 125 / 6, bd_sound_get(&sound.gaps)}; }

// ---------------------------------------------------------------- composition

// The toolkit draws on a layer above everything in its window, clear where it draws nothing. A window
// has room for one more layer, below that: the picture's. dcomp.h is C++ only, hence these tables.
typedef struct Visual Visual;
typedef struct Target Target;
typedef struct Composer Composer;
struct Visual { const struct { HRESULT (STDMETHODCALLTYPE *QueryInterface)(Visual *, REFIID, void **); ULONG (STDMETHODCALLTYPE *AddRef)(Visual *); ULONG (STDMETHODCALLTYPE *Release)(Visual *); void *others[12]; HRESULT (STDMETHODCALLTYPE *SetContent)(Visual *, IUnknown *); } *lpVtbl; };
struct Target { const struct { HRESULT (STDMETHODCALLTYPE *QueryInterface)(Target *, REFIID, void **); ULONG (STDMETHODCALLTYPE *AddRef)(Target *); ULONG (STDMETHODCALLTYPE *Release)(Target *); HRESULT (STDMETHODCALLTYPE *SetRoot)(Target *, Visual *); } *lpVtbl; };
struct Composer { const struct { HRESULT (STDMETHODCALLTYPE *QueryInterface)(Composer *, REFIID, void **); ULONG (STDMETHODCALLTYPE *AddRef)(Composer *); ULONG (STDMETHODCALLTYPE *Release)(Composer *); HRESULT (STDMETHODCALLTYPE *Commit)(Composer *); void *others[2]; HRESULT (STDMETHODCALLTYPE *CreateTargetForHwnd)(Composer *, HWND, BOOL, Target **); HRESULT (STDMETHODCALLTYPE *CreateVisual)(Composer *, Visual **); } *lpVtbl; };
static const GUID IID_COMPOSER = {0xC37EA93A, 0xE7AA, 0x450D, {0xB1, 0x6F, 0x97, 0x46, 0xCB, 0x04, 0x07, 0xF3}};
STDAPI DCompositionCreateDevice(IUnknown *device, REFIID iid, void **out);

static Composer *composer;
static Target *under;
static Visual *visual;
static uint32_t on_view, on_serial; // whose chain is on the layer

static void close_layer(void) {
    DROP(visual);
    DROP(under);
    DROP(composer);
    on_view = on_serial = 0;
}

static BOOL open_layer(void) {
    if (visual) return TRUE;
    if (SUCCEEDED(DCompositionCreateDevice(NULL, &IID_COMPOSER, (void **)&composer)) && SUCCEEDED(composer->lpVtbl->CreateTargetForHwnd(composer, window, FALSE, &under)) && SUCCEEDED(composer->lpVtbl->CreateVisual(composer, &visual)) && SUCCEEDED(under->lpVtbl->SetRoot(under, visual))) return TRUE;
    close_layer();
    return FALSE;
}

// Puts the picture of the view in front on the layer. Answers whether it can be seen there.
static BOOL bring_forward(void) {
    if (!window || (!front && !on_view) || !open_layer()) return FALSE;
    Pane *p = &panes[front];
    AcquireSRWLockExclusive(&p->lock);
    BOOL there = front && p->chain;
    if (there && !p->drawn) draw(p);
    BOOL shows = there && p->drawn;
    if (!there && on_view) {
        visual->lpVtbl->SetContent(visual, NULL);
        composer->lpVtbl->Commit(composer);
        on_view = 0;
    } else if (there && (on_view != (uint32_t)front || on_serial != p->serial)) {
        // Something else may have been in front while the window or the picture changed.
        draw(p);
        visual->lpVtbl->SetContent(visual, (IUnknown *)p->chain);
        composer->lpVtbl->Commit(composer);
        on_view = (uint32_t)front, on_serial = p->serial;
    }
    ReleaseSRWLockExclusive(&p->lock);
    return shows;
}

// ---------------------------------------------------------------- keyboard and mouse

static WNDPROC theirs; // the toolkit's own window procedure
static uint32_t band = 52, strip_from, strip_to; // in points
static BOOL toolkit_presses, over_picture;
static BOOL untouched;      // the view in front has not been clicked since it came there
static BOOL covered;        // the toolkit shows something over it, and has the mouse and the keyboard
static POINT pressed_at;    // the last left click that went to the toolkit, and when
static LONG pressed_ms;

static double unit(void) { return window ? GetDpiForWindow(window) / 96.0 : 1; }
static BOOL is_full(HWND w) { return !(GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION); }

static uint32_t hid_of(uint32_t scan) {
    for (size_t i = 0; i < BD_KEY_COUNT; i++)
        if (BD_KEYS[i].win == scan) return BD_KEYS[i].hid;
    return 0;
}

static void key(Pane *p, uint32_t hid, BOOL down) {
    if (!hid || (!down && !p->held[hid]) || (down && hid >= 0xE0 && p->held[hid])) return;
    p->held[hid] = down;
    tell(p, BD_KEY, hid, (uint32_t)down, 0, 0);
}

static void let_go(Pane *p) {
    BOOL dragging = p->buttons != 0;
    memset(p->held, 0, sizeof p->held);
    p->buttons = 0;
    if (dragging && GetCapture() == window) ReleaseCapture();
    tell(p, BD_BLUR, 0, 0, 0, 0);
}

// The toolkit switches on F11, but only while no other key is down. So for a moment none is.
static void toggle_full(void) {
    if (front) let_go(&panes[front]);
    BYTE now[256], none[256] = {0};
    GetKeyboardState(now);
    SetKeyboardState(none);
    CallWindowProcW(theirs, window, WM_KEYDOWN, VK_F11, 1 | 0x57 << 16);
    CallWindowProcW(theirs, window, WM_KEYUP, VK_F11, (LPARAM)(1u | 0x57u << 16 | 3u << 30));
    SetKeyboardState(now);
}

// F11 stays with the remote computer, where it is as useful as here.
static BOOL is_full_key(UINT msg, WPARAM vk) { return (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && vk == VK_RETURN && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) < 0; }

// AltGr arrives as a left Control nobody pressed, and then the right Alt.
static BOOL is_phantom(WPARAM vk, LPARAM lp) {
    MSG next;
    if (vk != VK_CONTROL || lp & 1 << 24) return FALSE;
    if (!PeekMessageW(&next, window, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE)) return FALSE;
    return (next.message == WM_KEYDOWN || next.message == WM_SYSKEYDOWN) && next.wParam == VK_MENU && next.lParam & 1 << 24 && next.time == (DWORD)GetMessageTime();
}

static void on_key(Pane *p, UINT msg, WPARAM vk, LPARAM lp) {
    BOOL down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    uint32_t scan = (uint32_t)lp >> 16 & 0xFF, far_side = (uint32_t)lp >> 24 & 1;
    // On-screen keyboards may leave the scan code out.
    if (!scan) scan = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC_EX);
    else if (far_side && scan != 0x36) scan |= 0xE000;
    if (scan == 0xE046) scan = 0x45;   // Control and Pause
    if (scan == 0x54) scan = 0xE037;   // Alt and Print Screen
    if (down && is_phantom(vk, lp)) return;
    uint32_t hid = hid_of(scan);
    // Print Screen only reports that it came up.
    if (scan == 0xE037 && !down && !p->held[hid]) key(p, hid, TRUE);
    key(p, hid, down);
}

// ---------------------------------------------------------------- the button that leaves full screen

// A window over the picture. bd_corner.h says when it shows. Only the main thread uses these.
static HWND corner;
static Canvas corner_look;
static double corner_k, corner_seen; // pixels in a point, and how visible it is, from 0 to 1
static BOOL corner_shows, corner_over, corner_down;
static ULONGLONG corner_at, corner_until;

// How far a place on the grid of the icon is from its lines.
static double from_icon(double x, double y) {
    double d = 1e9;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 2; j++) {
            const double *a = BD_CORNER_ICON[i][j], *b = BD_CORNER_ICON[i][j + 1];
            double ex = b[0] - a[0], ey = b[1] - a[1], t = clamp(((x - a[0]) * ex + (y - a[1]) * ey) / (ex * ex + ey * ey));
            d = fmin(d, hypot(x - a[0] - ex * t, y - a[1] - ey * t));
        }
    return d;
}

static void draw_corner(void) {
    double k = unit(), half = BD_CORNER_SIZE / 2;
    int look = corner_down ? 2 : corner_over;
    if ((k != corner_k || !corner_look.bits) && !open_canvas(&corner_look, BD_CORNER_SIZE, BD_CORNER_SIZE, k)) return;
    corner_k = k;
    for (int j = 0; j < corner_look.h; j++)
        for (int i = 0; i < corner_look.w; i++) {
            double x = (i + 0.5) / k - half, y = (j + 0.5) / k - half, rgba[4] = {0};
            double edge = from_box(x, y, BD_CORNER_SIZE, BD_CORNER_SIZE, BD_CORNER_ROUND), icon = from_icon(x + BD_CORNER_GRID / 2, y + BD_CORNER_GRID / 2);
            double inside = clamp(0.5 - edge * k), line = inside * clamp(0.5 + (edge + 1) * k);
            lay(rgba, BD_CORNER_LOOK[look].color, inside * BD_CORNER_LOOK[look].cover);
            lay(rgba, BD_CORNER_EDGE, line);
            lay(rgba, BD_CORNER_INK, clamp(0.5 - (icon - BD_CORNER_LINE / 2) * k));
            corner_look.bits[j * corner_look.w + i] = join(rgba);
        }
}

static void put_corner(void) {
    RECT all;
    if (!corner_look.bits || !GetWindowRect(window, &all)) return;
    show_canvas(corner, &corner_look, all.right - (int)lround((BD_CORNER_RIGHT + BD_CORNER_SIZE) * corner_k), all.top + (int)lround(BD_CORNER_TOP * corner_k), corner_seen);
}

static void light_corner(BOOL over, BOOL down) {
    if (over == corner_over && down == corner_down) return;
    corner_over = over, corner_down = down;
    draw_corner();
    put_corner();
}

static void drop_corner(void) {
    if (!corner_shows) return;
    KillTimer(corner, 1);
    ShowWindow(corner, SW_HIDE);
    corner_shows = corner_over = corner_down = FALSE;
    corner_seen = 0;
}

static BOOL is_in_corner(POINT at, BOOL shown) {
    RECT all;
    double k = unit();
    ClientToScreen(window, &at);
    return GetWindowRect(window, &all) && bd_in_corner((all.right - at.x) / k, (at.y - all.top) / k, shown);
}

static void turn_corner(void) {
    ULONGLONG now = GetTickCount64();
    double gone = (double)(now - corner_at) / 1000, before = corner_seen;
    POINT at;
    corner_at = now;
    if (GetCursorPos(&at) && ScreenToClient(window, &at) && is_in_corner(at, TRUE) && corner_until < now + (ULONGLONG)(BD_CORNER_STAY * 1000)) corner_until = now + (ULONGLONG)(BD_CORNER_STAY * 1000);
    corner_seen = clamp(corner_seen + (now < corner_until ? gone / BD_CORNER_IN : -gone / BD_CORNER_OUT));
    if (now >= corner_until && corner_seen <= 0) drop_corner();
    else if (corner_seen != before) put_corner();
}

static LRESULT CALLBACK on_corner(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE; // the keyboard stays where it is
        case WM_TIMER: turn_corner(); return 0;
        case WM_MOUSEMOVE:
            TrackMouseEvent(&(TRACKMOUSEEVENT){.cbSize = sizeof(TRACKMOUSEEVENT), .dwFlags = TME_LEAVE, .hwndTrack = w});
            light_corner(TRUE, corner_down);
            return 0;
        case WM_MOUSELEAVE: light_corner(FALSE, FALSE); return 0;
        case WM_LBUTTONDOWN: light_corner(TRUE, TRUE); return 0;
        case WM_LBUTTONUP: {
            BOOL pressed = corner_down;
            light_corner(corner_over, FALSE);
            if (pressed) toggle_full();
            return 0;
        }
        case WM_NCDESTROY:
            corner = NULL;
            corner_shows = FALSE;
            drop_canvas(&corner_look);
            break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void show_corner(double seconds) {
    if (!corner) {
        WNDCLASSW c = {.lpfnWndProc = on_corner, .hInstance = GetModuleHandleW(NULL), .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = L"BloodDeskCorner"};
        RegisterClassW(&c);
        corner = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"Exit full screen", WS_POPUP, 0, 0, 1, 1, window, NULL, c.hInstance, NULL);
        if (!corner) return;
    }
    ULONGLONG now = GetTickCount64();
    corner_until = now + (ULONGLONG)(seconds * 1000);
    if (corner_shows) return;
    corner_shows = TRUE;
    corner_at = now;
    draw_corner();
    put_corner();
    SetWindowPos(corner, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(corner, 1, 15, NULL);
}

// Only over a remote screen: everywhere else the band has such a button.
static void settle_corner(void) {
    static BOOL was;
    BOOL now = window && front && is_full(window);
    if (now && !was) show_corner(BD_CORNER_FIRST);
    else if (now && corner_shows) put_corner();
    if (!now) drop_corner();
    was = now;
}

// ---------------------------------------------------------------- the picture's mouse

static BOOL locate(Pane *p, int px, int py, uint32_t *x, uint32_t *y) {
    AcquireSRWLockExclusive(&p->lock);
    double w = room_w, h = room_h - room_top;
    p->mouse_x = px, p->mouse_y = py - room_top;
    BdRect r = rect_in(p, w, h);
    if (p->view.scale >= 10 && (r.w > w || r.h > h)) draw(p);
    BOOL inside = p->picture && bd_to_picture(r, p->mouse_x, p->mouse_y, x, y);
    ReleaseSRWLockExclusive(&p->lock);
    return inside;
}

static void set_cursor(Pane *p) {
    POINT at;
    uint32_t x, y;
    GetCursorPos(&at);
    ScreenToClient(window, &at);
    BOOL points = p->allowed & 32, own = p->allowed & 1 && p->has_cursor;
    if ((points || own) && !locate(p, at.x, at.y, &x, &y)) points = own = FALSE;
    SetCursor(points ? LoadCursorW(NULL, IDC_HAND) : own ? p->cursor : LoadCursorW(NULL, IDC_ARROW));
}

// Whether a click at `at` is the rest of a double click that brought up this view, and not meant for it.
static BOOL is_stray(uint32_t b, POINT at) {
    return untouched && !b && (DWORD)(GetMessageTime() - pressed_ms) <= GetDoubleClickTime()
        && abs(at.x - pressed_at.x) <= GetSystemMetrics(SM_CXDOUBLECLK) && abs(at.y - pressed_at.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
}

static void on_button(Pane *p, uint32_t b, BOOL down, LPARAM lp) {
    if (down) {
        if (is_stray(b, (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)})) return;
        untouched = FALSE;
    }
    uint32_t x = 0, y = 0;
    BOOL inside = locate(p, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), &x, &y);
    if (down && inside) {
        // Drags may leave the window.
        if (!p->buttons) SetCapture(window);
        p->buttons |= 1u << b;
        tell(p, BD_BUTTON, b, 1, x, y);
    } else if (!down && p->buttons & 1u << b) {
        p->buttons &= ~(1u << b);
        tell(p, BD_BUTTON, b, 0, x, y);
        if (!p->buttons) ReleaseCapture();
    }
}

// The click that brings the window to the front is meant for the window, and does nothing over there. The
// band takes it as always.
static BOOL is_first_click(POINT at) { return front && GetForegroundWindow() != window && at.y >= room_top; }

// Mouse messages that belong to the picture. Answers whether this was one.
static BOOL on_mouse(Pane *p, UINT msg, WPARAM wp, LPARAM lp) {
    POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    BOOL wheel = msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL;
    if (wheel) ScreenToClient(window, &at);
    BOOL mine = p->buttons || (!toolkit_presses && at.y >= room_top);
    if (mine && !over_picture) CallWindowProcW(theirs, window, WM_MOUSELEAVE, 0, 0); // or a tab stays lit
    over_picture = mine;
    if (!mine) return FALSE;
    uint32_t x, y;
    switch (msg) {
        case WM_MOUSEMOVE:
            if (locate(p, at.x, at.y, &x, &y) || p->buttons) tell(p, BD_MOVE, 0, 0, x, y);
            if (!p->buttons && is_full(window) && is_in_corner(at, FALSE)) show_corner(BD_CORNER_STAY);
            break;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP: on_button(p, 0, msg != WM_LBUTTONUP, lp); break;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP: on_button(p, 1, msg != WM_RBUTTONUP, lp); break;
        case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP: on_button(p, 2, msg != WM_MBUTTONUP, lp); break;
        case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: case WM_XBUTTONUP: on_button(p, GET_XBUTTON_WPARAM(wp) == XBUTTON2 ? 4 : 3, msg != WM_XBUTTONUP, lp); break;
        // A notch is 120 here and 48 points on the way, in tenths.
        case WM_MOUSEWHEEL: tell(p, BD_WHEEL, 0, (uint32_t)(GET_WHEEL_DELTA_WPARAM(wp) * 4), 0, 0); break;
        case WM_MOUSEHWHEEL: tell(p, BD_WHEEL, (uint32_t)(GET_WHEEL_DELTA_WPARAM(wp) * -4), 0, 0, 0); break;
    }
    return TRUE;
}

// ---------------------------------------------------------------- window

static void measure(HWND w) {
    RECT r;
    if (IsIconic(w) || !GetClientRect(w, &r)) return;
    InterlockedExchange(&room_w, r.right);
    InterlockedExchange(&room_h, r.bottom);
    // Full screen has no band: the picture gets everything.
    InterlockedExchange(&room_top, is_full(w) ? 0 : (LONG)lround(band * unit()));
    settle_corner();
}

static int frame_of(HWND w) {
    UINT dpi = GetDpiForWindow(w);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// The top edge and the free part of the band do what a title bar does.
static LRESULT hit(HWND w, LRESULT r, LPARAM lp) {
    if (r != HTCLIENT || is_full(w)) return r;
    POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(w, &at);
    double k = unit();
    if (at.y < frame_of(w) && !IsZoomed(w)) return at.x < frame_of(w) * 2 ? HTTOPLEFT : at.x >= room_w - frame_of(w) * 2 ? HTTOPRIGHT : HTTOP;
    return at.y < band * k && at.x >= strip_from * k && at.x < room_w - strip_to * k ? HTCAPTION : r;
}

static BdPlace wanted, last;
static BOOL wanted_zoomed, last_zoomed;

static BdPlace place_of(RECT r) { return (BdPlace){r.left, r.top, r.right - r.left, r.bottom - r.top}; }

typedef struct {
    BdPlace *out;
    size_t max;
    uint32_t n;
} Rooms;

static BOOL CALLBACK add_room(HMONITOR m, HDC dc, RECT *all, LPARAM to) {
    (void)dc, (void)all;
    Rooms *r = (Rooms *)to;
    MONITORINFO i = {.cbSize = sizeof i};
    if (r->n == r->max) return FALSE;
    if (!GetMonitorInfoW(m, &i)) return TRUE;
    r->out[r->n] = place_of(i.rcWork);
    if (i.dwFlags & MONITORINFOF_PRIMARY) {
        BdPlace first = r->out[0];
        r->out[0] = r->out[r->n], r->out[r->n] = first;
    }
    r->n++;
    return TRUE;
}

uint32_t bd_rooms(BdPlace *out, size_t max) {
    Rooms r = {out, max, 0};
    EnumDisplayMonitors(NULL, NULL, add_room, (LPARAM)&r);
    return r.n;
}

void bd_window_put(const BdPlace *at, uint32_t zoomed) { wanted = *at, wanted_zoomed = zoomed != 0; }

static void look(HWND w) {
    RECT r;
    if (IsIconic(w) || is_full(w) || !IsWindowVisible(w)) return;
    last_zoomed = IsZoomed(w);
    if (!last_zoomed && GetWindowRect(w, &r)) last = place_of(r);
}

int32_t bd_window_where(BdPlace *out) {
    if (window) look(window);
    *out = last;
    return last_zoomed ? 2 : last.w > 0;
}

static LRESULT CALLBACK ours(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    Pane *p = front && !covered ? &panes[front] : NULL;
    switch (msg) {
        case SHOW: bring_forward(); return 0;
        case CURSOR: {
            Pane *q = pane_of((uint32_t)wp);
            HCURSOR old = q->cursor;
            q->cursor = (HCURSOR)lp, q->has_cursor = TRUE;
            if (q == p && over_picture && GetForegroundWindow() == w) set_cursor(q);
            if (old) DestroyCursor(old);
            return 0;
        }
        case WM_NCCALCSIZE: {
            if (!wp || is_full(w)) break;
            // Everything but the title bar stays: the borders that resize, the shadow, the animations.
            NCCALCSIZE_PARAMS *n = (NCCALCSIZE_PARAMS *)lp;
            LONG top = n->rgrc[0].top;
            LRESULT r = CallWindowProcW(theirs, w, msg, wp, lp);
            // A maximised window hangs over the edges of the screen by its border.
            n->rgrc[0].top = top + (IsZoomed(w) ? frame_of(w) : 0);
            return r;
        }
        case WM_MOUSEACTIVATE: {
            POINT at;
            if (LOWORD(lp) == HTCLIENT && GetCursorPos(&at) && ScreenToClient(w, &at) && is_first_click(at)) return MA_ACTIVATEANDEAT;
            break;
        }
        case WM_NCHITTEST: return hit(w, CallWindowProcW(theirs, w, msg, wp, lp), lp);
        case WM_SIZE: case WM_DPICHANGED: {
            LRESULT r = CallWindowProcW(theirs, w, msg, wp, lp);
            measure(w);
            if (front) draw_again(&panes[front]);
            return r;
        }
        case WM_DISPLAYCHANGE: bd_push(&bd_queues[BD_HOST], (BdEvent){.kind = BD_DISPLAYS}, NULL, 0); break;
        case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
            if (is_full_key(msg, wp)) {
                if (!(lp & 1 << 30)) toggle_full();
                return 0;
            }
            if (!p) break;
            on_key(p, msg, wp, lp);
            return 0;
        case WM_CHAR: case WM_SYSCHAR: case WM_DEADCHAR: case WM_SYSDEADCHAR: case WM_UNICHAR:
            if (!p) break;
            return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: case WM_MOUSEMOVE: case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
        case WM_RBUTTONDBLCLK: case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK: case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK:
            if (p && on_mouse(p, msg, wp, lp)) return msg >= WM_XBUTTONDOWN && msg <= WM_XBUTTONDBLCLK;
            if (msg == WM_LBUTTONDOWN) toolkit_presses = TRUE, pressed_at = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, pressed_ms = GetMessageTime();
            if (msg == WM_LBUTTONUP) toolkit_presses = FALSE;
            break;
        case WM_CAPTURECHANGED:
            toolkit_presses = FALSE;
            // Something else took the mouse in the middle of a drag.
            if (p && p->buttons && (HWND)lp != w) let_go(p);
            break;
        case WM_SETCURSOR:
            if (!p || LOWORD(lp) != HTCLIENT || !over_picture) break;
            set_cursor(p);
            return TRUE;
        case WM_KILLFOCUS:
            if (p) let_go(p);
            break;
        case WM_DESTROY: look(w); break;
        case WM_NCDESTROY: {
            LRESULT r = CallWindowProcW(theirs, w, msg, wp, lp);
            InterlockedExchange(&front, 0);
            close_layer();
            window = NULL;
            return r;
        }
    }
    return CallWindowProcW(theirs, w, msg, wp, lp);
}

static const WCHAR TOOLKIT[] = L"BloodUiWindowClass";

static BOOL is_toolkits(HWND w) {
    WCHAR name[32];
    return GetClassNameW(w, name, 32) && !lstrcmpW(name, TOOLKIT);
}

// Takes the toolkit's window over, and its title bar away. The inside stays as large as it was.
static void move_in(HWND w) {
    window = w;
    RECT all;
    POINT inside = {0, 0};
    GetWindowRect(w, &all);
    ClientToScreen(w, &inside);
    theirs = (WNDPROC)SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)ours);
    int bar = IsIconic(w) || IsZoomed(w) || is_full(w) ? 0 : inside.y - all.top;
    SetWindowPos(w, NULL, 0, 0, all.right - all.left, all.bottom - all.top - bar, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | (bar ? 0 : SWP_NOSIZE));
    // Twice, because it may arrive on a screen with another scale, and that changes its size.
    for (int i = 0; i < 2 && wanted.w > 0; i++) SetWindowPos(w, NULL, wanted.x, wanted.y, wanted.w, wanted.h, SWP_NOZORDER | SWP_NOACTIVATE);
    if (wanted_zoomed) PostMessageW(w, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    wanted.w = 0, wanted_zoomed = FALSE;
    // The taskbar's picture. scripts/package-windows.ps1 puts it in the program.
    for (int big = ICON_SMALL; big <= ICON_BIG; big++) {
        int size = GetSystemMetricsForDpi(big ? SM_CXICON : SM_CXSMICON, GetDpiForWindow(w));
        HANDLE icon = LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, 0);
        if (icon) SendMessageW(w, WM_SETICON, (WPARAM)big, (LPARAM)icon);
    }
    measure(w);
}

// Sees the toolkit's window right before it appears, so that nobody ever sees its title bar.
static HHOOK waiting;

static LRESULT CALLBACK on_message(int code, WPARAM wp, LPARAM lp) {
    const CWPSTRUCT *m = (const CWPSTRUCT *)lp;
    if (code == HC_ACTION && !window && m->message == WM_SHOWWINDOW && m->wParam && is_toolkits(m->hwnd)) move_in(m->hwnd);
    return CallNextHookEx(NULL, code, wp, lp);
}

static BOOL CALLBACK find_window(HWND w, LPARAM unused) {
    (void)unused;
    if (is_toolkits(w) && IsWindowVisible(w)) move_in(w);
    return !window;
}

static BOOL settle_in(void) {
    if (!window && !waiting) waiting = SetWindowsHookExW(WH_CALLWNDPROC, on_message, NULL, GetCurrentThreadId());
    if (!window) EnumThreadWindows(GetCurrentThreadId(), find_window, 0);
    if (window && waiting) {
        UnhookWindowsHookEx(waiting);
        waiting = NULL;
    }
    return window != NULL;
}

int32_t bd_view_show(uint32_t view, uint32_t under) {
    if (view > BD_VIEWS) view = 0;
    uint32_t before = (uint32_t)front;
    if (!settle_in()) return 0;
    if (covered != (under != 0)) {
        covered = under != 0;
        over_picture = FALSE;
        if (before && covered) let_go(&panes[before]);
    }
    if (before != view) {
        if (before) let_go(&panes[before]);
        InterlockedExchange(&front, (LONG)view);
        over_picture = FALSE;
        untouched = TRUE;
        hush();
        // The other computer composes its own characters.
        ImmAssociateContextEx(window, NULL, view ? 0 : IACE_DEFAULT);
    }
    return bring_forward();
}

void bd_view_pick(uint32_t view, uint32_t what, uint32_t value) {
    if (view && view <= BD_VIEWS) tell(&panes[view], BD_MENU, what, value, 0, 0);
}

BOOL bd_view_in_front(uint32_t view) { return view && (LONG)view == front && window && GetForegroundWindow() == window; }

int32_t bd_band(uint32_t height, uint32_t from, uint32_t to) {
    band = height, strip_from = from, strip_to = to;
    if (!settle_in()) return 0;
    measure(window);
    return is_full(window);
}

void bd_window(uint32_t what) {
    if (!settle_in()) return;
    if (what == BD_FILL || (what == BD_ZOOM && is_full(window))) toggle_full();
    else PostMessageW(window, WM_SYSCOMMAND, what == BD_MINIMIZE ? SC_MINIMIZE : IsZoomed(window) ? SC_RESTORE : SC_MAXIMIZE, 0);
}

int32_t bd_view_open(uint32_t view, const BdView *o) {
    Pane *p = pane_of(view);
    if (p == panes) return 0;
    bd_queue_clear(&bd_queues[view]);
    AcquireSRWLockExclusive(&p->lock);
    p->view = *o;
    p->picture_w = p->picture_h = 0;
    p->has_cursor = FALSE;
    p->buttons = 0;
    memset(p->held, 0, sizeof p->held);
    ReleaseSRWLockExclusive(&p->lock);
    p->allowed = p->counting = 0;
    p->time = 0;
    return open_gpu(p);
}

void bd_view_close(uint32_t view) {
    Pane *p = pane_of(view);
    if (p == panes) return;
    close_gpu(p);
    post(SHOW, 0, 0);
}

void bd_view_scale(uint32_t view, uint32_t scale) {
    Pane *p = pane_of(view);
    AcquireSRWLockExclusive(&p->lock);
    p->view.scale = scale;
    draw(p);
    ReleaseSRWLockExclusive(&p->lock);
}

// The toolkit draws above the picture, so the numbers themselves are its business.
void bd_view_stats(uint32_t view, const uint8_t *text, size_t len) {
    (void)text;
    InterlockedExchange(&pane_of(view)->counting, len > 0);
}

void bd_view_allow(uint32_t view, uint32_t bits) { InterlockedExchange(&pane_of(view)->allowed, (LONG)bits); }

// Scales premultiplied RGBA to `w` by `h`, and turns it into what a cursor is made of.
static HCURSOR make_cursor(const uint8_t *rgba, uint32_t pw, uint32_t ph, uint32_t w, uint32_t h, uint32_t hot_x, uint32_t hot_y) {
    uint8_t *px = malloc((size_t)w * h * 4), *mask = calloc(1, (size_t)(w + 15) / 16 * 2 * h);
    HCURSOR c = NULL;
    for (uint32_t i = 0; px && mask && i < w * h; i++) {
        double x = ((i % w) + 0.5) * pw / w - 0.5, y = ((double)(i / w) + 0.5) * ph / h - 0.5;
        x = fmin(fmax(x, 0), pw - 1), y = fmin(fmax(y, 0), ph - 1);
        uint32_t x0 = (uint32_t)x, y0 = (uint32_t)y, x1 = x0 + 1 < pw ? x0 + 1 : x0, y1 = y0 + 1 < ph ? y0 + 1 : y0;
        double fx = x - x0, fy = y - y0, v[4];
        for (int k = 0; k < 4; k++)
            v[k] = (rgba[(y0 * pw + x0) * 4 + k] * (1 - fx) + rgba[(y0 * pw + x1) * 4 + k] * fx) * (1 - fy) + (rgba[(y1 * pw + x0) * 4 + k] * (1 - fx) + rgba[(y1 * pw + x1) * 4 + k] * fx) * fy;
        double a = v[3] >= 1 ? 255 / v[3] : 0;
        for (int k = 0; k < 3; k++) px[i * 4 + 2 - k] = (uint8_t)fmin(v[k] * a + 0.5, 255);
        px[i * 4 + 3] = (uint8_t)(v[3] + 0.5);
    }
    if (px && mask) {
        ICONINFO info = {.fIcon = FALSE, .xHotspot = hot_x, .yHotspot = hot_y, .hbmMask = CreateBitmap((int)w, (int)h, 1, 1, mask), .hbmColor = CreateBitmap((int)w, (int)h, 1, 32, px)};
        if (info.hbmMask && info.hbmColor) c = CreateIconIndirect(&info);
        if (info.hbmMask) DeleteObject(info.hbmMask);
        if (info.hbmColor) DeleteObject(info.hbmColor);
    }
    free(px);
    free(mask);
    return c;
}

void bd_view_cursor(uint32_t view, uint32_t size, uint32_t hot, uint32_t scale, const uint8_t *rgba, size_t len) {
    Pane *p = pane_of(view);
    uint32_t pw = size >> 16, ph = size & 0xFFFF;
    if (p->view.hidden || !window) return;
    HCURSOR c = NULL; // none: the remote hides its pointer, so this one hides too
    if (pw && ph && pw <= 256 && ph <= 256 && len >= (size_t)pw * ph * 4) {
        double k = unit() / (scale ? scale : 1);
        uint32_t w = (uint32_t)fmin(fmax(lround(pw * k), 1), 256), h = (uint32_t)fmin(fmax(lround(ph * k), 1), 256);
        c = make_cursor(rgba, pw, ph, w, h, (hot >> 16) * w / pw, (hot & 0xFFFF) * h / ph);
        if (!c) return;
    }
    post(CURSOR, view, (LPARAM)c);
}
