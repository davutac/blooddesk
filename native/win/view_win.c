// Windows viewer: Media Foundation -> video processor, under what the toolkit draws in its window;
// keyboard and mouse, the window's own frame, sound.
#include "../bd_bits.h"
#include "../bd_corner.h"
#include "../bd_keys.h"
#include "../bd_layout.h"
#include "../bd_sound.h"
#include "bd_canvas.h"
#include "bd_helper.h"
#include "bd_win.h"
#include <audioclient.h>
#include <avrt.h>
#include <dwmapi.h>
#include <imm.h>
#include <math.h>
#include <shellapi.h>
#include <shlguid.h>
#include <shlobj.h>
#include <windowsx.h>

// A part of a window, in pixels.
typedef struct {
    LONG x, y, w, h;
} Spot;

// One remote screen. Its session's thread opens, feeds and closes it; the main thread shows it.
typedef struct {
    BdView view;
    volatile LONG at; // written by the main thread. The window it is in front of, and one more. 0: none
    volatile LONG aside; // written by the main thread. Another one in the same window is in front, so it makes no sound
    volatile LONG allowed;
    volatile LONG counting; // the numbers over the picture need BD_SHOWN
    // Session thread.
    IMFTransform *decoder;
    BOOL soft;        // the processor does it. Then `room` takes each frame in ordinary memory, and `copy` on the chip
    IMFSample *room;
    UINT copy_w, copy_h;
    uint32_t codec, stream_w, stream_h;
    LONGLONG time; // microseconds that never wrap, equal to the capture time in the low 32 bits
    SRWLOCK lock;  // guards the rest, up to the main thread's part
    BdGpu gpu;
    BdBlit blit;
    BdPaint paint;
    IMFSample *sample; // keeps the decoder from drawing over the picture
    ID3D11Texture2D *copy;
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
    BOOL laid; // it shares the window with others, and lies at `spot`. Only the main thread changes these two
    Spot spot;
    BdPane place; // what that comes from, in points, and how large the inside of the window is that it is for
    double place_w, place_h;
    struct { UINT count; uint32_t ts, decoded; } sent[16]; // pictures on their way to the screen
    // Main thread.
    HCURSOR cursor;
    BOOL has_cursor;
    BOOL held[256];
    uint32_t buttons;
} Pane;

static Pane panes[BD_VIEWS + 1] = {[0 ... BD_VIEWS] = {.lock = SRWLOCK_INIT}};

static Pane *pane_of(uint32_t view) { return &panes[view && view <= BD_VIEWS ? view : 0]; }
static uint32_t side_of(const Pane *p) { return (uint32_t)(p - panes); }
static BOOL is_front(const Pane *p) { return p->at != 0; }
static BOOL is_heard(const Pane *p) { return p->at && !p->aside; }
static BOOL is_measured(const Pane *p) { return p->view.measure || p->counting; }

static void tell(Pane *p, uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    bd_push(&bd_queues[side_of(p)], (BdEvent){.kind = kind, .a = a, .b = b, .c = c, .d = d}, NULL, 0);
}

// The toolkit draws on a layer above everything in its window, clear where it draws nothing. A window
// has room for one more layer, below that: the picture's. dcomp.h is C++ only, hence these tables.
typedef struct Visual Visual;
typedef struct Target Target;
typedef struct Composer Composer;
struct Visual { const struct { HRESULT (STDMETHODCALLTYPE *QueryInterface)(Visual *, REFIID, void **); ULONG (STDMETHODCALLTYPE *AddRef)(Visual *); ULONG (STDMETHODCALLTYPE *Release)(Visual *); void *by_animation_x; HRESULT (STDMETHODCALLTYPE *SetOffsetX)(Visual *, float); void *by_animation_y; HRESULT (STDMETHODCALLTYPE *SetOffsetY)(Visual *, float); void *others[8]; HRESULT (STDMETHODCALLTYPE *SetContent)(Visual *, IUnknown *); HRESULT (STDMETHODCALLTYPE *AddVisual)(Visual *, Visual *, BOOL, Visual *); HRESULT (STDMETHODCALLTYPE *RemoveVisual)(Visual *, Visual *); } *lpVtbl; };
struct Target { const struct { HRESULT (STDMETHODCALLTYPE *QueryInterface)(Target *, REFIID, void **); ULONG (STDMETHODCALLTYPE *AddRef)(Target *); ULONG (STDMETHODCALLTYPE *Release)(Target *); HRESULT (STDMETHODCALLTYPE *SetRoot)(Target *, Visual *); } *lpVtbl; };
struct Composer { const struct { HRESULT (STDMETHODCALLTYPE *QueryInterface)(Composer *, REFIID, void **); ULONG (STDMETHODCALLTYPE *AddRef)(Composer *); ULONG (STDMETHODCALLTYPE *Release)(Composer *); HRESULT (STDMETHODCALLTYPE *Commit)(Composer *); void *others[2]; HRESULT (STDMETHODCALLTYPE *CreateTargetForHwnd)(Composer *, HWND, BOOL, Target **); HRESULT (STDMETHODCALLTYPE *CreateVisual)(Composer *, Visual **); } *lpVtbl; };

// A window of the toolkit, with what this file adds to it. Other threads read the first five.
typedef struct {
    HWND window;
    volatile LONG room_w, room_h, room_top, room_low; // its inside, and how much of that is above and under the picture
    uint32_t front;                // the view in front, or 0
    Target *under;
    Visual *visual;
    uint32_t on_view, on_serial;   // whose chain is on the layer
    struct {
        Visual *visual;
        uint32_t serial;
        Spot spot;
    } parts[BD_VIEWS + 1];         // the layers on it of those that share the window
    uint32_t picked;               // the view that a click brought to the front, and nobody knows yet
    uint32_t strip_from, strip_to; // in points
    BOOL toolkit_presses, over_picture;
    BOOL untouched;                // the view in front has not been clicked since it came there
    BOOL covered;                  // the toolkit shows something over it, and has the mouse and the keyboard
    uint32_t below;                // what the picture leaves to the toolkit under it, in points
    BOOL typing;                   // what is there has the keyboard
    BOOL taken_back;               // a click into the picture took it, and nobody knows yet
    POINT pressed_at;              // the last left click that went to the toolkit, and when
    LONG pressed_ms;
    HWND corner;                   // the button that leaves full screen
    Canvas corner_look;
    double corner_k, corner_seen;  // pixels in a point, and how visible it is, from 0 to 1
    BOOL corner_shows, corner_over, corner_down, had_corner;
    ULONGLONG corner_at, corner_until;
    BOOL moves, moved;             // its owner has it by the band, and has moved it
    RECT moved_from;
    BdHome home;                   // where it may be let go to become a tab again,
    WCHAR called[BD_TITLE_MAX];    // and what that is called
    LONG over, dropped;            // the place there that it is held over, and was let go at, and one more
} Win;

static Win wins[BD_WINDOWS]; // the first has the tabs

static Win *win_of(HWND w) {
    for (uint32_t i = 0; w && i < BD_WINDOWS; i++)
        if (wins[i].window == w) return &wins[i];
    return NULL;
}
static Win *win_with(const Pane *p) {
    LONG at = p->at;
    return at ? &wins[at - 1] : NULL;
}

enum { SHOW = WM_APP + 0x240, CURSOR }; // messages to ourselves

// The window with the tabs is there as long as any, and takes them for all.
static void post(UINT msg, WPARAM w, LPARAM l) {
    HWND to = wins[0].window;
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

// One of several has no room for a percentage: all of it is there to be seen.
static uint32_t scale_of(const Pane *p) { return p->view.scale >= 10 && p->laid ? BD_FIT : p->view.scale; }

static BdRect rect_in(const Pane *p, double w, double h) { return bd_layout(scale_of(p), w, h, p->picture_w, p->picture_h, p->mouse_x, p->mouse_y); }

// What of the window is there for its picture.
static Spot spot_of(const Win *o, const Pane *p) { return p->laid ? p->spot : (Spot){0, o->room_top, o->room_w, o->room_h - o->room_top - o->room_low}; }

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
static float white_here(Pane *p, const Win *w) {
    MONITORINFOEXW m = {.cbSize = sizeof m};
    if (p->white && bd_clock_us() - p->white_at < 1000000) return p->white;
    p->white = GetMonitorInfoW(MonitorFromWindow(w->window, MONITOR_DEFAULTTONEAREST), (MONITORINFO *)&m) ? bd_white(m.szDevice) : 80;
    p->white_at = bd_clock_us();
    return p->white;
}

// Takes away what was drawn last. The lock is held.
static void draw_black(Pane *p) {
    static const float BLACK[4] = {0, 0, 0, 1};
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *view = NULL;
    if (SUCCEEDED(IDXGISwapChain1_GetBuffer(p->chain, 0, &IID_ID3D11Texture2D, (void **)&back)) && SUCCEEDED(ID3D11Device_CreateRenderTargetView(p->gpu.device, (ID3D11Resource *)back, NULL, &view))) {
        ID3D11DeviceContext_ClearRenderTargetView(p->gpu.context, view, BLACK);
        if (SUCCEEDED(IDXGISwapChain1_Present(p->chain, 0, 0))) p->drawn = TRUE;
    }
    DROP(view);
    DROP(back);
}

// Draws the latest picture. The lock is held.
static void draw(Pane *p) {
    const Win *o = win_with(p);
    if (!p->chain || !o) return;
    if (!p->picture && !p->drawn) return;
    Spot s = spot_of(o, p);
    LONG w = s.w, room = s.h;
    // Alone, its layer is as large as the window, which shows nothing else while that changes its size.
    LONG top = p->laid ? 0 : s.y;
    BOOL suits = w >= 1 && room >= 1 && suit_chain(p, w, p->laid ? room : o->room_h);
    // There was one, and `bd_view_clear` took it. What is left must not lie over those next to it either.
    if (!p->picture) {
        draw_black(p);
        return;
    }
    if (!suits) return;
    BdRect r = rect_in(p, w, room);
    // Its chain already has the new size, and would go on showing what was there before.
    if (r.w < 1 || r.h < 1) {
        draw_black(p);
        return;
    }
    double x0 = fmax(r.x, 0), y0 = fmax(r.y, 0), x1 = fmin(r.x + r.w, w), y1 = fmin(r.y + r.h, room);
    double kx = p->picture_w / r.w, ky = p->picture_h / r.h;
    ID3D11Texture2D *back = NULL;
    if (FAILED(IDXGISwapChain1_GetBuffer(p->chain, 0, &IID_ID3D11Texture2D, (void **)&back))) return;
    BdPicture q = {
        .from = p->picture, .slice = p->slice, .from_full = p->full, .to = back, .to_rgb = 1,
        .part = {(LONG)lround((x0 - r.x) * kx), (LONG)lround((y0 - r.y) * ky), (LONG)lround((x1 - r.x) * kx), (LONG)lround((y1 - r.y) * ky)},
        .place = {(LONG)lround(x0), top + (LONG)lround(y0), (LONG)lround(x1), top + (LONG)lround(y1)},
    };
    BOOL ok = p->hdr ? bd_from_hdr(&p->gpu, &p->paint, &q, white_here(p, o)) : bd_blit(&p->gpu, &p->blit, &q);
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
    const Win *o = win_with(p);
    p->chain_w = o && o->room_w > 0 ? o->room_w : 1280, p->chain_h = o && o->room_h > 0 ? o->room_h : 720;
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
    DROP(p->room);
}

static void close_gpu(Pane *p) {
    close_decoder(p);
    AcquireSRWLockExclusive(&p->lock);
    drop_picture(p);
    DROP(p->copy);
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
        UINT64 size = 0;
        IMFMediaType_GetUINT32(t, &MF_MT_VIDEO_NOMINAL_RANGE, &range);
        IMFMediaType_GetUINT64(t, &MF_MT_FRAME_SIZE, &size);
        DROP(t);
        if (!good) continue;
        // With the lines that only fill up the last blocks.
        p->copy_w = (UINT)(size >> 32), p->copy_h = (UINT)size;
        DROP(p->room);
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
static GUID type_of(uint32_t codec) { return is_av1(codec) ? MFVideoFormat_AV1 : codec & BD_AVC ? MFVideoFormat_H264 : MFVideoFormat_HEVC; }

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
    // Without a device the same decoder leaves it to the processor.
    p->soft = codec & BD_AVC && bd_decoders() & BD_SOFT;
    BOOL ok = (p->soft || (aware && SUCCEEDED(IMFTransform_ProcessMessage(p->decoder, MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)p->gpu.manager)))) && SUCCEEDED(MFCreateMediaType(&t));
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

// Shows a new picture from now on, which belongs to the pane then. The lock is held.
static void set_picture(Pane *p, ID3D11Texture2D *t, UINT slice, IMFSample *s) {
    LONGLONG at = 0;
    IMFSample_GetSampleTime(s, &at);
    drop_picture(p);
    p->picture = t, p->slice = slice;
    p->picture_w = p->stream_w, p->picture_h = p->stream_h, p->hdr = (p->codec & BD_HDR) != 0;
    p->picture_ts = (uint32_t)(uint64_t)(at / 10), p->decoded_us = bd_clock_us();
}

static void tell_decoded(Pane *p) {
    if (p->view.hidden && is_measured(p)) bd_push(&bd_queues[side_of(p)], (BdEvent){.kind = BD_SHOWN, .ts = p->picture_ts, .a = p->decoded_us}, NULL, 0);
}

// A sample for the processor to decode into, the same one every time.
static IMFSample *make_room(Pane *p) {
    MFT_OUTPUT_STREAM_INFO info = {0};
    IMFMediaBuffer *b = NULL;
    if (!p->room && SUCCEEDED(IMFTransform_GetOutputStreamInfo(p->decoder, 0, &info)) && SUCCEEDED(MFCreateMemoryBuffer(info.cbSize, &b)) && SUCCEEDED(MFCreateSample(&p->room))) IMFSample_AddBuffer(p->room, b);
    DROP(b);
    // It refuses one that still says how long the last frame was.
    if (p->room && SUCCEEDED(IMFSample_GetBufferByIndex(p->room, 0, &b))) IMFMediaBuffer_SetCurrentLength(b, 0);
    DROP(b);
    return p->room;
}

// The decoder leaves what lies beyond the edges at zero, which is green. A chip that looks past them when it makes the
// picture smaller should find more of the same. The colours follow the last line, in pairs.
static void fill_edges(BYTE *data, UINT w, UINT h, UINT seen_w, UINT seen_h) {
    if (!seen_w || !seen_h || seen_w > w || seen_h > h) return;
    for (int colours = 0; colours < 2; colours++, data += (size_t)w * h, h /= 2, seen_h /= 2) {
        for (UINT y = 0; seen_w < w && y < seen_h; y++)
            for (UINT x = seen_w; x < w; x++) data[(size_t)y * w + x] = data[(size_t)y * w + x - 1 - colours];
        for (UINT y = seen_h; y < h; y++) memcpy(data + (size_t)y * w, data + (size_t)(seen_h - 1) * w, w);
    }
}

// Puts a frame from there onto the chip, which draws it.
static BOOL keep_copy(Pane *p, IMFSample *s) {
    IMFMediaBuffer *b = NULL;
    BYTE *data = NULL;
    DWORD len = 0;
    if (FAILED(IMFSample_GetBufferByIndex(s, 0, &b)) || FAILED(IMFMediaBuffer_Lock(b, &data, NULL, &len))) {
        DROP(b);
        return FALSE;
    }
    AcquireSRWLockExclusive(&p->lock);
    D3D11_TEXTURE2D_DESC d = {0};
    if (p->copy) ID3D11Texture2D_GetDesc(p->copy, &d);
    BOOL ok = p->copy_w && p->copy_h && (uint64_t)p->copy_w * p->copy_h * 3 / 2 <= len;
    if (ok && (d.Width != p->copy_w || d.Height != p->copy_h)) {
        DROP(p->copy);
        d = (D3D11_TEXTURE2D_DESC){.Width = p->copy_w, .Height = p->copy_h, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_NV12, .SampleDesc = {.Count = 1}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
        ok = SUCCEEDED(ID3D11Device_CreateTexture2D(p->gpu.device, &d, NULL, &p->copy));
    }
    if (ok) {
        fill_edges(data, p->copy_w, p->copy_h, p->stream_w, p->stream_h);
        ID3D11DeviceContext_UpdateSubresource(p->gpu.context, (ID3D11Resource *)p->copy, 0, NULL, data, p->copy_w, 0);
        // Every upload keeps its own copy of the frame until the chip is sent its work. Only drawing would send it otherwise.
        ID3D11DeviceContext_Flush(p->gpu.context);
        ID3D11Texture2D_AddRef(p->copy);
        set_picture(p, p->copy, 0, s);
    }
    ReleaseSRWLockExclusive(&p->lock);
    IMFMediaBuffer_Unlock(b);
    DROP(b);
    if (ok) tell_decoded(p);
    return ok;
}

// Keeps a decoded frame as the pane's picture. A frame that is not on the GPU was not decoded there.
static BOOL keep(Pane *p, IMFSample *s) {
    IMFMediaBuffer *b = NULL;
    IMFDXGIBuffer *g = NULL;
    ID3D11Texture2D *t = NULL;
    UINT slice = 0;
    BOOL ok = SUCCEEDED(IMFSample_GetBufferByIndex(s, 0, &b)) && SUCCEEDED(IMFMediaBuffer_QueryInterface(b, &IID_IMFDXGIBuffer, (void **)&g)) && SUCCEEDED(IMFDXGIBuffer_GetResource(g, &IID_ID3D11Texture2D, (void **)&t)) && SUCCEEDED(IMFDXGIBuffer_GetSubresourceIndex(g, &slice));
    DROP(g);
    DROP(b);
    if (!ok) {
        DROP(t);
        return FALSE;
    }
    AcquireSRWLockExclusive(&p->lock);
    set_picture(p, t, slice, s);
    IMFSample_AddRef(s);
    p->sample = s;
    ReleaseSRWLockExclusive(&p->lock);
    tell_decoded(p);
    return TRUE;
}

// Takes out every frame that is ready. Returns 0 when the decoder is of no more use.
static BOOL drain(Pane *p) {
    BOOL any = FALSE, ok = TRUE;
    while (ok) {
        MFT_OUTPUT_DATA_BUFFER o = {0};
        DWORD status = 0;
        // On the chip it brings its own.
        if (p->soft && (o.pSample = make_room(p))) IMFSample_AddRef(o.pSample);
        HRESULT hr = IMFTransform_ProcessOutput(p->decoder, 0, 1, &o, &status);
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE || hr == MF_E_TRANSFORM_TYPE_NOT_SET) ok = choose_output(p, p->codec);
        else if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) hr = S_FALSE;
        else if (FAILED(hr)) ok = FALSE;
        else if (o.pSample) ok = p->soft ? keep_copy(p, o.pSample) : keep(p, o.pSample), any |= ok;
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
    BOOL h264 = (codec & BD_AVC) != 0;
    for (; at + 6 <= len; at += 4 + n) {
        n = (size_t)data[at] << 24 | (size_t)data[at + 1] << 16 | (size_t)data[at + 2] << 8 | data[at + 3];
        if (n > len - at - 4) return FALSE;
        int type = bd_unit_type(data[at + 4], h264);
        if (h264 && type == BD_H264_SPS) return bd_h264_header(data + at + 4, n, h);
        if (!h264 && type == BD_HEVC_SPS) return bd_hevc_header(data + at + 4, n, h);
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

void bd_view_clear(uint32_t view) {
    Pane *p = pane_of(view);
    if (p == panes) return;
    close_decoder(p);
    AcquireSRWLockExclusive(&p->lock);
    drop_picture(p);
    if (p->chain && p->drawn) draw_black(p);
    ReleaseSRWLockExclusive(&p->lock);
}

static uint32_t can_decode, can_soften; // the second: what the processor does when it has to

static BOOL CALLBACK ask_decoders(INIT_ONCE *once, void *param, void **result) {
    (void)once, (void)param, (void)result;
    static const GUID HEVC_MAIN = {0x5b11d51b, 0x2f4c, 0x4452, {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}};
    static const GUID HEVC_MAIN10 = {0x107af0e0, 0xef1a, 0x4d19, {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}};
    static const GUID AV1_MAIN = {0xb8be4ccb, 0xcf53, 0x46ba, {0x8d, 0x59, 0xd6, 0xb8, 0xa6, 0xda, 0x5d, 0x2a}};
    static const GUID H264_HIGH = {0x1b81be68, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
    BdGpu g;
    if (!bd_open_gpu(&g, NULL)) return TRUE;
    // Those with a size are only for chips that take pictures as large as that.
    const struct { uint32_t codec; const GUID *profile; UINT w, h; } ALL[] = {
        {BD_HEVC, &HEVC_MAIN}, {BD_AV1, &AV1_MAIN}, {BD_HEVC_HDR, &HEVC_MAIN10}, {BD_AV1_HDR, &AV1_MAIN}, {BD_H264, &H264_HIGH, 1920, 1080}, {BD_H264_LARGE, &H264_HIGH, 4096, 2160},
    };
    for (size_t i = 0; i < ARRAYSIZE(ALL); i++) {
        // The graphics card has to know how, and Windows needs a decoder that drives it. HEVC and AV1
        // come from the Microsoft Store when the maker of the computer left them out.
        BOOL can = FALSE;
        IMFActivate **list = NULL;
        if (FAILED(ID3D11VideoDevice_CheckVideoDecoderFormat(g.video, ALL[i].profile, ALL[i].codec & BD_HDR ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, &can)) || !can) continue;
        D3D11_VIDEO_DECODER_DESC d = {*ALL[i].profile, ALL[i].w, ALL[i].h, DXGI_FORMAT_NV12};
        UINT ways = 0;
        if (d.SampleWidth && (FAILED(ID3D11VideoDevice_GetVideoDecoderConfigCount(g.video, &d, &ways)) || !ways)) continue;
        UINT32 n = find_decoders(ALL[i].codec, &list);
        for (UINT32 k = 0; k < n; k++) IMFActivate_Release(list[k]);
        CoTaskMemFree(list);
        if (n) can_decode |= ALL[i].codec;
    }
    IMFActivate **list = NULL;
    UINT32 n = find_decoders(BD_H264, &list);
    for (UINT32 k = 0; k < n; k++) IMFActivate_Release(list[k]);
    CoTaskMemFree(list);
    if (n) can_soften = BD_H264 | BD_SOFT;
    // Only a chip without any H.264 leaves that to the processor.
    if (!(can_decode & BD_AVC)) can_decode |= can_soften;
    bd_close_gpu(&g);
    return TRUE;
}

uint32_t bd_decoders(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, ask_decoders, NULL, NULL);
    return bd_is_softened(2) ? can_soften : can_decode;
}

// ---------------------------------------------------------------- sound

static BdSound sounds[BD_VIEWS + 1]; // whatever is in front of a window can be heard, all of it at once
static BOOL heard[BD_VIEWS + 1];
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
                bd_sound_mix(sounds, BD_VIEWS + 1, (int16_t *)data, n);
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
static void hush(uint32_t view) {
    AcquireSRWLockExclusive(&sound_lock);
    heard[view] = FALSE;
    bd_sound_drop(&sounds[view]);
    BOOL others = FALSE;
    for (uint32_t i = 0; i <= BD_VIEWS; i++) others |= heard[i];
    if (!others) {
        if (speak_now) ResetEvent(speak_now);
        speaking = FALSE;
    }
    ReleaseSRWLockExclusive(&sound_lock);
}

void bd_view_audio(uint32_t view, uint32_t lost, uint32_t packed, const uint8_t *data, size_t len) {
    Pane *p = pane_of(view);
    if (p->view.hidden || !is_heard(p)) return;
    AcquireSRWLockExclusive(&sound_lock);
    if (!speak_now) speak_now = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!speaker && speak_now) speaker = CreateThread(NULL, 0, speak, NULL, 0, NULL);
    if (speaker && !speaking && is_heard(p)) {
        speaking = TRUE;
        SetEvent(speak_now);
    }
    if (speaking && is_heard(p)) {
        heard[side_of(p)] = TRUE;
        BdSound *s = &sounds[side_of(p)];
        if (packed ? bd_sound_unpack(s, data, len, lost) : bd_sound_put(s, data, (uint32_t)(len / 4), lost)) bd_echo_mark();
    }
    ReleaseSRWLockExclusive(&sound_lock);
}

void bd_view_volume(uint32_t view, uint32_t percent) { bd_sound_set(&sounds[side_of(pane_of(view))].volume, percent > 100 ? 100 : percent); }

void bd_sound_told(uint32_t view, BdHeard *out) {
    BdSound *s = &sounds[side_of(pane_of(view))];
    *out = (BdHeard){bd_sound_held(s) * 125 / 6, bd_sound_get(&s->gaps)};
}

// ---------------------------------------------------------------- composition

static const GUID IID_COMPOSER = {0xC37EA93A, 0xE7AA, 0x450D, {0xB1, 0x6F, 0x97, 0x46, 0xCB, 0x04, 0x07, 0xF3}};
STDAPI DCompositionCreateDevice(IUnknown *device, REFIID iid, void **out);

static Composer *composer; // one for all windows

static double unit(const Win *o);

static void close_layer(Win *o) {
    for (uint32_t i = 0; i <= BD_VIEWS; i++) DROP(o->parts[i].visual);
    DROP(o->visual);
    DROP(o->under);
    o->on_view = o->on_serial = 0;
}

static BOOL open_layer(Win *o) {
    if (o->visual) return TRUE;
    if (!composer && FAILED(DCompositionCreateDevice(NULL, &IID_COMPOSER, (void **)&composer))) {
        composer = NULL;
        return FALSE;
    }
    if (SUCCEEDED(composer->lpVtbl->CreateTargetForHwnd(composer, o->window, FALSE, &o->under)) && SUCCEEDED(composer->lpVtbl->CreateVisual(composer, &o->visual)) && SUCCEEDED(o->under->lpVtbl->SetRoot(o->under, o->visual))) return TRUE;
    close_layer(o);
    return FALSE;
}

// Puts the picture of one of several on a layer of its own, or takes it away from there. Answers whether anything changed.
static BOOL bring_part(Win *o, uint32_t view, uint32_t *seen) {
    Pane *p = &panes[view];
    Visual **v = &o->parts[view].visual;
    BOOL here = win_with(p) == o && p->laid, changed = FALSE;
    if (!here && !*v) return FALSE;
    AcquireSRWLockExclusive(&p->lock);
    BOOL there = here && p->chain;
    if (there && !p->drawn) draw(p);
    if (there && p->drawn) *seen |= 1u << (view - 1);
    if (!there && *v) {
        o->visual->lpVtbl->RemoveVisual(o->visual, *v);
        DROP(*v);
        changed = TRUE;
    } else if (there && (!*v || o->parts[view].serial != p->serial || memcmp(&o->parts[view].spot, &p->spot, sizeof p->spot))) {
        // They lie next to each other, apart from a moment on the way to other places, so their order does not matter.
        if (!*v && (FAILED(composer->lpVtbl->CreateVisual(composer, v)) || FAILED(o->visual->lpVtbl->AddVisual(o->visual, *v, TRUE, NULL)))) DROP(*v);
        if (*v) {
            draw(p);
            (*v)->lpVtbl->SetOffsetX(*v, (float)p->spot.x);
            (*v)->lpVtbl->SetOffsetY(*v, (float)p->spot.y);
            (*v)->lpVtbl->SetContent(*v, (IUnknown *)p->chain);
            o->parts[view].serial = p->serial, o->parts[view].spot = p->spot;
            changed = TRUE;
        } else *seen &= ~(1u << (view - 1));
    }
    ReleaseSRWLockExclusive(&p->lock);
    return changed;
}

// Puts the pictures of a window on its layers: of the view in front, and of those next to it. Answers which of them can
// be seen there, view 1 in the lowest bit.
static uint32_t bring_forward(Win *o) {
    if (!o->window || (!o->front && !o->visual) || !open_layer(o)) return 0;
    uint32_t seen = 0;
    BOOL changed = FALSE;
    Pane *p = &panes[o->front];
    AcquireSRWLockExclusive(&p->lock);
    BOOL there = o->front && !p->laid && p->chain;
    if (there && !p->drawn) draw(p);
    if (there && p->drawn) seen |= 1u << (o->front - 1);
    if (!there && o->on_view) {
        o->visual->lpVtbl->SetContent(o->visual, NULL);
        changed = TRUE;
        o->on_view = 0;
    } else if (there && (o->on_view != o->front || o->on_serial != p->serial)) {
        // Something else may have been in front while the window or the picture changed.
        draw(p);
        o->visual->lpVtbl->SetContent(o->visual, (IUnknown *)p->chain);
        changed = TRUE;
        o->on_view = o->front, o->on_serial = p->serial;
    }
    ReleaseSRWLockExclusive(&p->lock);
    for (uint32_t i = 1; i <= BD_VIEWS; i++) changed |= bring_part(o, i, &seen);
    if (changed) composer->lpVtbl->Commit(composer);
    return seen;
}

// Puts one of several where it belongs in the window as large as that is now. `bring_forward` draws it there.
static void put_part(const Win *o, Pane *p) {
    double k = unit(o);
    // The toolkit gives a window whole points here, and the cards are drawn for that many.
    BdRect r = bd_pane_in(&p->place, lroundf((float)o->room_w / (float)k) - p->place_w, lroundf((float)o->room_h / (float)k) - p->place_h);
    LONG x = (LONG)lround(r.x * k), y = (LONG)lround(r.y * k);
    Spot s = {x, y, (LONG)lround((r.x + r.w) * k) - x, (LONG)lround((r.y + r.h) * k) - y};
    if (p->laid && !memcmp(&s, &p->spot, sizeof s)) return;
    AcquireSRWLockExclusive(&p->lock);
    p->laid = TRUE, p->spot = s;
    ReleaseSRWLockExclusive(&p->lock);
}

// The program has to wait while someone pulls at the window, so its pictures follow that here.
static void follow_size(Win *o) {
    BOOL some = FALSE;
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        Pane *p = &panes[i];
        if (win_with(p) != o) continue;
        if (p->laid) put_part(o, p), some = TRUE;
        else draw_again(p);
    }
    if (some) bring_forward(o);
}

static void draw_alone(const Win *o) {
    for (uint32_t i = 1; i <= BD_VIEWS; i++)
        if (win_with(&panes[i]) == o && !panes[i].laid) draw_again(&panes[i]);
}

// ---------------------------------------------------------------- keyboard and mouse

static WNDPROC theirs; // the toolkit's own window procedure, the same for all of them
static uint32_t band = 52; // in points

static double unit(const Win *o) { return o && o->window ? GetDpiForWindow(o->window) / 96.0 : 1; }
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
    Win *o = win_with(p);
    if (dragging && o && GetCapture() == o->window) ReleaseCapture();
    tell(p, BD_BLUR, 0, 0, 0, 0);
}

// The toolkit switches on F11, but only while no other key is down. So for a moment none is.
static void toggle_full(Win *o) {
    if (o->front) let_go(&panes[o->front]);
    BYTE now[256], none[256] = {0};
    GetKeyboardState(now);
    SetKeyboardState(none);
    CallWindowProcW(theirs, o->window, WM_KEYDOWN, VK_F11, 1 | 0x57 << 16);
    CallWindowProcW(theirs, o->window, WM_KEYUP, VK_F11, (LPARAM)(1u | 0x57u << 16 | 3u << 30));
    SetKeyboardState(now);
}

// F11 stays with the remote computer, where it is as useful as here.
static BOOL is_full_key(UINT msg, WPARAM vk) { return (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && vk == VK_RETURN && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) < 0; }

// AltGr arrives as a left Control nobody pressed, and then the right Alt.
static BOOL is_phantom(HWND w, WPARAM vk, LPARAM lp) {
    MSG next;
    if (vk != VK_CONTROL || lp & 1 << 24) return FALSE;
    if (!PeekMessageW(&next, w, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE)) return FALSE;
    return (next.message == WM_KEYDOWN || next.message == WM_SYSKEYDOWN) && next.wParam == VK_MENU && next.lParam & 1 << 24 && next.time == (DWORD)GetMessageTime();
}

static void on_key(Pane *p, HWND w, UINT msg, WPARAM vk, LPARAM lp) {
    BOOL down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    uint32_t scan = (uint32_t)lp >> 16 & 0xFF, far_side = (uint32_t)lp >> 24 & 1;
    // On-screen keyboards may leave the scan code out.
    if (!scan) scan = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC_EX);
    else if (far_side && scan != 0x36) scan |= 0xE000;
    if (scan == 0xE046) scan = 0x45;   // Control and Pause
    if (scan == 0x54) scan = 0xE037;   // Alt and Print Screen
    if (down && is_phantom(w, vk, lp)) return;
    uint32_t hid = hid_of(scan);
    // Print Screen only reports that it came up.
    if (scan == 0xE037 && !down && !p->held[hid]) key(p, hid, TRUE);
    key(p, hid, down);
}

// ---------------------------------------------------------------- the button that leaves full screen

// A window over the picture. bd_corner.h says when it shows.
static Win *win_under(HWND corner) {
    for (uint32_t i = 0; i < BD_WINDOWS; i++)
        if (wins[i].corner == corner) return &wins[i];
    return NULL;
}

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

static void draw_corner(Win *o) {
    double k = unit(o), half = BD_CORNER_SIZE / 2;
    int look = o->corner_down ? 2 : o->corner_over;
    Canvas *c = &o->corner_look;
    if ((k != o->corner_k || !c->bits) && !open_canvas(c, BD_CORNER_SIZE, BD_CORNER_SIZE, k)) return;
    o->corner_k = k;
    for (int j = 0; j < c->h; j++)
        for (int i = 0; i < c->w; i++) {
            double x = (i + 0.5) / k - half, y = (j + 0.5) / k - half, rgba[4] = {0};
            double edge = from_box(x, y, BD_CORNER_SIZE, BD_CORNER_SIZE, BD_CORNER_ROUND), icon = from_icon(x + BD_CORNER_GRID / 2, y + BD_CORNER_GRID / 2);
            double inside = clamp(0.5 - edge * k), line = inside * clamp(0.5 + (edge + 1) * k);
            lay(rgba, BD_CORNER_LOOK[look].color, inside * BD_CORNER_LOOK[look].cover);
            lay(rgba, BD_CORNER_EDGE, line);
            lay(rgba, BD_CORNER_INK, clamp(0.5 - (icon - BD_CORNER_LINE / 2) * k));
            c->bits[j * c->w + i] = join(rgba);
        }
}

static void put_corner(Win *o) {
    RECT all;
    if (!o->corner_look.bits || !GetWindowRect(o->window, &all)) return;
    show_canvas(o->corner, &o->corner_look, all.right - (int)lround((BD_CORNER_RIGHT + BD_CORNER_SIZE) * o->corner_k), all.top + (int)lround(BD_CORNER_TOP * o->corner_k), o->corner_seen);
}

static void light_corner(Win *o, BOOL over, BOOL down) {
    if (over == o->corner_over && down == o->corner_down) return;
    o->corner_over = over, o->corner_down = down;
    draw_corner(o);
    put_corner(o);
}

static void drop_corner(Win *o) {
    if (!o->corner_shows) return;
    KillTimer(o->corner, 1);
    ShowWindow(o->corner, SW_HIDE);
    o->corner_shows = o->corner_over = o->corner_down = FALSE;
    o->corner_seen = 0;
}

static BOOL is_in_corner(const Win *o, POINT at, BOOL shown) {
    RECT all;
    double k = unit(o);
    ClientToScreen(o->window, &at);
    return GetWindowRect(o->window, &all) && bd_in_corner((all.right - at.x) / k, (at.y - all.top) / k, shown);
}

static void turn_corner(Win *o) {
    ULONGLONG now = GetTickCount64();
    double gone = (double)(now - o->corner_at) / 1000, before = o->corner_seen;
    POINT at;
    o->corner_at = now;
    if (GetCursorPos(&at) && ScreenToClient(o->window, &at) && is_in_corner(o, at, TRUE) && o->corner_until < now + (ULONGLONG)(BD_CORNER_STAY * 1000)) o->corner_until = now + (ULONGLONG)(BD_CORNER_STAY * 1000);
    o->corner_seen = clamp(o->corner_seen + (now < o->corner_until ? gone / BD_CORNER_IN : -gone / BD_CORNER_OUT));
    if (now >= o->corner_until && o->corner_seen <= 0) drop_corner(o);
    else if (o->corner_seen != before) put_corner(o);
}

static LRESULT CALLBACK on_corner(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    // While it is being made it belongs to none of them yet.
    Win *o = win_under(w);
    if (!o) return DefWindowProcW(w, msg, wp, lp);
    switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE; // the keyboard stays where it is
        case WM_TIMER: turn_corner(o); return 0;
        case WM_MOUSEMOVE:
            TrackMouseEvent(&(TRACKMOUSEEVENT){.cbSize = sizeof(TRACKMOUSEEVENT), .dwFlags = TME_LEAVE, .hwndTrack = w});
            light_corner(o, TRUE, o->corner_down);
            return 0;
        case WM_MOUSELEAVE: light_corner(o, FALSE, FALSE); return 0;
        case WM_LBUTTONDOWN: light_corner(o, TRUE, TRUE); return 0;
        case WM_LBUTTONUP: {
            BOOL pressed = o->corner_down;
            light_corner(o, o->corner_over, FALSE);
            if (pressed) toggle_full(o);
            return 0;
        }
        case WM_NCDESTROY:
            o->corner = NULL;
            o->corner_shows = FALSE;
            drop_canvas(&o->corner_look);
            break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void show_corner(Win *o, double seconds) {
    if (!o->corner) {
        WNDCLASSW c = {.lpfnWndProc = on_corner, .hInstance = GetModuleHandleW(NULL), .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = L"BloodDeskCorner"};
        RegisterClassW(&c);
        o->corner = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"Exit full screen", WS_POPUP, 0, 0, 1, 1, o->window, NULL, c.hInstance, NULL);
        if (!o->corner) return;
    }
    ULONGLONG now = GetTickCount64();
    o->corner_until = now + (ULONGLONG)(seconds * 1000);
    if (o->corner_shows) return;
    o->corner_shows = TRUE;
    o->corner_at = now;
    draw_corner(o);
    put_corner(o);
    SetWindowPos(o->corner, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(o->corner, 1, 15, NULL);
}

// Only over a remote screen: everywhere else the band has such a button.
static void settle_corner(Win *o) {
    BOOL now = o->window && o->front && is_full(o->window);
    if (now && !o->had_corner) show_corner(o, BD_CORNER_FIRST);
    else if (now && o->corner_shows) put_corner(o);
    if (!now) drop_corner(o);
    o->had_corner = now;
}

// ---------------------------------------------------------------- the picture's mouse

static BOOL locate(const Win *o, Pane *p, int px, int py, uint32_t *x, uint32_t *y) {
    AcquireSRWLockExclusive(&p->lock);
    Spot s = spot_of(o, p);
    double w = s.w, h = s.h;
    p->mouse_x = px - s.x, p->mouse_y = py - s.y;
    BdRect r = rect_in(p, w, h);
    if (scale_of(p) >= 10 && (r.w > w || r.h > h)) draw(p);
    BOOL inside = p->picture && bd_to_picture(r, p->mouse_x, p->mouse_y, x, y);
    ReleaseSRWLockExclusive(&p->lock);
    return inside;
}

static void set_cursor(const Win *o, Pane *p) {
    POINT at;
    uint32_t x, y;
    GetCursorPos(&at);
    ScreenToClient(o->window, &at);
    BOOL points = p->allowed & 32, own = p->allowed & 1 && p->has_cursor;
    if ((points || own) && !locate(o, p, at.x, at.y, &x, &y)) points = own = FALSE;
    SetCursor(points ? LoadCursorW(NULL, IDC_HAND) : own ? p->cursor : LoadCursorW(NULL, IDC_ARROW));
}

// Whether a click at `at` is the rest of a double click that brought up this view, and not meant for it.
static BOOL is_stray(const Win *o, uint32_t b, POINT at) {
    return o->untouched && !b && (DWORD)(GetMessageTime() - o->pressed_ms) <= GetDoubleClickTime()
        && abs(at.x - o->pressed_at.x) <= GetSystemMetrics(SM_CXDOUBLECLK) && abs(at.y - o->pressed_at.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
}

// Who composes characters. Over there the other computer does.
static void settle_ime(const Win *o) { ImmAssociateContextEx(o->window, NULL, o->front && !o->typing ? 0 : IACE_DEFAULT); }

static void on_button(Win *o, Pane *p, uint32_t b, BOOL down, LPARAM lp) {
    if (down) {
        if (is_stray(o, b, (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)})) return;
        o->untouched = FALSE;
        if (o->typing) {
            o->typing = FALSE, o->taken_back = TRUE;
            settle_ime(o);
        }
    }
    uint32_t x = 0, y = 0;
    BOOL inside = locate(o, p, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), &x, &y);
    if (down && inside) {
        // Drags may leave the window.
        if (!p->buttons) SetCapture(o->window);
        p->buttons |= 1u << b;
        tell(p, BD_BUTTON, b, 1, x, y);
    } else if (!down && p->buttons & 1u << b) {
        p->buttons &= ~(1u << b);
        tell(p, BD_BUTTON, b, 0, x, y);
        if (!p->buttons) ReleaseCapture();
    }
}

static uint32_t hovers; // the view that knows of files over it, or 0
static void stop_hovering(void);

// The view that has the picture at a place in the window, or 0.
static uint32_t view_at(const Win *o, POINT at) {
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        if (win_with(&panes[i]) != o) continue;
        Spot s = spot_of(o, &panes[i]);
        if (at.x >= s.x && at.x < s.x + s.w && at.y >= s.y && at.y < s.y + s.h) return i;
    }
    return 0;
}

// It can still be seen, next to the one that is in front now.
static void step_aside(uint32_t view) {
    if (hovers == view) stop_hovering();
    let_go(&panes[view]);
    InterlockedExchange(&panes[view].aside, 1);
    hush(view);
}

// A click or files went to one of those next to the one in front.
static void turn_to(Win *o, uint32_t view) {
    if (o->front) step_aside(o->front);
    InterlockedExchange(&panes[view].aside, 0);
    o->front = o->picked = view;
    o->untouched = TRUE;
    if (o->typing) o->typing = FALSE, o->taken_back = TRUE;
    settle_ime(o);
}

static BOOL is_press(UINT msg) {
    return msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK || msg == WM_MBUTTONDOWN || msg == WM_MBUTTONDBLCLK || msg == WM_XBUTTONDOWN || msg == WM_XBUTTONDBLCLK;
}

// The click that brings the window to the front is meant for the window, and does nothing over there. What is
// above and under the picture takes it as always.
static BOOL is_first_click(const Win *o, POINT at) { return o->front && GetForegroundWindow() != o->window && view_at(o, at); }

// Mouse messages that belong to the picture. Answers whether this was one.
static BOOL on_mouse(Win *o, Pane *p, UINT msg, WPARAM wp, LPARAM lp) {
    POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    BOOL wheel = msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL;
    if (wheel) ScreenToClient(o->window, &at);
    uint32_t over = view_at(o, at);
    BOOL mine = p->buttons || (!o->toolkit_presses && over == o->front);
    if (msg == WM_MOUSEMOVE && over && !p->buttons && !o->toolkit_presses && is_full(o->window) && is_in_corner(o, at, FALSE)) show_corner(o, BD_CORNER_STAY);
    if (!mine && over && !o->toolkit_presses && is_press(msg)) {
        // The click that turns to another screen is for this program too, like the one that activates the window.
        turn_to(o, over);
        o->pressed_at = at, o->pressed_ms = GetMessageTime();
        return TRUE;
    }
    if (mine && !o->over_picture) CallWindowProcW(theirs, o->window, WM_MOUSELEAVE, 0, 0); // or a tab stays lit
    o->over_picture = mine;
    if (!mine) return FALSE;
    uint32_t x, y;
    switch (msg) {
        case WM_MOUSEMOVE:
            if (locate(o, p, at.x, at.y, &x, &y) || p->buttons) tell(p, BD_MOVE, 0, 0, x, y);
            break;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP: on_button(o, p, 0, msg != WM_LBUTTONUP, lp); break;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP: on_button(o, p, 1, msg != WM_RBUTTONUP, lp); break;
        case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP: on_button(o, p, 2, msg != WM_MBUTTONUP, lp); break;
        case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: case WM_XBUTTONUP: on_button(o, p, GET_XBUTTON_WPARAM(wp) == XBUTTON2 ? 4 : 3, msg != WM_XBUTTONUP, lp); break;
        // A notch is 120 here and 48 points on the way, in tenths.
        case WM_MOUSEWHEEL: tell(p, BD_WHEEL, 0, (uint32_t)(GET_WHEEL_DELTA_WPARAM(wp) * 4), 0, 0); break;
        case WM_MOUSEHWHEEL: tell(p, BD_WHEEL, (uint32_t)(GET_WHEEL_DELTA_WPARAM(wp) * -4), 0, 0, 0); break;
    }
    return TRUE;
}

// ---------------------------------------------------------------- files over the picture

// Nobody drags two things at once, so there is one of each. All of it belongs to the main thread.
static IDataObject *offered;       // what is over one of our windows, if it is files
static uint32_t hover_x, hover_y;  // where, as it knows
static IDropTargetHelper *painter; // shows the picture that Explorer gave them, which it leaves to whoever is below
static FORMATETC as_files = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};

static char *paths_of(IDataObject *data, size_t *len) {
    STGMEDIUM m = {0};
    if (FAILED(IDataObject_GetData(data, &as_files, &m))) return NULL;
    char *all = bd_file_paths(m.hGlobal, len);
    ReleaseStgMedium(&m);
    return all;
}

static void stop_hovering(void) {
    if (hovers) tell(&panes[hovers], BD_DROP, BD_DROP_LEAVES, 0, 0, 0);
    hovers = 0;
}

static void forget_files(void) {
    stop_hovering();
    DROP(offered);
}

// Brings a window to the front without the keyboard, which Windows may not let go from the program that the files
// came from: above everything for a moment, and then above everything that does not stay on top.
static void raise_window(HWND w) {
    SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// Files are at `at`, a place on the desktop. Answers whether the picture there takes them.
static BOOL hover(Win *o, POINTL at, DWORD can) {
    POINT in = {at.x, at.y};
    uint32_t x = 0, y = 0, view = !o->covered && ScreenToClient(o->window, &in) ? view_at(o, in) : 0;
    Pane *p = view ? &panes[view] : NULL;
    BOOL takes = offered && can & DROPEFFECT_COPY && p && p->allowed & 64 && locate(o, p, in.x, in.y, &x, &y);
    if (takes && view != o->front) turn_to(o, view);
    if (!takes || hovers != o->front) stop_hovering();
    if (!takes) return FALSE;
    // It is asked again and again while nothing moves.
    if (hovers && (x != hover_x || y != hover_y)) tell(p, BD_MOVE, 0, 0, x, y);
    if (!hovers) {
        size_t len;
        char *paths = paths_of(offered, &len);
        if (!paths) return FALSE;
        bd_push_owned(&bd_queues[side_of(p)], (BdEvent){.kind = BD_DROP, .a = BD_DROP_HOVERS, .c = x, .d = y, .len = (uint32_t)len}, (uint8_t *)paths);
        hovers = o->front;
        // Whoever holds them sees where they go. The keyboard stays with the other program until they fall.
        raise_window(o->window);
    }
    hover_x = x, hover_y = y;
    return TRUE;
}

// One for each window, there as long as the program: whoever drags may still hold on to it when the window has gone.
static IDropTarget takers[BD_WINDOWS];

static HRESULT STDMETHODCALLTYPE taker_is(IDropTarget *t, REFIID what, void **out) {
    BOOL is = IsEqualGUID(what, &IID_IUnknown) || IsEqualGUID(what, &IID_IDropTarget);
    *out = is ? t : NULL;
    return is ? S_OK : E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE taker_held(IDropTarget *t) { return (void)t, 1; }

static HRESULT STDMETHODCALLTYPE files_come(IDropTarget *t, IDataObject *data, DWORD keys, POINTL at, DWORD *effect) {
    (void)keys;
    Win *o = &wins[t - takers];
    POINT p = {at.x, at.y};
    // Whoever dragged before may have died on the way.
    forget_files();
    if (IDataObject_QueryGetData(data, &as_files) == S_OK) {
        offered = data;
        IDataObject_AddRef(data);
    }
    *effect = hover(o, at, *effect) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (painter) IDropTargetHelper_DragEnter(painter, o->window, data, &p, *effect);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE files_move(IDropTarget *t, DWORD keys, POINTL at, DWORD *effect) {
    (void)keys;
    POINT p = {at.x, at.y};
    *effect = hover(&wins[t - takers], at, *effect) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (painter) IDropTargetHelper_DragOver(painter, &p, *effect);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE files_go(IDropTarget *t) {
    (void)t;
    if (painter) IDropTargetHelper_DragLeave(painter);
    forget_files();
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE files_fall(IDropTarget *t, IDataObject *data, DWORD keys, POINTL at, DWORD *effect) {
    (void)keys;
    POINT p = {at.x, at.y};
    *effect = hover(&wins[t - takers], at, *effect) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    if (painter) IDropTargetHelper_Drop(painter, data, &p, *effect);
    BOOL taken = hovers != 0;
    if (taken) tell(&panes[hovers], BD_DROP, BD_DROP_FALLS, 0, hover_x, hover_y);
    hovers = 0;
    forget_files();
    if (taken) SetForegroundWindow(wins[t - takers].window);
    return S_OK;
}

static void await_files(const Win *o) {
    static IDropTargetVtbl how = {taker_is, taker_held, taker_held, files_come, files_move, files_go, files_fall};
    static BOOL begun;
    if (!begun && FAILED(OleInitialize(NULL))) return;
    begun = TRUE;
    if (!painter && FAILED(CoCreateInstance(&CLSID_DragDropHelper, NULL, CLSCTX_INPROC_SERVER, &IID_IDropTargetHelper, (void **)&painter))) painter = NULL;
    IDropTarget *t = &takers[o - wins];
    t->lpVtbl = &how;
    RegisterDragDrop(o->window, t);
}

// ---------------------------------------------------------------- window

static void measure(Win *o) {
    HWND w = o->window;
    RECT r;
    if (IsIconic(w) || !GetClientRect(w, &r)) return;
    InterlockedExchange(&o->room_w, r.right);
    InterlockedExchange(&o->room_h, r.bottom);
    // Full screen has no band: the picture gets everything but what is under it.
    InterlockedExchange(&o->room_top, is_full(w) ? 0 : (LONG)lround(band * unit(o)));
    InterlockedExchange(&o->room_low, (LONG)lround(o->below * unit(o)));
    settle_corner(o);
}

static int frame_of(HWND w) {
    UINT dpi = GetDpiForWindow(w);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// The top edge and the free part of the band do what a title bar does.
static LRESULT hit(const Win *o, HWND w, LRESULT r, LPARAM lp) {
    if (r != HTCLIENT || is_full(w)) return r;
    POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(w, &at);
    double k = unit(o);
    if (at.y < frame_of(w) && !IsZoomed(w)) return at.x < frame_of(w) * 2 ? HTTOPLEFT : at.x >= o->room_w - frame_of(w) * 2 ? HTTOPRIGHT : HTTOP;
    return at.y < band * k && at.x >= o->strip_from * k && at.x < o->room_w - o->strip_to * k ? HTCAPTION : r;
}

static BdPlace wanted, last;
static BOOL wanted_zoomed, last_zoomed;
static Win *awaited; // the next one to open that is not the one with the tabs
static BOOL awaited_by_mouse;

// How far into a new window the mouse is that pulled it out, in points.
#define HOLD_X 140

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
    if (wins[0].window) look(wins[0].window);
    *out = last;
    return last_zoomed ? 2 : last.w > 0;
}

// ---------------------------------------------------------------- back to the tabs

// Windows that are there without being seen.
static BOOL is_seen(HWND w) {
    DWORD cloaked = 0;
    DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    return IsWindowVisible(w) && !IsIconic(w) && !cloaked && !(GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TRANSPARENT);
}

void bd_window_home(uint32_t window, const BdHome *at, const uint8_t *name, size_t len) {
    if (window >= BD_WINDOWS || at->home >= BD_WINDOWS) return;
    Win *o = &wins[window];
    o->home = *at;
    memset(o->called, 0, sizeof o->called);
    // One that is too long for this is too long for the tab as well.
    MultiByteToWideChar(CP_UTF8, 0, (const char *)name, (int)(len < BD_TITLE_MAX - 1 ? len : BD_TITLE_MAX - 1), o->called, BD_TITLE_MAX - 1);
}

// Where the mouse is among the tabs that `moving` belongs to, in points, unless another window lies over them there.
// -1: elsewhere.
static LONG over_tabs(const Win *moving) {
    const Win *tabs = &wins[moving->home.home];
    POINT at, in;
    RECT r;
    if (!moving->home.high || !tabs->window || !is_seen(tabs->window) || !GetCursorPos(&at)) return -1;
    in = at;
    ScreenToClient(tabs->window, &in);
    double x = in.x / unit(tabs), y = in.y / unit(tabs) - moving->home.top;
    if (in.x < 0 || in.x >= tabs->room_w || y < 0 || y >= moving->home.high) return -1;
    if (moving->home.wide && (x < moving->home.left || x >= moving->home.left + (double)moving->home.wide)) return -1;
    for (HWND w = GetTopWindow(NULL); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == moving->window || !is_seen(w) || !GetWindowRect(w, &r) || !PtInRect(&r, at)) continue;
        return w == tabs->window ? (LONG)lround(x) : -1;
    }
    return -1;
}

// Shows which place it would get there. The program stands still while the system moves a window, so it cannot.
static void hold_over(Win *o) {
    LONG x = o == wins ? -1 : over_tabs(o);
    if (x >= 0) o->over = bd_tab_hint(&o->home, o->called, x) + 1;
    else if (o->over) {
        o->over = 0;
        bd_tab_unhint();
    }
}

static void put_down(Win *o) {
    RECT now;
    if (o == wins || !o->moved) return;
    // Escape brings it back to where it was.
    if (GetWindowRect(o->window, &now) && (now.left != o->moved_from.left || now.top != o->moved_from.top)) {
        hold_over(o);
        o->dropped = o->over;
    } else if (o->over) {
        o->over = 0;
        bd_tab_unhint();
    }
}

int32_t bd_window_over(uint32_t window) {
    if (window >= BD_WINDOWS || (!wins[window].over && !wins[window].moves)) return -2;
    return (int32_t)wins[window].over - 1;
}

int32_t bd_window_dropped(uint32_t window) {
    if (window >= BD_WINDOWS) return -1;
    int32_t at = (int32_t)wins[window].dropped - 1;
    wins[window].dropped = 0;
    if (at >= 0) wins[window].over = 0;
    return at;
}

HWND bd_window_at(uint32_t window) { return window < BD_WINDOWS ? wins[window].window : NULL; }

// The system shows how a window closes by itself.
void bd_window_fold(uint32_t window) {
    (void)window;
    bd_tab_unhint();
}

// ---------------------------------------------------------------- the windows

// Nobody sees or hears this one any more.
static void put_away(uint32_t view) {
    if (!view) return;
    if (hovers == view) stop_hovering();
    let_go(&panes[view]);
    InterlockedExchange(&panes[view].at, 0);
    InterlockedExchange(&panes[view].aside, 0);
    AcquireSRWLockExclusive(&panes[view].lock);
    panes[view].laid = FALSE;
    ReleaseSRWLockExclusive(&panes[view].lock);
    hush(view);
}

// The window has closed, or never opened.
static void forget(Win *o) {
    HWND corner = o->corner;
    if (o->window) RevokeDragDrop(o->window);
    for (uint32_t i = 1; i <= BD_VIEWS; i++)
        if (win_with(&panes[i]) == o) put_away(i);
    close_layer(o);
    if (corner) DestroyWindow(corner);
    if (o->over) bd_tab_unhint();
    *o = (Win){0};
}

// ---------------------------------------------------------------- the menus

static const WCHAR TOOLKIT[] = L"BloodUiWindowClass";

// The window of a menu, or else one that is to become one of ours.
static BOOL is_toolkits(HWND w, BOOL menu) {
    WCHAR name[32];
    return GetClassNameW(w, name, 32) && !lstrcmpW(name, TOOLKIT) && !(GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) == !menu;
}

// Those that are open or on their way out. Their windows do not belong to the one they are over as far as Windows knows: it
// would take them away together with that one, and the toolkit would not hear of it.
#define FLOATS 8
static struct {
    uint32_t id;
    HWND window;
    Win *over;
    BdPlace at;
    BOOL open;
} floats[FLOATS];

static BOOL CALLBACK claim(HWND w, LPARAM to) {
    if (!is_toolkits(w, TRUE)) return TRUE;
    for (int i = 0; i < FLOATS; i++)
        if (floats[i].window == w) return TRUE;
    *(HWND *)to = w;
    return FALSE;
}

// The one with that number. The first time that is the one nobody has asked for yet.
static int find_float(uint32_t id) {
    int spare = -1;
    HWND w = NULL;
    for (int i = 0; i < FLOATS; i++) {
        if (floats[i].window && !IsWindow(floats[i].window)) floats[i].window = NULL;
        if (floats[i].window && floats[i].id == id) return i;
        if (!floats[i].window) spare = i;
    }
    if (spare >= 0) EnumThreadWindows(GetCurrentThreadId(), claim, (LPARAM)&w);
    if (!w) return -1;
    ZeroMemory(&floats[spare], sizeof floats[spare]);
    floats[spare].id = id, floats[spare].window = w;
    return spare;
}

// The open menu over a window, which has its keys.
static HWND float_over(const Win *o) {
    for (int i = 0; i < FLOATS; i++)
        if (floats[i].open && floats[i].over == o && IsWindow(floats[i].window)) return floats[i].window;
    return NULL;
}

// A key for a window goes to the menu that is open over it. Shortcuts stay with the window.
static BOOL hand_on(const Win *o, UINT msg, WPARAM wp, LPARAM lp) {
    HWND f = float_over(o);
    if (!f || (msg != WM_KEYDOWN && msg != WM_KEYUP && msg != WM_CHAR) || GetKeyState(VK_CONTROL) < 0) return FALSE;
    SendMessageW(f, msg, wp, lp);
    return TRUE;
}

// The window that one right above `over` goes behind, so that what lies over that one lies over the menu too.
static HWND right_above(HWND over, HWND f) {
    HWND w = over;
    do w = GetWindow(w, GW_HWNDPREV);
    while (w && (w == f || GetWindow(w, GW_OWNER) == over));
    return w && !(GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) ? w : HWND_TOP;
}

static void put_float(int i, BOOL raise) {
    HWND over = floats[i].over->window, after = raise ? right_above(over, floats[i].window) : NULL;
    // Twice, because it may arrive on a screen with another scale, and that changes its place.
    for (int n = 0; n < 2; n++) {
        POINT to = {0, 0};
        double k = unit(floats[i].over);
        ClientToScreen(over, &to);
        SetWindowPos(floats[i].window, after, to.x + (LONG)lround(floats[i].at.x * k), to.y + (LONG)lround(floats[i].at.y * k), 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | (raise ? 0 : SWP_NOZORDER));
    }
}

// That window has moved, or came to the front, or went away or came back.
static void take_along(const Win *o, const WINDOWPOS *to) {
    for (int i = 0; i < FLOATS; i++) {
        HWND f = floats[i].window;
        if (!f || floats[i].over != o || !IsWindow(f)) continue;
        BOOL gone = IsIconic(o->window) || !IsWindowVisible(o->window);
        if (gone == !!IsWindowVisible(f)) ShowWindow(f, gone ? SW_HIDE : SW_SHOWNOACTIVATE);
        if (!gone) put_float(i, !(to->flags & SWP_NOZORDER));
    }
}

uint32_t bd_float_room(uint32_t window, int32_t x, int32_t y, BdPlace *out) {
    Win *o = window < BD_WINDOWS ? &wins[window] : NULL;
    if (!o || !o->window || IsIconic(o->window)) return 0;
    double k = unit(o);
    POINT in = {0, 0};
    ClientToScreen(o->window, &in);
    MONITORINFO on = {.cbSize = sizeof on};
    if (!GetMonitorInfoW(MonitorFromPoint((POINT){in.x + (LONG)lround(x * k), in.y + (LONG)lround(y * k)}, MONITOR_DEFAULTTONEAREST), &on)) return 0;
    // Nothing else is on a screen that the window fills.
    RECT r = is_full(o->window) ? on.rcMonitor : on.rcWork;
    *out = (BdPlace){(int32_t)lround((r.left - in.x) / k), (int32_t)lround((r.top - in.y) / k), (int32_t)((r.right - r.left) / k), (int32_t)((r.bottom - r.top) / k)};
    return 1;
}

uint32_t bd_float(uint32_t id, uint32_t window, const BdPlace *at, uint32_t open) {
    Win *o = window < BD_WINDOWS ? &wins[window] : NULL;
    int i = o && o->window ? find_float(id) : -1;
    if (i < 0) return 0;
    HWND f = floats[i].window;
    BOOL fresh = floats[i].over != o, moves = memcmp(&floats[i].at, at, sizeof *at) != 0;
    floats[i].over = o, floats[i].at = *at;
    // The mouse goes through a window with both of these, also to those of other programs.
    LONG_PTR through = WS_EX_LAYERED | WS_EX_TRANSPARENT, was = GetWindowLongPtrW(f, GWL_EXSTYLE), now = open ? was & ~through : was | through;
    if (was != now) SetWindowLongPtrW(f, GWL_EXSTYLE, now);
    floats[i].open = open != 0;
    // Above that one, and not above other programs.
    if (fresh) SetWindowPos(f, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (fresh || (open && moves)) put_float(i, fresh);
    return 1;
}

static LRESULT CALLBACK ours(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    Win *o = win_of(w);
    if (!o) return CallWindowProcW(theirs, w, msg, wp, lp);
    Pane *p = o->front && !o->covered ? &panes[o->front] : NULL;
    switch (msg) {
        case SHOW:
            for (uint32_t i = 0; i < BD_WINDOWS; i++) bring_forward(&wins[i]);
            return 0;
        case CURSOR: {
            Pane *q = pane_of((uint32_t)wp);
            HCURSOR old = q->cursor;
            q->cursor = (HCURSOR)lp, q->has_cursor = TRUE;
            Win *at = win_with(q);
            if (at && at->front == side_of(q) && !at->covered && at->over_picture && GetForegroundWindow() == at->window) set_cursor(at, q);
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
            if (LOWORD(lp) == HTCLIENT && GetCursorPos(&at) && ScreenToClient(w, &at) && is_first_click(o, at)) return MA_ACTIVATEANDEAT;
            break;
        }
        case WM_NCHITTEST: return hit(o, w, CallWindowProcW(theirs, w, msg, wp, lp), lp);
        case WM_SIZE: case WM_DPICHANGED: {
            LRESULT r = CallWindowProcW(theirs, w, msg, wp, lp);
            measure(o);
            if (!IsIconic(w)) follow_size(o);
            return r;
        }
        case WM_WINDOWPOSCHANGED: {
            LRESULT r = CallWindowProcW(theirs, w, msg, wp, lp);
            take_along(o, (const WINDOWPOS *)lp);
            return r;
        }
        case WM_DISPLAYCHANGE:
            if (o == wins) bd_push(&bd_queues[BD_HOST], (BdEvent){.kind = BD_DISPLAYS}, NULL, 0);
            break;
        case WM_ENTERSIZEMOVE:
            o->moves = TRUE, o->moved = FALSE;
            GetWindowRect(w, &o->moved_from);
            break;
        case WM_MOVING:
            o->moved = TRUE;
            hold_over(o);
            break;
        case WM_EXITSIZEMOVE:
            put_down(o);
            o->moves = FALSE;
            break;
        case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
            if (is_full_key(msg, wp)) {
                if (!(lp & 1 << 30)) toggle_full(o);
                return 0;
            }
            if (hand_on(o, msg, wp, lp)) return 0;
            if (!p || o->typing) break;
            on_key(p, w, msg, wp, lp);
            return 0;
        case WM_CHAR: case WM_SYSCHAR: case WM_DEADCHAR: case WM_SYSDEADCHAR: case WM_UNICHAR:
            if (hand_on(o, msg, wp, lp)) return 0;
            if (!p || o->typing) break;
            return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: case WM_MOUSEMOVE: case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
        case WM_RBUTTONDBLCLK: case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK: case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK:
            if (p && on_mouse(o, p, msg, wp, lp)) return msg >= WM_XBUTTONDOWN && msg <= WM_XBUTTONDBLCLK;
            if (msg == WM_LBUTTONDOWN) o->toolkit_presses = TRUE, o->pressed_at = (POINT){GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, o->pressed_ms = GetMessageTime();
            if (msg == WM_LBUTTONUP) o->toolkit_presses = FALSE;
            break;
        case WM_CAPTURECHANGED:
            o->toolkit_presses = FALSE;
            // Something else took the mouse in the middle of a drag.
            if (p && p->buttons && (HWND)lp != w) let_go(p);
            break;
        case WM_SETCURSOR:
            if (!p || LOWORD(lp) != HTCLIENT || !o->over_picture) break;
            set_cursor(o, p);
            return TRUE;
        case WM_KILLFOCUS:
            if (p) let_go(p);
            break;
        case WM_DESTROY:
            if (o == wins) look(w);
            break;
        case WM_NCDESTROY: {
            LRESULT r = CallWindowProcW(theirs, w, msg, wp, lp);
            forget(o);
            return r;
        }
    }
    return CallWindowProcW(theirs, w, msg, wp, lp);
}

static LONG least(LONG a, LONG b) { return a < b ? a : b; }

// Puts a new window of its own under the mouse, or next to the tabs, where all of it can be seen.
static void place(Win *o) {
    POINT at = {last.x, last.y};
    if (awaited_by_mouse) GetCursorPos(&at);
    MONITORINFO on = {.cbSize = sizeof on};
    if (!GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &on)) return;
    // Twice, because it may arrive on a screen with another scale, and that changes its size.
    for (int i = 0; i < 2; i++) {
        RECT r;
        double k = unit(o);
        GetWindowRect(o->window, &r);
        LONG w = r.right - r.left, h = r.bottom - r.top;
        LONG x = awaited_by_mouse ? at.x - (LONG)fmin(HOLD_X * k, w / 2) : at.x + (LONG)lround(32 * k);
        LONG y = awaited_by_mouse ? at.y - (LONG)lround(band * k / 2) : at.y + (LONG)lround(32 * k);
        x = least(x, on.rcWork.right - w), x = x < on.rcWork.left ? on.rcWork.left : x;
        y = least(y, on.rcWork.bottom - h), y = y < on.rcWork.top ? on.rcWork.top : y;
        SetWindowPos(o->window, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// Takes the toolkit's window over, and its title bar away. The inside stays as large as it was.
static void move_in(Win *o, HWND w) {
    o->window = w;
    RECT all;
    POINT inside = {0, 0};
    GetWindowRect(w, &all);
    ClientToScreen(w, &inside);
    theirs = (WNDPROC)SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)ours);
    int bar = IsIconic(w) || IsZoomed(w) || is_full(w) ? 0 : inside.y - all.top;
    SetWindowPos(w, NULL, 0, 0, all.right - all.left, all.bottom - all.top - bar, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | (bar ? 0 : SWP_NOSIZE));
    // Twice, because it may arrive on a screen with another scale, and that changes its size.
    for (int i = 0; o == wins && i < 2 && wanted.w > 0; i++) SetWindowPos(w, NULL, wanted.x, wanted.y, wanted.w, wanted.h, SWP_NOZORDER | SWP_NOACTIVATE);
    if (o == wins && wanted_zoomed) PostMessageW(w, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
    if (o == wins) wanted.w = 0, wanted_zoomed = FALSE;
    else place(o);
    // The taskbar's picture. scripts/package-windows.ps1 puts it in the program.
    for (int big = ICON_SMALL; big <= ICON_BIG; big++) {
        int size = GetSystemMetricsForDpi(big ? SM_CXICON : SM_CXSMICON, GetDpiForWindow(w));
        HANDLE icon = LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, 0);
        if (icon) SendMessageW(w, WM_SETICON, (WPARAM)big, (LPARAM)icon);
    }
    measure(o);
    await_files(o);
}

// Sees the toolkit's windows right before they appear, so that nobody ever sees their title bar.
static HHOOK waiting;

static LRESULT CALLBACK on_message(int code, WPARAM wp, LPARAM lp) {
    const CWPSTRUCT *m = (const CWPSTRUCT *)lp;
    if (code == HC_ACTION && m->message == WM_SHOWWINDOW && m->wParam && (!wins[0].window || awaited) && is_toolkits(m->hwnd, FALSE) && !win_of(m->hwnd)) {
        Win *o = wins[0].window ? awaited : wins;
        if (o == awaited) awaited = NULL;
        move_in(o, m->hwnd);
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static BOOL CALLBACK find_window(HWND w, LPARAM unused) {
    (void)unused;
    if (is_toolkits(w, FALSE) && IsWindowVisible(w)) move_in(wins, w);
    return !wins[0].window;
}

static void await(void) {
    if (!waiting) waiting = SetWindowsHookExW(WH_CALLWNDPROC, on_message, NULL, GetCurrentThreadId());
}

static BOOL settle_in(Win *o) {
    if (!wins[0].window) {
        await();
        EnumThreadWindows(GetCurrentThreadId(), find_window, 0);
    }
    if (wins[0].window && !awaited && waiting) {
        UnhookWindowsHookEx(waiting);
        waiting = NULL;
    }
    return o->window != NULL;
}

void bd_window_new(uint32_t window, uint32_t at_mouse) {
    if (!window || window >= BD_WINDOWS || !settle_in(wins)) return;
    look(wins[0].window);
    forget(&wins[window]);
    awaited = &wins[window], awaited_by_mouse = at_mouse != 0;
    await();
}

// Takes a view out of any other window, and into this one.
static void take_in(Win *o, uint32_t view) {
    Win *other = win_with(&panes[view]);
    if (other == o) return;
    if (other) {
        put_away(view);
        if (other->front == view) other->front = 0;
        settle_ime(other);
        // One picture cannot be on two layers.
        bring_forward(other);
        settle_corner(other);
    }
    InterlockedExchange(&panes[view].at, (LONG)(o - wins) + 1);
}

int32_t bd_view_show(uint32_t window, uint32_t view, uint32_t under) {
    if (window >= BD_WINDOWS) return 0;
    if (view > BD_VIEWS) view = 0;
    Win *o = &wins[window];
    if (!settle_in(o)) return 0;
    uint32_t before = o->front;
    if (o->covered != (under != 0)) {
        o->covered = under != 0;
        o->over_picture = FALSE;
        if (before && o->covered && hovers == before) stop_hovering();
        if (before && o->covered) let_go(&panes[before]);
    }
    if (before != view) {
        // If it is no longer to be seen next to others, bd_view_lay comes next and puts it away.
        if (before && panes[before].laid) step_aside(before);
        else put_away(before);
        if (view) {
            take_in(o, view);
            InterlockedExchange(&panes[view].aside, 0);
        }
        o->front = view;
        o->over_picture = FALSE;
        o->untouched = TRUE;
        settle_ime(o);
    }
    uint32_t seen = bring_forward(o);
    return view && seen >> (view - 1) & 1;
}

// Called again and again with the same places, which are others once the window is on a screen with another scale.
uint32_t bd_view_lay(uint32_t window, float w, float h, const BdPane *all, size_t n) {
    if (window >= BD_WINDOWS || !settle_in(&wins[window])) return 0;
    Win *o = &wins[window];
    uint32_t some = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t view = all[i].view;
        if (!view || view > BD_VIEWS) continue;
        some |= 1u << view;
        take_in(o, view);
        Pane *p = &panes[view];
        InterlockedExchange(&p->aside, view != o->front);
        p->place = all[i], p->place_w = w, p->place_h = h;
        put_part(o, p);
    }
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        Pane *p = &panes[i];
        if (some >> i & 1 || win_with(p) != o) continue;
        if (i != o->front) put_away(i);
        else if (p->laid) {
            AcquireSRWLockExclusive(&p->lock);
            p->laid = FALSE;
            draw(p);
            ReleaseSRWLockExclusive(&p->lock);
        }
    }
    return bring_forward(o);
}

// The toolkit waits for sockets only.
int32_t bd_view_bell(void) { return -1; }

uint32_t bd_view_picked(uint32_t window) {
    if (window >= BD_WINDOWS) return 0;
    uint32_t view = wins[window].picked;
    wins[window].picked = 0;
    return view;
}

int32_t bd_view_split(uint32_t window, uint32_t below, uint32_t typing) {
    if (window >= BD_WINDOWS || !settle_in(&wins[window])) return -1;
    Win *o = &wins[window];
    if (o->below != below) {
        o->below = below;
        measure(o);
        // Those that share the window are drawn once bd_view_lay gives them other places.
        draw_alone(o);
    }
    // The click came first, and the program is only now told of it.
    BOOL now = typing && !o->taken_back;
    o->taken_back = FALSE;
    if (o->typing == now) return now;
    o->typing = now;
    if (o->front && now) let_go(&panes[o->front]);
    settle_ime(o);
    return now;
}

void bd_view_pick(uint32_t view, uint32_t what, uint32_t value) {
    if (view && view <= BD_VIEWS) tell(&panes[view], BD_MENU, what, value, 0, 0);
}

BOOL bd_view_in_front(uint32_t view) {
    const Win *o = view ? win_with(pane_of(view)) : NULL;
    return o && o->front == view && o->window && GetForegroundWindow() == o->window;
}

int32_t bd_band(uint32_t window, uint32_t height, uint32_t from, uint32_t to) {
    band = height;
    if (window >= BD_WINDOWS) return 0;
    Win *o = &wins[window];
    o->strip_from = from, o->strip_to = to;
    if (!settle_in(o)) return 0;
    measure(o);
    return is_full(o->window);
}

void bd_window(uint32_t window, uint32_t what) {
    if (window >= BD_WINDOWS || !settle_in(&wins[window])) return;
    Win *o = &wins[window];
    HWND w = o->window;
    if (what == BD_RAISE) {
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
    } else if (what == BD_FILL || (what == BD_ZOOM && is_full(w))) toggle_full(o);
    else PostMessageW(w, WM_SYSCOMMAND, what == BD_MINIMIZE ? SC_MINIMIZE : IsZoomed(w) ? SC_RESTORE : SC_MAXIMIZE, 0);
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
    if (p->view.hidden || !wins[0].window) return;
    HCURSOR c = NULL; // none: the remote hides its pointer, so this one hides too
    if (pw && ph && pw <= 256 && ph <= 256 && len >= (size_t)pw * ph * 4) {
        const Win *o = win_with(p);
        double k = unit(o ? o : wins) / (scale ? scale : 1);
        uint32_t w = (uint32_t)fmin(fmax(lround(pw * k), 1), 256), h = (uint32_t)fmin(fmax(lround(ph * k), 1), 256);
        c = make_cursor(rgba, pw, ph, w, h, (hot >> 16) * w / pw, (hot & 0xFFFF) * h / ph);
        if (!c) return;
    }
    post(CURSOR, view, (LPARAM)c);
}
