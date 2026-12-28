// Pictures the video processor cannot make: into HDR video, out of it, and an HDR desktop for those who
// cannot show it. Between the steps a colour is light, where 1 is the white of ordinary windows.
#include "bd_win.h"
#include <d3dcompiler.h>
#include <wchar.h>

static const char SHADERS[] =
    "cbuffer Numbers : register(b0) { float4 from; float4 along; float4 tap; float gain; float coded; float2 none; };\n"
    "Texture2D picture : register(t0);\n"
    "Texture2D tint : register(t1);\n"
    "SamplerState soft : register(s0);\n"
    "struct V { float4 at : SV_Position; float2 uv : TEXCOORD; };\n"
    "V corner(uint i : SV_VertexID) {\n"
    "  float2 c = float2(i & 1, i >> 1);\n"
    "  V v = { float4(c.x * 2 - 1, 1 - c.y * 2, 0, 1), from.xy + c.x * along.xy + c.y * along.zw };\n"
    "  return v;\n"
    "}\n"
    "float3 decoded(float3 c) { return c <= 0.04045 ? c / 12.92 : pow(max(c + 0.055, 0) / 1.055, 2.4); }\n"
    "float3 light(float3 c) { return (coded > 0 ? decoded(c) : c) * gain; }\n"
    // Into the colours of BT.2020 and the PQ curve.
    "float3 bright(float2 uv) {\n"
    "  float3 l = light(picture.SampleLevel(soft, uv, 0).rgb);\n"
    "  l = float3(dot(l, float3(0.627404, 0.329283, 0.043313)), dot(l, float3(0.069097, 0.919540, 0.011362)), dot(l, float3(0.016391, 0.088013, 0.895595)));\n"
    "  float3 y = pow(saturate(l * (WHITE / 10000.0)), 0.1593017578125);\n"
    "  return pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);\n"
    "}\n"
    // Where one pixel takes the place of several, the mean of four points among them.
    "float3 mean(float2 uv) {\n"
    "  [branch] if (!any(tap)) return bright(uv);\n"
    "  return (bright(uv - tap.xy - tap.zw) + bright(uv + tap.xy - tap.zw) + bright(uv - tap.xy + tap.zw) + bright(uv + tap.xy + tap.zw)) / 4;\n"
    "}\n"
    // Ten bits, in the high ones of sixteen.
    "float2 ten(float2 code) { return floor(code + 0.5) * (64 / 65535.0); }\n"
    "float grey(float3 e) { return dot(e, float3(0.2627, 0.6780, 0.0593)); }\n"
    "float luma(V v) : SV_Target { return ten(64 + 876 * grey(mean(v.uv))).x; }\n"
    "float2 chroma(V v) : SV_Target {\n"
    "  float3 e = mean(v.uv);\n"
    "  return ten(512 + 896 * (e.br - grey(e)) / float2(1.8814, 1.4746));\n"
    "}\n"
    // What is brighter than white is white here.
    "float4 plain(V v) : SV_Target {\n"
    "  float3 l = saturate(light(picture.SampleLevel(soft, v.uv, 0).rgb));\n"
    "  return float4(l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1 / 2.4) - 0.055, 1);\n"
    "}\n"
    "float3 video(float2 uv) { return float3(picture.SampleLevel(soft, uv, 0).r, tint.SampleLevel(soft, uv, 0).rg) * (65535 / 64.0); }\n"
    "float4 shown(V v) : SV_Target {\n"
    "  float3 c = any(tap) ? (video(v.uv - tap.xy - tap.zw) + video(v.uv + tap.xy - tap.zw) + video(v.uv - tap.xy + tap.zw) + video(v.uv + tap.xy + tap.zw)) / 4 : video(v.uv);\n"
    "  float y = (c.x - 64) / 876;\n"
    "  float2 k = (c.yz - 512) / 896;\n"
    "  float3 p = pow(saturate(float3(y + 1.4746 * k.y, y - 0.16455 * k.x - 0.57135 * k.y, y + 1.8814 * k.x)), 1 / 78.84375);\n"
    "  float3 l = pow(max(p - 0.8359375, 0) / (18.8515625 - 18.6875 * p), 1 / 0.1593017578125) * (10000.0 / WHITE) * gain;\n"
    "  return float4(dot(l, float3(1.660491, -0.587641, -0.072850)), dot(l, float3(-0.124550, 1.132900, -0.008349)), dot(l, float3(-0.018151, -0.100579, 1.118730)), 1);\n"
    "}\n"
    "float4 stamp(V v) : SV_Target {\n"
    "  float4 c = picture.SampleLevel(soft, v.uv, 0);\n"
    "  return float4(decoded(c.a > 0 ? c.rgb / c.a : 0) * gain * c.a, c.a);\n"
    "}\n";

enum { CORNER, LUMA, CHROMA, PLAIN, SHOWN, STAMP, KINDS };
static ID3DBlob *code[KINDS];

// The compiler is a part of Windows, but not one a program can be linked to.
static BOOL CALLBACK compile(INIT_ONCE *once, void *param, void **result) {
    (void)once, (void)param, (void)result;
    static const char *const NAMES[KINDS] = {"corner", "luma", "chroma", "plain", "shown", "stamp"};
    HMODULE m = LoadLibraryExW(L"d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    pD3DCompile make = m ? (pD3DCompile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    char white[8];
    wsprintfA(white, "%u.0", BD_WHITE);
    const D3D_SHADER_MACRO macros[] = {{"WHITE", white}, {NULL, NULL}};
    for (int i = 0; make && i < KINDS; i++)
        if (FAILED(make(SHADERS, sizeof SHADERS - 1, NULL, macros, NULL, NAMES[i], i == CORNER ? "vs_5_0" : "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code[i], NULL))) code[i] = NULL;
    return TRUE;
}

typedef struct {
    float from[4], along[4], tap[4], gain, coded, none[2];
} Numbers;

void bd_close_paint(BdPaint *p) {
    DROP(p->corner);
    for (int i = 0; i < KINDS; i++) DROP(p->kinds[i]);
    DROP(p->soft);
    DROP(p->over);
    DROP(p->both_sides);
    DROP(p->numbers);
    DROP(p->copy);
    *p = (BdPaint){0};
}

static BOOL open_paint(BdGpu *g, BdPaint *p) {
    if (p->numbers) return TRUE;
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, compile, NULL, NULL);
    BOOL ok = TRUE;
    for (int i = 0; i < KINDS; i++) ok = ok && code[i];
    ok = ok && SUCCEEDED(ID3D11Device_CreateVertexShader(g->device, ID3D10Blob_GetBufferPointer(code[CORNER]), ID3D10Blob_GetBufferSize(code[CORNER]), NULL, &p->corner));
    for (int i = LUMA; ok && i < KINDS; i++) ok = SUCCEEDED(ID3D11Device_CreatePixelShader(g->device, ID3D10Blob_GetBufferPointer(code[i]), ID3D10Blob_GetBufferSize(code[i]), NULL, &p->kinds[i]));
    D3D11_SAMPLER_DESC s = {.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, .MaxLOD = D3D11_FLOAT32_MAX};
    D3D11_BLEND_DESC b = {.RenderTarget = {{TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL}}};
    D3D11_RASTERIZER_DESC r = {.FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = TRUE};
    D3D11_BUFFER_DESC n = {.ByteWidth = sizeof(Numbers), .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
    ok = ok && SUCCEEDED(ID3D11Device_CreateSamplerState(g->device, &s, &p->soft)) && SUCCEEDED(ID3D11Device_CreateBlendState(g->device, &b, &p->over))
        && SUCCEEDED(ID3D11Device_CreateRasterizerState(g->device, &r, &p->both_sides)) && SUCCEEDED(ID3D11Device_CreateBuffer(g->device, &n, NULL, &p->numbers));
    if (!ok) bd_close_paint(p);
    return ok;
}

// What a pixel shader reads, and how it lies in `to`.
typedef struct {
    ID3D11Texture2D *from;
    DXGI_FORMAT first, second; // of its parts, for video
    RECT part;
    DXGI_MODE_ROTATION turn;
    float gain;
    BOOL coded;                // its numbers are on the curve of sRGB
} Input;

static BOOL draw(BdGpu *g, BdPaint *p, int kind, const Input *in, ID3D11Texture2D *to, DXGI_FORMAT format, D3D11_VIEWPORT at, BOOL clear) {
    ID3D11DeviceContext *c = g->context;
    static ID3D11ShaderResourceView *const NOTHING[2];
    static const float BLACK[] = {0, 0, 0, 1};
    ID3D11ShaderResourceView *views[2] = {NULL, NULL};
    ID3D11RenderTargetView *onto = NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(in->from, &d);
    D3D11_RENDER_TARGET_VIEW_DESC t = {.Format = format, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D};
    D3D11_SHADER_RESOURCE_VIEW_DESC v = {.Format = in->first, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D = {.MipLevels = 1}};
    BOOL ok = SUCCEEDED(ID3D11Device_CreateRenderTargetView(g->device, (ID3D11Resource *)to, &t, &onto)) && SUCCEEDED(ID3D11Device_CreateShaderResourceView(g->device, (ID3D11Resource *)in->from, &v, &views[0]));
    v.Format = in->second;
    if (ok && in->second) ok = SUCCEEDED(ID3D11Device_CreateShaderResourceView(g->device, (ID3D11Resource *)in->from, &v, &views[1]));
    if (ok) {
        float x = (float)in->part.left / (float)d.Width, y = (float)in->part.top / (float)d.Height, w = (float)(in->part.right - in->part.left) / (float)d.Width, h = (float)(in->part.bottom - in->part.top) / (float)d.Height;
        Numbers n = {{x, y}, {w, 0, 0, h}, {0}, in->gain, in->coded, {0}};
        // Where the corners of the target come from when the picture lies on its side.
        if (in->turn == DXGI_MODE_ROTATION_ROTATE90) n = (Numbers){{x, y + h}, {0, -h, w, 0}, {0}, in->gain, in->coded, {0}};
        if (in->turn == DXGI_MODE_ROTATION_ROTATE180) n = (Numbers){{x + w, y + h}, {-w, 0, 0, -h}, {0}, in->gain, in->coded, {0}};
        if (in->turn == DXGI_MODE_ROTATION_ROTATE270) n = (Numbers){{x + w, y}, {0, h, -w, 0}, {0}, in->gain, in->coded, {0}};
        // How many pixels of the picture one of the target covers, and how far apart to look among them.
        float across = (fabsf(n.along[0]) * (float)d.Width + fabsf(n.along[1]) * (float)d.Height) / at.Width, down = (fabsf(n.along[2]) * (float)d.Width + fabsf(n.along[3]) * (float)d.Height) / at.Height;
        float kx = across > 1.001f ? (1 - 1 / across) / 2 / at.Width : 0, ky = down > 1.001f ? (1 - 1 / down) / 2 / at.Height : 0;
        n.tap[0] = n.along[0] * kx, n.tap[1] = n.along[1] * kx, n.tap[2] = n.along[2] * ky, n.tap[3] = n.along[3] * ky;
        ID3D11Multithread *alone = NULL;
        if (SUCCEEDED(ID3D11DeviceContext_QueryInterface(c, &IID_ID3D11Multithread, (void **)&alone))) ID3D11Multithread_Enter(alone);
        ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)p->numbers, 0, NULL, &n, 0, 0);
        ID3D11DeviceContext_OMSetRenderTargets(c, 1, &onto, NULL);
        ID3D11DeviceContext_OMSetBlendState(c, kind == STAMP ? p->over : NULL, NULL, 0xFFFFFFFF);
        if (clear) ID3D11DeviceContext_ClearRenderTargetView(c, onto, BLACK);
        ID3D11DeviceContext_RSSetViewports(c, 1, &at);
        ID3D11DeviceContext_RSSetState(c, p->both_sides);
        ID3D11DeviceContext_IASetInputLayout(c, NULL);
        ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ID3D11DeviceContext_VSSetShader(c, p->corner, NULL, 0);
        ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &p->numbers);
        ID3D11DeviceContext_PSSetShader(c, p->kinds[kind], NULL, 0);
        ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &p->numbers);
        ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &p->soft);
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, views);
        ID3D11DeviceContext_Draw(c, 4, 0);
        // An encoder is about to read what was drawn, and the next picture goes where this one came from.
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, NOTHING);
        ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
        if (alone) ID3D11Multithread_Leave(alone);
        DROP(alone);
    }
    DROP(views[1]);
    DROP(views[0]);
    DROP(onto);
    return ok;
}

static Input all_of(ID3D11Texture2D *from, float white) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(from, &d);
    // Windows counts light in steps of 80 nits.
    BOOL deep = d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    return (Input){.from = from, .first = d.Format, .part = {0, 0, (LONG)d.Width, (LONG)d.Height}, .gain = deep ? 80 / white : 1, .coded = !deep};
}

static D3D11_VIEWPORT size_of(ID3D11Texture2D *t) {
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(t, &d);
    return (D3D11_VIEWPORT){0, 0, (float)d.Width, (float)d.Height, 0, 1};
}

int bd_to_hdr(BdGpu *g, BdPaint *p, ID3D11Texture2D *from, float white, DXGI_MODE_ROTATION turn, ID3D11Texture2D *to) {
    if (!open_paint(g, p)) return 0;
    Input in = all_of(from, white);
    in.turn = turn;
    D3D11_VIEWPORT whole = size_of(to), half = {0, 0, whole.Width / 2, whole.Height / 2, 0, 1};
    return draw(g, p, LUMA, &in, to, DXGI_FORMAT_R16_UNORM, whole, FALSE) && draw(g, p, CHROMA, &in, to, DXGI_FORMAT_R16G16_UNORM, half, FALSE);
}

int bd_to_sdr(BdGpu *g, BdPaint *p, ID3D11Texture2D *from, float white, ID3D11Texture2D *to) {
    if (!open_paint(g, p)) return 0;
    Input in = all_of(from, white);
    return draw(g, p, PLAIN, &in, to, DXGI_FORMAT_B8G8R8A8_UNORM, size_of(to), FALSE);
}

int bd_from_hdr(BdGpu *g, BdPaint *p, const BdPicture *q, float white) {
    if (!open_paint(g, p)) return 0;
    D3D11_TEXTURE2D_DESC d, have = {0};
    ID3D11Texture2D_GetDesc(q->from, &d);
    if (d.Format != DXGI_FORMAT_P010) return 0;
    // Shaders may not read what a decoder writes.
    if (p->copy) ID3D11Texture2D_GetDesc(p->copy, &have);
    if (have.Width != d.Width || have.Height != d.Height) {
        DROP(p->copy);
        D3D11_TEXTURE2D_DESC own = {.Width = d.Width, .Height = d.Height, .MipLevels = 1, .ArraySize = 1, .Format = d.Format, .SampleDesc = {.Count = 1}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
        if (FAILED(ID3D11Device_CreateTexture2D(g->device, &own, NULL, &p->copy))) {
            p->copy = NULL;
            return 0;
        }
    }
    ID3D11DeviceContext_CopySubresourceRegion(g->context, (ID3D11Resource *)p->copy, 0, 0, 0, 0, (ID3D11Resource *)q->from, q->slice, NULL);
    Input in = {.from = p->copy, .first = DXGI_FORMAT_R16_UNORM, .second = DXGI_FORMAT_R16G16_UNORM, .part = q->part, .gain = white / 80};
    D3D11_VIEWPORT at = {(float)q->place.left, (float)q->place.top, (float)(q->place.right - q->place.left), (float)(q->place.bottom - q->place.top), 0, 1};
    return draw(g, p, SHOWN, &in, q->to, DXGI_FORMAT_R16G16B16A16_FLOAT, at, TRUE);
}

int bd_stamp(BdGpu *g, BdPaint *p, const uint8_t *rgba, uint32_t w, uint32_t h, int x, int y, float white, ID3D11Texture2D *to) {
    if (!open_paint(g, p)) return 0;
    D3D11_TEXTURE2D_DESC d = {.Width = w, .Height = h, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {.Count = 1}, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    D3D11_SUBRESOURCE_DATA data = {rgba, w * 4, 0};
    ID3D11Texture2D *t = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g->device, &d, &data, &t))) return 0;
    Input in = {.from = t, .first = d.Format, .part = {0, 0, (LONG)w, (LONG)h}, .gain = white / 80};
    int ok = draw(g, p, STAMP, &in, to, DXGI_FORMAT_R16G16B16A16_FLOAT, (D3D11_VIEWPORT){(float)x, (float)y, (float)w, (float)h, 0, 1}, FALSE);
    DROP(t);
    return ok;
}

// ---------------------------------------------------------------- white

float bd_white(const WCHAR *display) {
    // The headers of some toolchains lack it.
    struct {
        DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        ULONG level; // in thousandths of 80 nits
    } w = {.header = {.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)11, .size = sizeof w}};
    UINT32 n = 0, k = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &n, &k) != ERROR_SUCCESS || !n) return 80;
    DISPLAYCONFIG_PATH_INFO *paths = calloc(n, sizeof *paths);
    DISPLAYCONFIG_MODE_INFO *modes = calloc(k ? k : 1, sizeof *modes);
    if (!paths || !modes || QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &n, paths, &k, modes, NULL) != ERROR_SUCCESS) n = 0;
    for (UINT32 i = 0; !w.level && i < n; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME s = {.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof s, paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id}};
        if (DisplayConfigGetDeviceInfo(&s.header) != ERROR_SUCCESS || wcscmp(s.viewGdiDeviceName, display)) continue;
        w.header.adapterId = paths[i].targetInfo.adapterId, w.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&w.header) != ERROR_SUCCESS) w.level = 0;
    }
    free(paths);
    free(modes);
    return w.level >= 1000 && w.level <= 50000 ? (float)w.level * 80 / 1000 : 80;
}
