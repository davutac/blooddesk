// What the Windows files share: a video-capable GPU device, and turning one picture into another on it.
#pragma once
#include "../bd_queue.h"
#include <objbase.h>
#include <math.h>
#include <initguid.h> // the GUIDs below are defined, not just declared
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <icodecapi.h>

#define DROP(p) ((p) ? ((void)(p)->lpVtbl->Release(p), (p) = NULL) : NULL)

typedef struct {
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    ID3D11VideoDevice *video;
    ID3D11VideoContext *blits;
    IMFDXGIDeviceManager *manager;
} BdGpu;

// Scales, turns and converts pictures of one size to another. Made again whenever a size changes.
typedef struct {
    ID3D11VideoProcessorEnumerator *about;
    ID3D11VideoProcessor *unit;
    UINT in_w, in_h, out_w, out_h;
} BdBlit;

typedef struct {
    ID3D11Texture2D *from;
    UINT slice;
    RECT part;                 // what to take of it
    int from_rgb, from_full;   // sRGB or BT.709, and its range
    DXGI_MODE_ROTATION turn;
    ID3D11Texture2D *to;
    RECT place;                // where to put it. The rest becomes black
    int to_rgb;
} BdPicture;

// All in host_win.c.
int bd_start_media(void);
int bd_open_gpu(BdGpu *g, IDXGIAdapter *on); // NULL: the default one
void bd_close_gpu(BdGpu *g);
int bd_blit(BdGpu *g, BdBlit *b, const BdPicture *p);
void bd_close_blit(BdBlit *b);
uint32_t bd_us(int64_t ticks);               // performance counter ticks on bd_clock_us's clock
int bd_is_softened(uint32_t what);           // bd_soften was asked for that

// In paint_win.c, with shaders: what the video processor does wrongly or not at all.
typedef struct {
    ID3D11VertexShader *corner;
    ID3D11PixelShader *kinds[6];
    ID3D11SamplerState *soft;
    ID3D11BlendState *over;
    ID3D11RasterizerState *both_sides;
    ID3D11Buffer *numbers;
    ID3D11Texture2D *copy;
} BdPaint;

// Between a desktop and HDR video (P010) as bd.h describes it. An HDR desktop is in half floats, where its
// `white` is that of ordinary windows on that display, in nits. One of eight bits has no use for it.
int bd_to_hdr(BdGpu *g, BdPaint *p, ID3D11Texture2D *from, float white, DXGI_MODE_ROTATION turn, ID3D11Texture2D *to);
int bd_from_hdr(BdGpu *g, BdPaint *p, const BdPicture *q, float white); // onto a desktop with that white
int bd_to_sdr(BdGpu *g, BdPaint *p, ID3D11Texture2D *from, float white, ID3D11Texture2D *to); // an HDR desktop in eight bits, of the same size
int bd_stamp(BdGpu *g, BdPaint *p, const uint8_t *rgba, uint32_t w, uint32_t h, int x, int y, float white, ID3D11Texture2D *to); // a pointer onto an HDR desktop
void bd_close_paint(BdPaint *p);
float bd_white(const WCHAR *display);        // by its device name

// Shared mode sound at 48 kHz, stereo, 16 bit. `loop`: what the computer plays, instead of playing.
struct IAudioClient;
struct IAudioClient *bd_open_sound(HANDLE turn, int loop, WCHAR *id, size_t id_len);
int bd_sound_moved(const WCHAR *id);         // the default device is another one by now
extern const GUID BD_IID_RENDER, BD_IID_CAPTURE;
