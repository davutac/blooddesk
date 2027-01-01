// macOS viewer: VideoToolbox -> Metal, inside the window the toolkit made; keyboard and mouse, sound.
#import "../bd_bits.h"
#import "../bd_corner.h"
#import "../bd_keys.h"
#import "../bd_layout.h"
#import "../bd_queue.h"
#import "../bd_sound.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreMedia/CoreMedia.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <VideoToolbox/VideoToolbox.h>
#import <notify.h>
#import <objc/runtime.h>

@interface BdCanvas : NSView
@end

// One remote screen. Its session's thread opens, feeds and closes it; `drawing` draws it; the main
// thread moves its canvas about.
typedef struct {
    BdView view;
    uint32_t at;              // atomic, written by the main thread. The window it is in front of, and one more. 0: none
    int laid;                 // atomic, written by the main thread. It shares the window with others
    int aside;                // atomic, written by the main thread. Another one of those is in front, so it makes no sound
    int counting;             // atomic. The numbers over the picture need BD_SHOWN
    uint32_t allowed;
    pthread_mutex_t lock;     // guards the picture
    CVPixelBufferRef picture;
    uint32_t picture_ts, picture_at; // when it was made there, and decoded here
    BOOL picture_hdr;
    double picture_w, picture_h;
    BOOL cleared;             // the last picture was taken away, so without one there is black
    int draw_pending;         // atomic
    CAMetalLayer *layer;      // only `drawing` uses it, and the next
    int crowded;              // how many pictures in a row had to wait for a surface
    VTDecompressionSessionRef decoder;
    BOOL decodes_hdr;
    CMVideoFormatDescriptionRef format;
    // Main thread.
    BdCanvas *canvas;
    NSCursor *cursor;
    double mouse_x, mouse_y;  // in the layer's pixels
    BOOL held[256];
    uint32_t buttons;         // those the remote computer knows to be down
    BOOL drops;               // files hang from the mouse over the picture, and their paths were told
} Pane;

static Pane panes[BD_VIEWS + 1] = {[0 ... BD_VIEWS] = {.lock = PTHREAD_MUTEX_INITIALIZER}};

static Pane *pane_of(uint32_t view) { return &panes[view && view <= BD_VIEWS ? view : 0]; }
static uint32_t side_of(const Pane *p) { return (uint32_t)(p - panes); }
static BOOL is_front(const Pane *p) { return __atomic_load_n(&p->at, __ATOMIC_ACQUIRE) != 0; }

static BOOL is_laid(const Pane *p) { return __atomic_load_n(&p->laid, __ATOMIC_ACQUIRE) != 0; }
static BOOL is_heard(const Pane *p) { return is_front(p) && !__atomic_load_n(&p->aside, __ATOMIC_ACQUIRE); }

static BOOL is_measured(Pane *p) { return p->view.measure || __atomic_load_n(&p->counting, __ATOMIC_RELAXED); }

static void tell(Pane *p, uint32_t kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    bd_push(&bd_queues[side_of(p)], (BdEvent){.kind = kind, .a = a, .b = b, .c = c, .d = d}, NULL, 0);
}

// ---------------------------------------------------------------- picture

static dispatch_queue_t drawing;
static id<MTLDevice> gpu;
static id<MTLCommandQueue> commands;
static id<MTLRenderPipelineState> pipeline, hdr_pipeline;
static CVMetalTextureCacheRef textures;

static NSString *const SHADER = @"#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct V { float4 at [[position]]; float2 uv; };\n"
    "struct U { float4 rect; float4 range; float4 taps; };\n"
    "vertex V vs(uint i [[vertex_id]], constant U &u [[buffer(0)]]) {\n"
    "  float2 c = float2(i & 1, i >> 1);\n"
    "  return { float4(mix(u.rect.xy, u.rect.zw, c), 0, 1), c };\n"
    "}\n"
    // Brightness and colours. Where one pixel takes the place of many, the mean of several points among them: `taps` has how
    // many there are each way, and how far it is from one to the next.
    "float3 seen(float2 uv, constant U &u, texture2d<float> luma, texture2d<float> chroma) {\n"
    "  constexpr sampler s(filter::linear, address::clamp_to_edge);\n"
    "  int n = int(u.taps.x);\n"
    "  float3 all = 0;\n"
    "  for (int j = 0; j < n; j++) for (int i = 0; i < n; i++) {\n"
    "    float2 at = uv + (float2(i, j) - (n - 1) * 0.5) * u.taps.yz;\n"
    "    all += float3(luma.sample(s, at).r, chroma.sample(s, at).rg);\n"
    "  }\n"
    "  return all / (n * n);\n"
    "}\n"
    "fragment float4 fs(V v [[stage_in]], constant U &u [[buffer(0)]], texture2d<float> luma [[texture(0)]], texture2d<float> chroma [[texture(1)]]) {\n"
    "  float3 p = seen(v.uv, u, luma, chroma);\n"
    "  float y = (p.x - u.range.x) * u.range.y;\n"
    "  float2 c = (p.yz - u.range.z) * u.range.w;\n"
    "  return float4(y + 1.5748 * c.y, y - 0.1873 * c.x - 0.4681 * c.y, y + 1.8556 * c.x, 1);\n"
    "}\n"
    // The colours of BT.2100 (PQ), as light in the colours of sRGB: 1 is the white of ordinary windows, and
    // what is outside those colours is negative.
    "fragment float4 fs_hdr(V v [[stage_in]], constant U &u [[buffer(0)]], texture2d<float> luma [[texture(0)]], texture2d<float> chroma [[texture(1)]]) {\n"
    "  float3 p = seen(v.uv, u, luma, chroma);\n"
    "  float y = (p.x - u.range.x) * u.range.y;\n"
    "  float2 c = (p.yz - u.range.z) * u.range.w;\n"
    "  float3 e = saturate(float3(y + 1.4746 * c.y, y - 0.16455 * c.x - 0.57135 * c.y, y + 1.8814 * c.x));\n"
    "  float3 q = pow(e, 1 / 78.84375);\n"
    "  float3 l = pow(max(q - 0.8359375, 0) / (18.8515625 - 18.6875 * q), 1 / 0.1593017578125) * (10000.0 / WHITE);\n"
    "  return float4(dot(l, float3(1.660491, -0.587641, -0.072850)), dot(l, float3(-0.124550, 1.132900, -0.008349)), dot(l, float3(-0.018151, -0.100579, 1.118730)), 1);\n"
    "}\n";

static id<MTLRenderPipelineState> make_pipeline(id<MTLLibrary> lib, NSString *fragment, MTLPixelFormat f) {
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [lib newFunctionWithName:@"vs"];
    d.fragmentFunction = [lib newFunctionWithName:fragment];
    d.colorAttachments[0].pixelFormat = f;
    return [gpu newRenderPipelineStateWithDescriptor:d error:nil];
}

static BOOL open_gpu(void) {
    gpu = MTLCreateSystemDefaultDevice();
    if (!gpu) return NO;
    commands = [gpu newCommandQueue];
    MTLCompileOptions *how = [MTLCompileOptions new];
    how.preprocessorMacros = @{@"WHITE" : @(BD_WHITE)};
    id<MTLLibrary> lib = [gpu newLibraryWithSource:SHADER options:how error:nil];
    pipeline = make_pipeline(lib, @"fs", MTLPixelFormatBGRA8Unorm);
    hdr_pipeline = make_pipeline(lib, @"fs_hdr", MTLPixelFormatRGBA16Float);
    CVMetalTextureCacheCreate(NULL, NULL, gpu, NULL, &textures);
    drawing = dispatch_queue_create("blooddesk.draw", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
    return pipeline && hdr_pipeline && textures;
}

static id<MTLTexture> plane(CVPixelBufferRef p, size_t i, MTLPixelFormat f, CVMetalTextureRef *hold) {
    *hold = NULL;
    CVMetalTextureCacheCreateTextureFromImage(NULL, textures, p, NULL, f, CVPixelBufferGetWidthOfPlane(p, i), CVPixelBufferGetHeightOfPlane(p, i), i, hold);
    return *hold ? CVMetalTextureGetTexture(*hold) : nil;
}

// Bright pictures need a layer that goes beyond white. The system then gives the screen room for them, and
// takes the light for that from nothing else.
static void suit_layer(CAMetalLayer *layer, BOOL hdr) {
    MTLPixelFormat f = hdr ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm;
    if (layer.pixelFormat == f) return;
    [CATransaction begin];
    CATransaction.disableActions = YES;
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(hdr ? kCGColorSpaceExtendedLinearSRGB : kCGColorSpaceSRGB);
    layer.pixelFormat = f;
    layer.colorspace = rgb;
    layer.wantsExtendedDynamicRangeContent = hdr;
    CGColorSpaceRelease(rgb);
    [CATransaction commit];
}

// One of several has no room for a percentage: all of it is there to be seen.
static uint32_t scale_of(const Pane *v) { return v->view.scale >= 10 && is_laid(v) ? BD_FIT : v->view.scale; }

static BdRect rect_in(const Pane *v, CGSize s) { return bd_layout(scale_of(v), s.width, s.height, v->picture_w, v->picture_h, v->mouse_x, v->mouse_y); }

// Draws a picture into `r` of a texture. `hold` has to be let go once the graphics chip is done.
static BOOL put_picture(id<MTLCommandBuffer> cb, id<MTLTexture> to, CVPixelBufferRef p, BOOL hdr, BdRect r, int taps, CVMetalTextureRef hold[2]) {
    OSType f = CVPixelBufferGetPixelFormatType(p);
    BOOL ten = f == kCVPixelFormatType_422YpCbCr10BiPlanarVideoRange || f == kCVPixelFormatType_422YpCbCr10BiPlanarFullRange || f == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange || f == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    BOOL full = f == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange || f == kCVPixelFormatType_422YpCbCr10BiPlanarFullRange || f == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    id<MTLTexture> y = plane(p, 0, ten ? MTLPixelFormatR16Unorm : MTLPixelFormatR8Unorm, &hold[0]);
    id<MTLTexture> c = plane(p, 1, ten ? MTLPixelFormatRG16Unorm : MTLPixelFormatRG8Unorm, &hold[1]);
    if (!to || !y || !c) return NO;
    // Ten bit samples sit in the high bits of sixteen.
    float unit = ten ? 65535.f / 64.f / 1023.f : 1.f, top = ten ? 1023.f : 255.f, step = ten ? 4.f : 1.f, w = to.width, h = to.height;
    struct {
        float rect[4], range[4], taps[4];
    } u = {{(float)(r.x / w * 2 - 1), (float)(1 - r.y / h * 2), (float)((r.x + r.w) / w * 2 - 1), (float)(1 - (r.y + r.h) / h * 2)},
           {full ? 0 : 16 * step / top / unit, full ? unit : unit * top / (219 * step), 128 * step / top / unit, full ? unit : unit * top / (224 * step)},
           {(float)taps, (float)(1 / fmax(r.w * taps, 1)), (float)(1 / fmax(r.h * taps, 1)), 0}};
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor new];
    pass.colorAttachments[0].texture = to;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass];
    [e setRenderPipelineState:hdr ? hdr_pipeline : pipeline];
    [e setVertexBytes:&u length:sizeof u atIndex:0];
    [e setFragmentBytes:&u length:sizeof u atIndex:0];
    [e setFragmentTexture:y atIndex:0];
    [e setFragmentTexture:c atIndex:1];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [e endEncoding];
    return YES;
}

static void draw_soon(Pane *v);

// Pictures come as fast as the screen shows them, so a queue in front of it, once there, would stay for good.
// Leaving one picture out empties it. If no other follows, this one is drawn after all.
static void leave_out(Pane *v, uint32_t ts) {
    v->crowded = 0;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 12 * NSEC_PER_MSEC), drawing, ^{
        pthread_mutex_lock(&v->lock);
        BOOL last = v->picture && v->picture_ts == ts;
        pthread_mutex_unlock(&v->lock);
        if (last) draw_soon(v);
    });
}

static void draw_black(CAMetalLayer *layer) {
    CGSize size = layer.drawableSize;
    id<CAMetalDrawable> d = size.width > 0 ? [layer nextDrawable] : nil;
    if (!d) return;
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor new];
    pass.colorAttachments[0].texture = d.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLCommandBuffer> cb = [commands commandBuffer];
    [[cb renderCommandEncoderWithDescriptor:pass] endEncoding];
    [cb presentDrawable:d];
    [cb commit];
}

static void draw_now(Pane *v) {
    CAMetalLayer *layer = v->layer;
    if (!layer) return;
    pthread_mutex_lock(&v->lock);
    BOOL any = v->picture != NULL, hdr = v->picture_hdr, black = !any && v->cleared;
    uint32_t ts = v->picture_ts;
    pthread_mutex_unlock(&v->lock);
    if (black) draw_black(layer);
    if (!any) return;
    if (v->crowded > 1) return leave_out(v, ts);
    suit_layer(layer, hdr);
    CGSize size = layer.drawableSize;
    // This may wait for the screen, so what to draw is only decided afterwards: the newest there is by then.
    uint32_t asked = bd_clock_us();
    id<CAMetalDrawable> d = size.width > 0 ? [layer nextDrawable] : nil;
    v->crowded = bd_clock_us() - asked > 1500 ? v->crowded + 1 : 0;
    pthread_mutex_lock(&v->lock);
    CVPixelBufferRef p = v->picture && v->picture_hdr == hdr ? CVPixelBufferRetain(v->picture) : NULL;
    uint32_t decoded = v->picture_at;
    ts = v->picture_ts;
    pthread_mutex_unlock(&v->lock);
    if (!p) return;
    id<MTLCommandBuffer> cb = [commands commandBuffer];
    CVMetalTextureRef hold[2] = {NULL, NULL};
    BdRect r = rect_in(v, size);
    // Next to others it may be a small part of its size, and text would fall apart.
    int taps = is_laid(v) ? (int)fmin(fmax(ceil((double)CVPixelBufferGetWidth(p) / fmax(r.w, 1) / 2), 1), 4) : 1;
    BOOL drawn = d && put_picture(cb, d.texture, p, hdr, r, taps, hold);
    CVMetalTextureRef y = hold[0], c = hold[1];
    if (!drawn) {
        if (y) CFRelease(y);
        if (c) CFRelease(c);
        CVPixelBufferRelease(p);
        return;
    }
    if (is_measured(v)) {
        [d addPresentedHandler:^(id<MTLDrawable> shown) {
            uint32_t at = shown.presentedTime > 0 ? (uint32_t)(uint64_t)(shown.presentedTime * 1e6) : 0;
            bd_push(&bd_queues[side_of(v)], (BdEvent){.kind = BD_SHOWN, .ts = ts, .a = decoded, .b = at}, NULL, 0);
        }];
    }
    [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
        CFRelease(y);
        CFRelease(c);
        CVPixelBufferRelease(p);
    }];
    [cb presentDrawable:d];
    [cb commit];
}

static void draw_soon(Pane *v) {
    // Nobody sees the others. They draw their latest picture when they come to the front.
    if (v->view.hidden || !is_front(v) || __atomic_exchange_n(&v->draw_pending, 1, __ATOMIC_ACQ_REL)) return;
    dispatch_async(drawing, ^{
        __atomic_store_n(&v->draw_pending, 0, __ATOMIC_RELEASE);
        @autoreleasepool {
            draw_now(v);
        }
    });
}

// ---------------------------------------------------------------- decoder

static void refit(Pane *v);

static void on_decoded(void *ctx, void *src, OSStatus status, VTDecodeInfoFlags flags, CVImageBufferRef img, CMTime pts, CMTime dur) {
    Pane *v = ctx;
    if (status || !img) {
        if (!(flags & kVTDecodeInfo_FrameDropped)) tell(v, BD_DECODE_FAILED, 0, 0, 0, 0);
        return;
    }
    uint32_t ts = (uint32_t)(uintptr_t)src;
    BOOL hdr = (uintptr_t)src >> 32 != 0;
    uint32_t at = bd_clock_us();
    double w = (double)CVPixelBufferGetWidth(img), h = (double)CVPixelBufferGetHeight(img);
    pthread_mutex_lock(&v->lock);
    if (v->picture) CVPixelBufferRelease(v->picture);
    v->picture = CVPixelBufferRetain(img);
    v->picture_ts = ts, v->picture_at = at;
    v->picture_hdr = hdr;
    BOOL resized = w != v->picture_w || h != v->picture_h;
    v->picture_w = w, v->picture_h = h;
    pthread_mutex_unlock(&v->lock);
    if (v->view.hidden && is_measured(v)) bd_push(&bd_queues[side_of(v)], (BdEvent){.kind = BD_SHOWN, .ts = ts, .a = at}, NULL, 0);
    if (resized) refit(v);
    draw_soon(v);
}

static void close_decoder(Pane *v) {
    if (!v->decoder) return;
    // Waits for frames still inside, whose callbacks use the pane.
    VTDecompressionSessionWaitForAsynchronousFrames(v->decoder);
    VTDecompressionSessionInvalidate(v->decoder);
    CFRelease(v->decoder);
    v->decoder = NULL;
}

static BOOL use_format(Pane *v, CMVideoFormatDescriptionRef f, BOOL hdr) {
    if (!f) return NO;
    if (v->decoder && v->decodes_hdr == hdr && VTDecompressionSessionCanAcceptFormatDescription(v->decoder, f)) {
        if (v->format) CFRelease(v->format);
        v->format = f;
        return YES;
    }
    close_decoder(v);
    if (v->format) CFRelease(v->format);
    v->format = f;
    v->decodes_hdr = hdr;
    NSDictionary *spec = @{(id)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder : @YES};
    NSDictionary *want = @{
        // Eight bits would do for the system, but not for HDR.
        (id)kCVPixelBufferPixelFormatTypeKey : hdr ? @[ @(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange) ] : @[
            @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange), @(kCVPixelFormatType_420YpCbCr8BiPlanarFullRange), @(kCVPixelFormatType_422YpCbCr10BiPlanarVideoRange),
            @(kCVPixelFormatType_422YpCbCr10BiPlanarFullRange), @(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange)
        ],
        (id)kCVPixelBufferMetalCompatibilityKey : @YES
    };
    VTDecompressionOutputCallbackRecord cb = {on_decoded, v};
    OSStatus s = VTDecompressionSessionCreate(NULL, f, (__bridge CFDictionaryRef)spec, (__bridge CFDictionaryRef)want, &cb, &v->decoder);
    (void)spec.count, (void)want.count;
    if (s) {
        v->decoder = NULL;
        return NO;
    }
    VTSessionSetProperty(v->decoder, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
    return YES;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// Splits off the parameter sets in front of a key frame, with what some encoders say before them. Blood already
// checked every length.
static size_t take_sets(const uint8_t *data, size_t len, BOOL h264, CMVideoFormatDescriptionRef *f) {
    const uint8_t *set[8];
    size_t set_len[8], n = 0, at = 0, end = 0;
    while (at + 5 <= len) {
        uint32_t size = be32(data + at);
        int type = bd_unit_type(data[at + 4], h264);
        // The picture itself starts here.
        if ((h264 ? type && type < 6 : type < 32) || n == 8) break;
        BOOL is_set = h264 ? type == BD_H264_SPS || type == BD_H264_PPS : type <= 34;
        if (is_set) set[n] = data + at + 4, set_len[n++] = size;
        at += 4 + size;
        if (is_set) end = at;
    }
    if (h264 && n >= 2) CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, n, set, set_len, 4, f);
    if (!h264 && n >= 3) CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, n, set, set_len, 4, NULL, f);
    return end;
}

// Builds a format from the sequence header in front of an AV1 key frame.
static void av1_format(const uint8_t *obu, size_t obu_len, const uint8_t *body, size_t body_len, BOOL hdr, CMVideoFormatDescriptionRef *f) {
    BdHeader h;
    if (*f || !bd_av1_header(body, body_len, &h)) return;
    NSMutableData *c = [NSMutableData dataWithBytes:(uint8_t[]){0x81, (uint8_t)(h.profile << 5 | h.level), (uint8_t)(h.tier << 7 | (hdr ? 0x4C : 0x0C)), 0} length:4]; // 4:2:0, and whether it is 10 bit
    [c appendBytes:obu length:obu_len];
    NSDictionary *ext = @{(id)kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms : @{@"av1C" : c}};
    CMVideoFormatDescriptionCreate(NULL, kCMVideoCodecType_AV1, (int32_t)h.w, (int32_t)h.h, (__bridge CFDictionaryRef)ext, f);
    (void)ext.count;
}

// Copies an AV1 frame without its temporal delimiters, and picks up its sequence header.
static size_t av1_units(const uint8_t *data, size_t len, uint8_t *to, BOOL hdr, CMVideoFormatDescriptionRef *f) {
    size_t at = 0, n = 0, size;
    const uint8_t *body;
    for (;;) {
        size_t start = at;
        int type = bd_av1_next(data, len, &at, &body, &size);
        if (type < 0) return n;
        if (type == 1) av1_format(data + start, at - start, body, size, hdr, f);
        if (type == 2) continue;
        memcpy(to + n, data + start, at - start);
        n += at - start;
    }
}

void bd_view_video(uint32_t view, const uint8_t *data, size_t len, uint32_t codec, uint32_t key, uint32_t ts) {
    Pane *v = pane_of(view);
    CMVideoFormatDescriptionRef f = NULL;
    BOOL av1 = (codec & (BD_AV1 | BD_AV1_HDR)) != 0, hdr = (codec & BD_HDR) != 0;
    size_t skip = key && !av1 ? take_sets(data, len, (codec & BD_AVC) != 0, &f) : 0;
    uint8_t *copy = malloc(len - skip + 1);
    if (!copy) return;
    size_t n = len - skip;
    if (av1) n = av1_units(data, len, copy, hdr, &f);
    else memcpy(copy, data + skip, n);
    if ((f && !use_format(v, f, hdr)) || !v->decoder || !n) {
        free(copy);
        if (f || key) tell(v, BD_DECODE_FAILED, 0, 0, 0, 0);
        return;
    }
    CMBlockBufferRef bb = NULL;
    CMSampleBufferRef sb = NULL;
    if (CMBlockBufferCreateWithMemoryBlock(NULL, copy, n, kCFAllocatorMalloc, NULL, 0, n, 0, &bb)) {
        free(copy);
        return;
    }
    CMSampleBufferCreateReady(NULL, bb, v->format, 1, 0, NULL, 1, &n, &sb);
    if (sb) {
        OSStatus s = VTDecompressionSessionDecodeFrame(v->decoder, sb, kVTDecodeFrame_EnableAsynchronousDecompression | kVTDecodeFrame_1xRealTimePlayback, (void *)((uintptr_t)hdr << 32 | ts), NULL);
        if (s) {
            // After sleep or a GPU change the session is gone. Start over at the next key frame.
            close_decoder(v);
            tell(v, BD_DECODE_FAILED, 0, 0, 0, 0);
        }
        CFRelease(sb);
    }
    CFRelease(bb);
}

void bd_view_clear(uint32_t view) {
    Pane *v = pane_of(view);
    // After this no picture comes any more that was on its way.
    close_decoder(v);
    pthread_mutex_lock(&v->lock);
    if (v->picture) CVPixelBufferRelease(v->picture);
    v->picture = NULL, v->cleared = YES;
    pthread_mutex_unlock(&v->lock);
    draw_soon(v);
}

uint32_t bd_decoders(void) {
    // Asked with everything that the mouse does, and it takes the system a while to answer.
    static uint32_t found;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC)) found |= BD_HEVC;
#if defined(__arm64__)
        // Every Apple silicon decoder takes 10 bit, and 4:2:2.
        if (found) found |= BD_HEVC_422 | BD_HEVC_HDR;
#endif
        if (VTIsHardwareDecodeSupported(kCMVideoCodecType_AV1)) found |= BD_AV1 | BD_AV1_HDR;
        if (VTIsHardwareDecodeSupported(kCMVideoCodecType_H264)) found |= BD_AVC;
    });
    return found;
}

// ---------------------------------------------------------------- sound

static BdSound sounds[BD_VIEWS + 1]; // whatever is in front of a window can be heard, all of it at once
static BOOL heard[BD_VIEWS + 1];
static AudioComponentInstance speaker;
// Held to feed, start and stop the speaker. The speaker's own thread never waits for it.
static pthread_mutex_t sound_lock = PTHREAD_MUTEX_INITIALIZER;
static BOOL speaking;

// The state of a notification is a number that any process of this user can read, and that ends with them.
#define ECHO_MS 500
static int echo_token(void) {
    static int token = -1;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        char name[64];
        snprintf(name, sizeof name, "user.uid.%u.app.blooddesk.sound", getuid());
        if (notify_register_check(name, &token)) token = -1;
    });
    return token;
}
static uint32_t now_ms(void) { return (uint32_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000); }

void bd_echo_mark(void) {
    static uint32_t told;
    uint32_t now = now_ms();
    if (now - told < ECHO_MS / 5) return;
    told = now;
    if (echo_token() >= 0) notify_set_state(echo_token(), (uint64_t)getpid() << 32 | now);
}

// What this process plays itself is never heard in the first place.
int bd_echo(void) {
    uint64_t state = 0;
    if (echo_token() < 0 || notify_get_state(echo_token(), &state)) return 0;
    return state && state >> 32 != (uint64_t)getpid() && now_ms() - (uint32_t)state < ECHO_MS;
}

static OSStatus on_play(void *ctx, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *t, UInt32 bus, UInt32 frames, AudioBufferList *io) {
    bd_sound_mix(sounds, BD_VIEWS + 1, io->mBuffers[0].mData, frames);
    return noErr;
}

static void open_speaker(void) {
    AudioComponentDescription d = {kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
    AudioComponent c = AudioComponentFindNext(NULL, &d);
    if (!c || AudioComponentInstanceNew(c, &speaker)) return;
    AudioStreamBasicDescription f = {48000, kAudioFormatLinearPCM, kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked, 4, 1, 4, 2, 16, 0};
    AudioUnitSetProperty(speaker, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f);
    AURenderCallbackStruct cb = {on_play, NULL};
    AudioUnitSetProperty(speaker, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
    AudioUnitInitialize(speaker);
}

// A speaker that plays silence still keeps the sound hardware awake.
static void hush(uint32_t view) {
    pthread_mutex_lock(&sound_lock);
    heard[view] = NO;
    bd_sound_drop(&sounds[view]);
    BOOL others = NO;
    for (uint32_t i = 0; i <= BD_VIEWS; i++) others |= heard[i];
    if (speaking && !others) {
        AudioOutputUnitStop(speaker);
        speaking = NO;
    }
    pthread_mutex_unlock(&sound_lock);
}

void bd_view_audio(uint32_t view, uint32_t lost, uint32_t packed, const uint8_t *data, size_t len) {
    Pane *v = pane_of(view);
    if (v->view.hidden || !is_heard(v)) return;
    pthread_mutex_lock(&sound_lock);
    if (!speaker) open_speaker();
    if (speaker && !speaking && is_heard(v)) speaking = !AudioOutputUnitStart(speaker);
    if (speaking && is_heard(v)) {
        heard[side_of(v)] = YES;
        BdSound *s = &sounds[side_of(v)];
        if (packed ? bd_sound_unpack(s, data, len, lost) : bd_sound_put(s, data, (uint32_t)(len / 4), lost)) bd_echo_mark();
    }
    pthread_mutex_unlock(&sound_lock);
}

void bd_view_volume(uint32_t view, uint32_t percent) { bd_sound_set(&sounds[side_of(pane_of(view))].volume, percent > 100 ? 100 : percent); }

void bd_sound_told(uint32_t view, BdHeard *out) {
    BdSound *s = &sounds[side_of(pane_of(view))];
    *out = (BdHeard){bd_sound_held(s) * 125 / 6, bd_sound_get(&s->gaps)};
}

// ---------------------------------------------------------------- canvas

@interface BdCanvas ()
- (instancetype)initWithPane:(Pane *)p layer:(CAMetalLayer *)l;
- (void)settle;
- (void)showStats:(NSString *)text;
@end

// Numbers over the picture. The mouse goes through.
@interface BdStats : NSView
@property(copy, nonatomic) NSString *text;
@end

// The free part of the band moves the window, as a title bar does.
@interface BdGrip : NSView
@end

// The button that leaves full screen. bd_corner.h says when it shows.
@interface BdCorner : NSView
@end

// A window of the toolkit, with what this file adds to it. Only the main thread uses these.
typedef struct {
    NSWindow *window;
    NSView *toolkit;          // draws everything that is not a canvas
    BdGrip *grip;
    NSArray *news;            // what listens to it
    uint32_t front;           // the view in front, or 0
    BdPane laid[BD_VIEWS];    // those that share it, with their places
    uint32_t laid_n;
    double laid_w, laid_h;    // how large the inside of the window is that these are for
    uint32_t picked;          // the one that a click brought to the front, and nobody knows yet
    BOOL untouched;           // which has not been clicked since it came there
    BOOL covered;             // the toolkit shows something over it, and has the mouse and the keyboard
    uint32_t below;           // what the picture leaves to the toolkit under it, in points
    BOOL typing;              // what is there has the keyboard
    BOOL taken_back;          // a click into the picture took it, and nobody knows yet
    BOOL filled;              // it fills the screen, and is not on its way there or back
    NSPanel *corner;          // a window of its own, or what macOS slides in at the top of the screen would cover it
    NSTimer *corner_timer;    // for as long as that shows
    double corner_until;
    BOOL had_corner;
    BdHome home;              // where it may be let go to become a tab again,
    NSString *called;         // and what that is called
    BOOL moves;               // its owner has it by the band
    int32_t over, dropped;    // the place there that it is held over, and was let go at, and one more
} Win;

static Win wins[BD_WINDOWS]; // the first has the tabs
static uint32_t band = 52;

static Win *win_of(NSWindow *w) {
    for (uint32_t i = 0; w && i < BD_WINDOWS; i++)
        if (wins[i].window == w) return &wins[i];
    return NULL;
}
static Win *win_with(const Pane *p) {
    uint32_t at = __atomic_load_n(&p->at, __ATOMIC_ACQUIRE);
    return at ? &wins[at - 1] : NULL;
}

static BOOL is_toolkits(const Win *w) { return w->covered || w->typing; }

static void place(Win *w);

// Another view of the same window has the mouse and the keyboard.
static BOOL is_aside(const Pane *p) {
    const Win *w = win_with(p);
    return w && w->front != side_of(p);
}

static uint32_t hid_of(unsigned short mac) {
    for (size_t i = 0; i < BD_KEY_COUNT; i++)
        if (BD_KEYS[i].mac == mac) return BD_KEYS[i].hid;
    return 0;
}

static void key(Pane *p, uint32_t hid, BOOL down) {
    if (!hid || (!down && !p->held[hid])) return;
    p->held[hid] = down;
    tell(p, BD_KEY, hid, down, 0, 0);
}

static void let_go(Pane *p) {
    memset(p->held, 0, sizeof p->held);
    p->buttons = 0;
    tell(p, BD_BLUR, 0, 0, 0, 0);
}

static void on_key_event(Pane *p, NSEvent *e) {
    if (e.type == NSEventTypeFlagsChanged) {
        // The key, its own bit, the bits of both sides, and the bit for either side.
        static const struct { uint8_t hid; uint32_t bit, both, any; } SIDES[] = {
            {0xE0, 0x1, 0x2001, NSEventModifierFlagControl}, {0xE4, 0x2000, 0x2001, NSEventModifierFlagControl}, {0xE1, 0x2, 0x6, NSEventModifierFlagShift}, {0xE5, 0x4, 0x6, NSEventModifierFlagShift},
            {0xE2, 0x20, 0x60, NSEventModifierFlagOption}, {0xE6, 0x40, 0x60, NSEventModifierFlagOption}, {0xE3, 0x8, 0x18, NSEventModifierFlagCommand}, {0xE7, 0x10, 0x18, NSEventModifierFlagCommand},
        };
        uint32_t hid = hid_of(e.keyCode);
        if (hid == 0x39) {
            // Caps lock reports a change of state, not a press.
            p->held[hid] = YES;
            tell(p, BD_KEY, hid, 1, 0, 0);
            key(p, hid, NO);
            return;
        }
        for (size_t i = 0; i < 8; i++)
            if (SIDES[i].hid == hid) {
                // Programs that remap keys may leave out which side it was.
                NSUInteger f = e.modifierFlags;
                BOOL down = f & SIDES[i].both ? (f & SIDES[i].bit) != 0 : (f & SIDES[i].any) != 0;
                if (down != p->held[hid]) key(p, hid, down);
            }
        return;
    }
    key(p, hid_of(e.keyCode), e.type == NSEventTypeKeyDown);
}

// ---------------------------------------------------------------- full screen

static void turn_to(Win *w, uint32_t view);

static void toggle_full(Win *w) {
    if (!w) return;
    if (w->front) let_go(&panes[w->front]);
    [w->window toggleFullScreen:nil];
}

// Control-Command-F, as everywhere on a Mac. With Option too, as it used to be here.
static BOOL is_full_key(NSEvent *e) {
    const NSEventModifierFlags both = NSEventModifierFlagControl | NSEventModifierFlagCommand;
    return e.type == NSEventTypeKeyDown && e.keyCode == 0x03 && (e.modifierFlags & (both | NSEventModifierFlagShift)) == both;
}

static Win *win_under(NSWindow *corner) {
    for (uint32_t i = 0; i < BD_WINDOWS; i++)
        if (corner && wins[i].corner == corner) return &wins[i];
    return NULL;
}

static NSColor *color_of(uint32_t rgb, double alpha) { return [NSColor colorWithSRGBRed:(rgb >> 16 & 255) / 255. green:(rgb >> 8 & 255) / 255. blue:(rgb & 255) / 255. alpha:alpha]; }

@implementation BdCorner {
    BOOL over, down;
}
- (instancetype)initWithFrame:(NSRect)r {
    self = [super initWithFrame:r];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect owner:self userInfo:nil]];
    self.toolTip = @"Exit full screen (⌃⌘F)";
    self.accessibilityElement = YES;
    self.accessibilityRole = NSAccessibilityButtonRole;
    self.accessibilityLabel = @"Exit full screen";
    return self;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return YES; }
- (BOOL)accessibilityPerformPress {
    toggle_full(win_under((NSPanel *)self.window));
    return YES;
}
- (void)setOver:(BOOL)o down:(BOOL)d {
    over = o, down = d;
    self.needsDisplay = YES;
}
- (void)mouseEntered:(NSEvent *)e {
    // Until now it was the remote computer's, or hidden.
    [NSCursor.arrowCursor set];
    [self setOver:YES down:down];
}
- (void)mouseExited:(NSEvent *)e { [self setOver:NO down:down]; }
- (void)mouseDown:(NSEvent *)e { [self setOver:YES down:YES]; }
- (void)mouseUp:(NSEvent *)e {
    BOOL inside = NSPointInRect([self convertPoint:e.locationInWindow fromView:nil], self.bounds);
    [self setOver:inside down:NO];
    if (inside) toggle_full(win_under((NSPanel *)self.window));
}
- (void)drawRect:(NSRect)dirty {
    int look = down ? 2 : over;
    NSBezierPath *box = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 0.5, 0.5) xRadius:BD_CORNER_ROUND - 0.5 yRadius:BD_CORNER_ROUND - 0.5], *icon = [NSBezierPath bezierPath];
    [color_of(BD_CORNER_LOOK[look].color, BD_CORNER_LOOK[look].cover) setFill];
    [color_of(BD_CORNER_EDGE, 1) setStroke];
    [box fill];
    [box stroke];
    const double at = (BD_CORNER_SIZE - BD_CORNER_GRID) / 2;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 3; j++) {
            NSPoint p = NSMakePoint(at + BD_CORNER_ICON[i][j][0], at + BD_CORNER_ICON[i][j][1]);
            if (j) [icon lineToPoint:p];
            else [icon moveToPoint:p];
        }
    icon.lineWidth = BD_CORNER_LINE;
    icon.lineCapStyle = NSLineCapStyleRound;
    icon.lineJoinStyle = NSLineJoinStyleRound;
    [color_of(BD_CORNER_INK, 1) setStroke];
    [icon stroke];
}
@end

static NSPanel *open_corner(void) {
    NSPanel *corner = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, BD_CORNER_SIZE, BD_CORNER_SIZE) styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    corner.releasedWhenClosed = NO;
    corner.level = NSPopUpMenuWindowLevel;
    corner.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorIgnoresCycle;
    corner.opaque = NO;
    corner.backgroundColor = NSColor.clearColor;
    corner.hasShadow = NO;
    corner.hidesOnDeactivate = NO;
    corner.animationBehavior = NSWindowAnimationBehaviorNone;
    corner.excludedFromWindowsMenu = YES;
    corner.contentView = [[BdCorner alloc] initWithFrame:NSMakeRect(0, 0, BD_CORNER_SIZE, BD_CORNER_SIZE)];
    return corner;
}

static void fade_corner(NSPanel *corner, double to, double seconds, void (^then)(void)) {
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *c) {
        c.duration = seconds;
        c.timingFunction = [CAMediaTimingFunction functionWithControlPoints:0.23:1:0.32:1];
        corner.animator.alphaValue = to;
    } completionHandler:then];
}

static void drop_corner(Win *w) {
    [w->corner_timer invalidate];
    w->corner_timer = nil;
    [w->corner orderOut:nil];
}

static BOOL is_in_corner(const Win *w, NSPoint at, BOOL shown) {
    NSRect all = w->window.frame;
    return bd_in_corner(NSMaxX(all) - at.x, NSMaxY(all) - at.y, shown);
}

static void show_corner(Win *w, double seconds) {
    w->corner_until = CACurrentMediaTime() + seconds;
    if (w->corner_timer) return;
    if (!w->corner) w->corner = open_corner();
    NSPanel *corner = w->corner;
    NSRect all = w->window.frame;
    [corner setFrameOrigin:NSMakePoint(NSMaxX(all) - BD_CORNER_RIGHT - BD_CORNER_SIZE, NSMaxY(all) - BD_CORNER_TOP - BD_CORNER_SIZE)];
    if (!corner.visible) corner.alphaValue = 0;
    [corner orderFrontRegardless];
    fade_corner(corner, 1, BD_CORNER_IN, nil);
    w->corner_timer = [NSTimer timerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *t) {
        double now = CACurrentMediaTime();
        if (is_in_corner(w, NSEvent.mouseLocation, YES)) w->corner_until = fmax(w->corner_until, now + BD_CORNER_STAY);
        if (now < w->corner_until) return;
        [w->corner_timer invalidate];
        w->corner_timer = nil;
        fade_corner(corner, 0, BD_CORNER_OUT, ^{
            // The mouse may have brought it back since.
            if (!w->corner_timer) [corner orderOut:nil];
        });
    }];
    [NSRunLoop.mainRunLoop addTimer:w->corner_timer forMode:NSRunLoopCommonModes];
}

// Only over a remote screen: everywhere else the band has such a button.
static void settle_corner(Win *w) {
    BOOL now = w->filled && w->front;
    if (now && !w->had_corner) show_corner(w, BD_CORNER_FIRST);
    if (!now) drop_corner(w);
    w->had_corner = now;
}

// ---------------------------------------------------------------- views

static NSColor *grey(uint32_t level, double alpha) { return color_of(level * 0x010101, alpha); }

@implementation BdStats
- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(NSPoint)p { return nil; }
// Names in grey, values and whole sentences in white, one under the other. An empty line is a small gap.
- (NSAttributedString *)lines {
    NSMutableParagraphStyle *columns = [NSMutableParagraphStyle new];
    columns.tabStops = @[ [[NSTextTab alloc] initWithTextAlignment:NSTextAlignmentLeft location:104 options:@{}] ];
    columns.minimumLineHeight = columns.maximumLineHeight = 18;
    NSFont *font = [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightRegular];
    NSMutableAttributedString *all = [[NSMutableAttributedString alloc] initWithString:self.text attributes:@{NSFontAttributeName : font, NSParagraphStyleAttributeName : columns, NSForegroundColorAttributeName : grey(0x9E, 1)}];
    NSMutableParagraphStyle *gap = [NSMutableParagraphStyle new];
    gap.minimumLineHeight = gap.maximumLineHeight = 8;
    [self.text enumerateSubstringsInRange:NSMakeRange(0, self.text.length) options:NSStringEnumerationByLines usingBlock:^(NSString *line, NSRange r, NSRange whole, BOOL *stop) {
        if (!r.length) [all addAttribute:NSParagraphStyleAttributeName value:gap range:whole];
        NSUInteger tab = [line rangeOfString:@"\t"].location;
        if (tab == NSNotFound) tab = 0;
        [all addAttribute:NSForegroundColorAttributeName value:grey(0xEC, 1) range:NSMakeRange(r.location + tab, r.length - tab)];
    }];
    return all;
}
- (void)setText:(NSString *)text {
    _text = [text copy];
    self.accessibilityLabel = text;
    self.frame = NSMakeRect(12, 12, 344, ceil([[self lines] boundingRectWithSize:NSMakeSize(1000, 1000) options:NSStringDrawingUsesLineFragmentOrigin].size.height) + 18);
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
    [color_of(0x110E0F, 0.82) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:8 yRadius:8] fill];
    [[self lines] drawWithRect:NSInsetRect(self.bounds, 12, 9) options:NSStringDrawingUsesLineFragmentOrigin];
}
@end

// How long a picture has to keep its size before it gets a surface made for that.
#define REST_US 80000

@implementation BdCanvas {
    Pane *pane;
    CAMetalLayer *metal;
    BdStats *stats;
    BOOL moves;       // it is on the way to another size
    uint32_t sized;   // when it last changed
}
- (instancetype)initWithPane:(Pane *)p layer:(CAMetalLayer *)l {
    pane = p;
    metal = l;
    metal.backgroundColor = NSColor.blackColor.CGColor;
    self = [super initWithFrame:NSZeroRect];
    self.wantsLayer = YES;
    self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
    self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.hidden = YES;
    self.accessibilityElement = YES;
    self.accessibilityRole = NSAccessibilityImageRole;
    self.accessibilityLabel = @"Remote screen";
    [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect owner:self userInfo:nil]];
    return self;
}
- (BOOL)acceptsFirstResponder { return YES; }
// The click that brings the window to the front is meant for the window, and does nothing over there.
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return NO; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return YES; }
- (BOOL)wantsUpdateLayer { return YES; }
- (CALayer *)makeBackingLayer { return metal; }
- (void)updateLayer {
    if (!moves) draw_soon(pane);
}
// The view in pixels.
- (CGSize)pixels {
    double k = metal.contentsScale ?: 2;
    return CGSizeMake(self.bounds.size.width * k, self.bounds.size.height * k);
}
// One of several is drawn without the black next to it. Then the system can fit it into any place it has on the way, and it
// takes no drawing of our own to follow.
- (BOOL)isBare { return is_laid(pane) && scale_of(pane) == BD_FIT && pane->picture_w > 0 && pane->picture_h > 0; }
- (CGSize)surfaceIn:(CGSize)s {
    if (![self isBare]) return s;
    BdRect r = rect_in(pane, s);
    // As many whole pixels to one side of it as to the other, or the system would blur it.
    return CGSizeMake(fmax(s.width - 2 * round((s.width - r.w) / 2), 2), fmax(s.height - 2 * round((s.height - r.h) / 2), 2));
}
// Whether the surface it has is large enough for that, and of the shape of the picture.
- (BOOL)doesFor:(CGSize)s {
    CGSize has = metal.drawableSize;
    double w = pane->picture_w, h = pane->picture_h;
    return s.width <= has.width + 1 && s.height <= has.height + 1 && fabs(has.width * h - has.height * w) <= 2 * (w + h);
}
// Matches the layer to the view.
- (void)settle {
    double k = self.window.backingScaleFactor ?: 2;
    metal.contentsScale = k;
    self.layerContentsPlacement = [self isBare] ? NSViewLayerContentsPlacementScaleProportionallyToFit : NSViewLayerContentsPlacementScaleAxesIndependently;
    CGSize s = [self surfaceIn:self.pixels], had = metal.drawableSize;
    if (moves) {
        // The one it has will do as long as it is large enough. If not, it gets one that is for the rest of the way.
        NSSize all = self.superview.bounds.size;
        s = [self doesFor:s] ? had : [self surfaceIn:CGSizeMake(all.width * k, all.height * k)];
    }
    if (!CGSizeEqualToSize(s, had)) metal.drawableSize = s;
    [self.window invalidateCursorRectsForView:self];
    draw_soon(pane);
}
- (void)restLater {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, REST_US * NSEC_PER_USEC), dispatch_get_main_queue(), ^{
        if (bd_clock_us() - self->sized < REST_US) return [self restLater];
        self->moves = NO;
        [self settle];
    });
}
- (void)setFrameSize:(NSSize)s {
    [super setFrameSize:s];
    if (![self isBare]) return [self settle];
    sized = bd_clock_us();
    if (!moves) moves = YES, [self restLater];
    if (![self doesFor:[self surfaceIn:self.pixels]]) [self settle];
}
// While someone pulls at the window the program has to wait, and each of several goes to its place on its own.
- (void)resizeWithOldSuperviewSize:(NSSize)old {
    Win *w = win_with(pane);
    if (w && is_laid(pane)) place(w);
    else [super resizeWithOldSuperviewSize:old];
}
- (void)viewDidChangeBackingProperties { [self settle]; }
- (void)showStats:(NSString *)text {
    if (!text.length) {
        [stats removeFromSuperview];
        stats = nil;
        return;
    }
    if (!stats) [self addSubview:stats = [BdStats new]];
    stats.text = text;
}
- (NSCursor *)pointer {
    if (pane->allowed & 32) return NSCursor.pointingHandCursor;
    return pane->allowed & 1 && pane->cursor ? pane->cursor : NSCursor.arrowCursor;
}
- (void)resetCursorRects {
    Win *w = win_with(pane);
    if (w && (w->covered || is_aside(pane))) {
        [self addCursorRect:self.bounds cursor:NSCursor.arrowCursor];
        return;
    }
    double k = metal.contentsScale ?: 2;
    BdRect r = rect_in(pane, self.pixels);
    [self addCursorRect:NSIntersectionRect(self.bounds, NSMakeRect(r.x / k, r.y / k, r.w / k, r.h / k)) cursor:[self pointer]];
}
- (BOOL)locate:(NSPoint)at x:(uint32_t *)x y:(uint32_t *)y {
    NSPoint p = [self convertPoint:at fromView:nil];
    double k = metal.contentsScale ?: 2;
    CGSize s = self.pixels;
    pane->mouse_x = p.x * k, pane->mouse_y = p.y * k;
    BdRect r = rect_in(pane, s);
    if (scale_of(pane) >= 10 && (r.w > s.width || r.h > s.height)) draw_soon(pane);
    return bd_to_picture(r, pane->mouse_x, pane->mouse_y, x, y);
}
- (void)moved:(NSEvent *)e {
    uint32_t x, y;
    BOOL inside = !is_aside(pane) && [self locate:e.locationInWindow x:&x y:&y];
    // The view underneath has a cursor for the whole window, and sometimes it wins.
    NSCursor *c = inside ? [self pointer] : NSCursor.arrowCursor;
    if (NSCursor.currentCursor != c) [c set];
    if (inside || pane->buttons) tell(pane, BD_MOVE, 0, 0, x, y);
    Win *w = win_with(pane);
    if (w && w->filled && !w->corner_timer && !NSEvent.pressedMouseButtons && is_in_corner(w, [w->window convertPointToScreen:e.locationInWindow], NO)) show_corner(w, BD_CORNER_STAY);
}
- (void)button:(NSEvent *)e down:(BOOL)down {
    if (down && !self.window.isKeyWindow) {
        // Only the left button does this by itself.
        [NSApp activate];
        [self.window makeKeyAndOrderFront:nil];
        return;
    }
    // The rest of a double click that brought up this view was not meant for it.
    Win *w = win_with(pane);
    if (is_aside(pane)) {
        // The click that turns to another screen is for this program too, like the one that activates the window.
        if (down && !w->covered) turn_to(w, side_of(pane));
        return;
    }
    if (down && w && w->untouched && e.clickCount > 1) return;
    if (down && w) w->untouched = NO;
    if (down && w && w->typing) {
        w->typing = NO, w->taken_back = YES;
        if (!w->covered) [w->window makeFirstResponder:self];
    }
    uint32_t x, y, b = (uint32_t)e.buttonNumber;
    BOOL inside = [self locate:e.locationInWindow x:&x y:&y];
    if (b > 4 || !(down ? inside : pane->buttons >> b & 1)) return;
    if (down) pane->buttons |= 1u << b;
    else pane->buttons &= ~(1u << b);
    tell(pane, BD_BUTTON, b, down, x, y);
}
- (void)mouseMoved:(NSEvent *)e { [self moved:e]; }
- (void)mouseDragged:(NSEvent *)e { [self moved:e]; }
- (void)rightMouseDragged:(NSEvent *)e { [self moved:e]; }
- (void)otherMouseDragged:(NSEvent *)e { [self moved:e]; }
- (void)mouseDown:(NSEvent *)e { [self button:e down:YES]; }
- (void)mouseUp:(NSEvent *)e { [self button:e down:NO]; }
- (void)rightMouseDown:(NSEvent *)e { [self button:e down:YES]; }
- (void)rightMouseUp:(NSEvent *)e { [self button:e down:NO]; }
- (void)otherMouseDown:(NSEvent *)e { [self button:e down:YES]; }
- (void)otherMouseUp:(NSEvent *)e { [self button:e down:NO]; }
- (void)scrollWheel:(NSEvent *)e {
    if (is_aside(pane)) return;
    // A wheel click on a plain mouse counts lines, a trackpad counts points.
    double k = e.hasPreciseScrollingDeltas ? 10 : 160;
    int32_t dx = (int32_t)lround(e.scrollingDeltaX * k), dy = (int32_t)lround(e.scrollingDeltaY * k);
    if (dx || dy) tell(pane, BD_WHEEL, (uint32_t)dx, (uint32_t)dy, 0, 0);
}
// Files from this computer.
- (void)dropLeaves {
    if (!pane->drops) return;
    pane->drops = NO;
    tell(pane, BD_DROP, BD_DROP_LEAVES, 0, 0, 0);
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)d {
    Win *w = win_with(pane);
    uint32_t x, y;
    // They are over there for as long as the mouse is over the picture, and that computer takes them.
    if (!(pane->allowed & 64) || !w || w->covered || !(d.draggingSourceOperationMask & NSDragOperationCopy) || ![self locate:d.draggingLocation x:&x y:&y]) {
        [self dropLeaves];
        return NSDragOperationNone;
    }
    if (is_aside(pane)) turn_to(w, side_of(pane));
    tell(pane, BD_MOVE, 0, 0, x, y);
    if (!pane->drops) {
        NSData *paths = bd_file_paths(d.draggingPasteboard);
        if (!paths.length) return NSDragOperationNone;
        pane->drops = YES;
        // Whoever holds them sees where they go. The keyboard stays with the other program until they fall.
        [self.window orderFrontRegardless];
        bd_push(&bd_queues[side_of(pane)], (BdEvent){.kind = BD_DROP, .a = BD_DROP_HOVERS, .c = x, .d = y}, paths.bytes, paths.length);
    }
    return NSDragOperationCopy;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)d { return [self draggingUpdated:d]; }
- (void)draggingExited:(id<NSDraggingInfo>)d { [self dropLeaves]; }
- (void)draggingEnded:(id<NSDraggingInfo>)d { [self dropLeaves]; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)d {
    uint32_t x, y;
    if (!pane->drops || !(pane->allowed & 64) || ![self locate:d.draggingLocation x:&x y:&y]) return NO;
    pane->drops = NO;
    tell(pane, BD_DROP, BD_DROP_FALLS, 0, x, y);
    // Finder is still the active program, and macOS may leave it that. The window comes to the front either way.
    [self.window orderFrontRegardless];
    [NSApp activate];
    [self.window makeKeyAndOrderFront:nil];
    return YES;
}
@end

// Any thread.
static void refresh_cursor(Pane *v) {
    if (v->view.hidden) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (v->canvas) [v->canvas.window invalidateCursorRectsForView:v->canvas];
    });
}

// The picture has another shape now. Any thread.
static void refit(Pane *v) {
    if (v->view.hidden) return;
    dispatch_async(dispatch_get_main_queue(), ^{ [v->canvas settle]; });
}

// ---------------------------------------------------------------- window

static void follow(Win *w);

@implementation BdGrip
- (BOOL)mouseDownCanMoveWindow { return NO; }
// A window behind another one moves at the first pull, as with a title bar.
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return YES; }
- (void)mouseDown:(NSEvent *)e {
    if (e.clickCount != 2) {
        Win *w = win_of(self.window);
        if (w && w != wins) follow(w);
        [self.window performWindowDragWithEvent:e];
        return;
    }
    NSString *act = [NSUserDefaults.standardUserDefaults stringForKey:@"AppleActionOnDoubleClick"];
    if ([act isEqualToString:@"Minimize"]) [self.window performMiniaturize:nil];
    else if (![act isEqualToString:@"None"]) [self.window performZoom:nil];
}
@end

static NSEvent *remote_key(NSEvent *e) {
    Win *w = win_of(NSApp.keyWindow);
    if (!w) return e;
    if (is_full_key(e)) {
        if (!e.isARepeat) toggle_full(w);
        return nil;
    }
    if (!w->front || is_toolkits(w)) return e;
    on_key_event(&panes[w->front], e);
    return nil;
}

static BOOL no(id self, SEL _cmd) { return NO; }

// The tabs sit where AppKit expects a title bar, and a press there moves the window before any view hears of
// it. The window server may even do that by itself, from what it knew before the press. So the window cannot
// be moved from the moment the mouse is on a tab or a button until it has left it, and was let go.
static void hold_still(NSEvent *e) {
    Win *w = win_of(e.window);
    NSEventType t = e.type;
    if (!w || (t != NSEventTypeMouseMoved && t != NSEventTypeMouseEntered && t != NSEventTypeMouseExited && t != NSEventTypeLeftMouseDown && t != NSEventTypeLeftMouseUp)) return;
    // In the middle of a drag the mouse may be anywhere.
    if (t != NSEventTypeLeftMouseDown && NSEvent.pressedMouseButtons & 1) return;
    NSView *all = w->window.contentView.superview;
    NSPoint at = e.locationInWindow;
    BOOL held = at.y >= NSMaxY(w->window.contentView.frame) - band && [all hitTest:at] == w->toolkit;
    if (w->window.movable == held) w->window.movable = !held;
}

// ---------------------------------------------------------------- the menus

// Those that are open or on their way out.
#define FLOATS 8
static struct {
    uint32_t id;
    __weak NSPanel *panel;
    BOOL open;
} floats[FLOATS];

static NSView *toolkit_in(NSWindow *w);

static BOOL is_float(NSWindow *w) { return [w isKindOfClass:NSPanel.class] && toolkit_in(w); }

// AppKit keeps windows below the menu bar. A menu on a screen that the window fills can be higher, as can its shadow.
static NSRect (*held_in)(id, SEL, NSRect, NSScreen *);
static NSRect let_up(id self, SEL _cmd, NSRect to, NSScreen *on) {
    for (int i = 0; i < FLOATS; i++)
        if (floats[i].panel == self) return to;
    return held_in(self, _cmd, to, on);
}

// The one with that number. The first time that is the one nobody has asked for yet.
static int find_float(uint32_t id) {
    int free = -1;
    for (int i = 0; i < FLOATS; i++) {
        if (floats[i].panel && floats[i].id == id) return i;
        if (!floats[i].panel) free = i;
    }
    for (NSWindow *w in NSApp.windows) {
        BOOL known = !is_float(w);
        for (int i = 0; i < FLOATS; i++) known = known || floats[i].panel == w;
        if (known || free < 0) continue;
        floats[free].id = id, floats[free].panel = (NSPanel *)w, floats[free].open = NO;
        return free;
    }
    return -1;
}

// A key for a window goes to the menu that is open over it. Shortcuts stay with the window.
static NSEvent *to_float(NSEvent *e) {
    if (e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) return e;
    for (int i = 0; i < FLOATS; i++) {
        NSPanel *p = floats[i].panel;
        if (!p || !floats[i].open || !p.visible || p.parentWindow != e.window) continue;
        return [NSEvent keyEventWithType:e.type location:e.locationInWindow modifierFlags:e.modifierFlags timestamp:e.timestamp windowNumber:p.windowNumber context:nil characters:e.characters ?: @"" charactersIgnoringModifiers:e.charactersIgnoringModifiers ?: @"" isARepeat:e.isARepeat keyCode:e.keyCode] ?: e;
    }
    return e;
}

// The toolkit keeps modifier keys to itself, before any monitor hears of them. So they are read here,
// as they leave the queue, and then go on to the toolkit.
static NSEvent *(*take_event)(id, SEL, NSEventMask, NSDate *, NSRunLoopMode, BOOL);
static NSEvent *next_event(id self, SEL _cmd, NSEventMask mask, NSDate *until, NSRunLoopMode mode, BOOL dequeue) {
    NSEvent *e = take_event(self, _cmd, mask, until, mode, dequeue);
    if (dequeue && e.type == NSEventTypeFlagsChanged) remote_key(e);
    if (dequeue) hold_still(e);
    if (dequeue && (e.type == NSEventTypeKeyDown || e.type == NSEventTypeKeyUp)) return to_float(e);
    return e;
}

// ---------------------------------------------------------------- where the window is

static BdPlace last;                   // of the one with the tabs
static Win *awaited;                   // the next one to open
static NSPoint awaited_at;             // where the mouse is to be on it, or its top left corner
static BOOL awaited_by_mouse;
static void (*center)(id, SEL);

// How far into a new window the mouse is that pulled it out.
#define HOLD_X 140

// AppKit measures upwards from the bottom of the main screen.
static double main_top(void) { return NSMaxY(NSScreen.screens.firstObject.frame); }
static BdPlace place_of(NSRect r) {
    return (BdPlace){(int32_t)lround(r.origin.x), (int32_t)lround(main_top() - NSMaxY(r)), (int32_t)lround(r.size.width), (int32_t)lround(r.size.height)};
}

uint32_t bd_rooms(BdPlace *out, size_t max) {
    uint32_t n = 0;
    for (NSScreen *s in NSScreen.screens)
        if (n < max) out[n++] = place_of(s.visibleFrame);
    return n;
}

// Where the top left corner of a new window of that size goes, so that all of it can be seen.
static NSPoint corner_for(NSSize size) {
    NSScreen *on = wins[0].window.screen ?: NSScreen.mainScreen;
    for (NSScreen *s in NSScreen.screens)
        if (awaited_by_mouse && NSPointInRect(awaited_at, s.frame)) on = s;
    NSPoint p = awaited_at;
    if (awaited_by_mouse) p.x -= fmin(HOLD_X, size.width / 2), p.y += band / 2.;
    NSRect room = on.visibleFrame;
    p.x = fmax(fmin(p.x, NSMaxX(room) - size.width), NSMinX(room));
    p.y = fmin(fmax(p.y, NSMinY(room) + size.height), NSMaxY(room));
    return p;
}

// The toolkit centres a window once, before it shows it. That is where a new one gets its number, and goes elsewhere.
static void put(NSWindow *self, SEL _cmd) {
    // A menu may open in between.
    if ([self isKindOfClass:NSPanel.class]) return center(self, _cmd);
    Win *w = awaited;
    awaited = NULL;
    if (!w) return center(self, _cmd);
    if (w != wins) w->window = self;
    [self setFrameTopLeftPoint:w == wins ? awaited_at : corner_for(self.frame.size)];
    if (w != wins) bd_tab_unfold(self);
}

static void await(Win *w) {
    awaited = w;
    if (!center) center = (void *)method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(center)), (IMP)put);
}

// The size is the toolkit's business: it makes the window as large as it is told.
void bd_window_put(const BdPlace *at, uint32_t zoomed) {
    (void)zoomed; // here that is a size like any other
    if (at->w <= 0) return;
    awaited_at = NSMakePoint(at->x, main_top() - at->y);
    await(wins);
}

// On its way into full screen the window may have the size already, but not yet the style.
static void look(void) {
    NSWindow *w = wins[0].window;
    if (!(w.styleMask & NSWindowStyleMaskFullScreen) && !NSEqualRects(w.frame, w.screen.frame)) last = place_of(w.frame);
}

int32_t bd_window_where(BdPlace *out) {
    if (wins[0].window) look();
    *out = last;
    return last.w > 0;
}

// Full screen has no band: the picture gets everything but what is under it.
static void place(Win *w) {
    NSRect r = w->window.contentView.bounds;
    if (!(w->window.styleMask & NSWindowStyleMaskFullScreen)) r.size.height -= band;
    double below = fmin(w->below, r.size.height);
    r.origin.y += below, r.size.height -= below;
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        if (win_with(&panes[i]) != w) continue;
        NSRect at = r;
        BOOL found = NO;
        for (uint32_t j = 0; j < w->laid_n; j++) {
            const BdPane *l = &w->laid[j];
            if (l->view != i) continue;
            found = YES;
            NSSize all = w->window.contentView.bounds.size;
            BdRect p = bd_pane_in(l, all.width - w->laid_w, all.height - w->laid_h);
            at = NSMakeRect(p.x, all.height - p.y - p.h, p.w, p.h);
            double round = l->square ? 0 : BD_PANE_ROUND;
            if (panes[i].canvas.layer.cornerRadius != round) panes[i].canvas.layer.cornerRadius = round;
        }
        // It has just come next to them, and bd_view_lay is about to say where. With all of the window until then, it would
        // be drawn for that, and jump.
        if (w->laid_n && !found) continue;
        BdCanvas *c = panes[i].canvas;
        if (!NSEqualRects(c.frame, at)) c.frame = at;
    }
}

static NSView *toolkit_in(NSWindow *w) {
    for (NSView *v in w.contentView.subviews)
        if ([v.className isEqualToString:@"UiMetalView"]) return v;
    return nil;
}

// Nobody sees or hears this one any more.
static void put_away(uint32_t view) {
    Pane *p = &panes[view];
    if (!view) return;
    let_go(p);
    __atomic_store_n(&p->at, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&p->laid, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&p->aside, 0, __ATOMIC_RELEASE);
    hush(view);
    p->canvas.hidden = YES;
}

// It can still be seen, next to the one that is in front now.
static void step_aside(uint32_t view) {
    Pane *p = &panes[view];
    let_go(p);
    __atomic_store_n(&p->aside, 1, __ATOMIC_RELEASE);
    hush(view);
    [p->canvas.window invalidateCursorRectsForView:p->canvas];
}

// Takes it out of any other window, and into this one.
static void take_in(Win *w, uint32_t view) {
    Win *other = win_with(&panes[view]);
    if (other == w) return;
    if (other) {
        put_away(view);
        if (other->front == view) other->front = 0;
        settle_corner(other);
    }
    __atomic_store_n(&panes[view].at, (uint32_t)(w - wins) + 1, __ATOMIC_RELEASE);
}

// A pipe with a byte in it once a click has picked another view.
static int bell[2] = {-1, -1};

int32_t bd_view_bell(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (pipe(bell)) bell[0] = bell[1] = -1;
        for (int i = 0; i < 2 && bell[0] >= 0; i++) fcntl(bell[i], F_SETFL, O_NONBLOCK), fcntl(bell[i], F_SETFD, FD_CLOEXEC);
    });
    return bell[0];
}

// A click or files went to one of those next to the one in front.
static void turn_to(Win *w, uint32_t view) {
    if (w->front) step_aside(w->front);
    Pane *p = &panes[view];
    __atomic_store_n(&p->aside, 0, __ATOMIC_RELEASE);
    w->front = w->picked = view;
    if (bell[1] >= 0) (void)!write(bell[1], "", 1);
    w->untouched = YES;
    if (w->typing) w->typing = NO, w->taken_back = YES;
    if (p->canvas.superview) [w->window makeFirstResponder:p->canvas];
    [w->window invalidateCursorRectsForView:p->canvas];
}

// The window has closed, or never opened.
static void forget(Win *w) {
    for (id o in w->news) [NSNotificationCenter.defaultCenter removeObserver:o];
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        if (win_with(&panes[i]) == w) put_away(i);
        BdCanvas *c = panes[i].canvas;
        // The visit may go on in another window.
        if (w->window && c.window == w->window) [c removeFromSuperview];
    }
    drop_corner(w);
    w->news = nil, w->corner = nil, w->grip = nil, w->toolkit = nil, w->window = nil;
    if (w->over) bd_tab_unhint();
    w->front = 0, w->laid_n = 0, w->picked = 0, w->over = 0, w->dropped = 0, w->below = 0, w->home.high = 0, w->called = nil;
    w->covered = w->filled = w->had_corner = w->typing = w->taken_back = w->moves = NO;
}

static void attend(Win *w) {
    NSWindow *window = w->window;
    NSMutableArray *all = [NSMutableArray new];
    void (^on)(NSNotificationName, void (^)(void)) = ^(NSNotificationName name, void (^then)(void)) {
        [all addObject:[NSNotificationCenter.defaultCenter addObserverForName:name object:window queue:nil usingBlock:^(NSNotification *n) { then(); }]];
    };
    on(NSWindowDidResignKeyNotification, ^{
        if (w->front) let_go(&panes[w->front]);
    });
    for (NSNotificationName name in @[ NSWindowDidEnterFullScreenNotification, NSWindowDidExitFullScreenNotification ])
        on(name, ^{
            w->filled = (w->window.styleMask & NSWindowStyleMaskFullScreen) != 0;
            place(w);
            settle_corner(w);
        });
    on(NSWindowWillExitFullScreenNotification, ^{
        w->filled = NO;
        settle_corner(w);
    });
    on(NSWindowWillCloseNotification, ^{
        if (w == wins) look();
        forget(w);
    });
    w->news = all;
}

// Finds the toolkit's window and makes room in it. Until there is one, this does nothing.
static BOOL settle_in(Win *w) {
    if (w->grip) return YES;
    if (w == wins && !w->window)
        for (NSWindow *o in NSApp.windows)
            if (toolkit_in(o) && !win_of(o) && !is_float(o)) {
                w->window = o;
                break;
            }
    NSView *toolkit = toolkit_in(w->window);
    if (!toolkit) return NO;
    w->toolkit = toolkit;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        // A key that is held down in the terminal repeats. macOS would offer accents instead.
        [NSUserDefaults.standardUserDefaults registerDefaults:@{@"ApplePressAndHoldEnabled" : @NO}];
        class_addMethod(toolkit.class, @selector(mouseDownCanMoveWindow), (IMP)no, "c@:");
        // While a remote screen is in front every key goes to it, including shortcuts a menu would take.
        [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown | NSEventMaskKeyUp handler:^NSEvent *(NSEvent *e) { return remote_key(e); }];
        Method next = class_getInstanceMethod(object_getClass(NSApp), @selector(nextEventMatchingMask:untilDate:inMode:dequeue:));
        take_event = (void *)method_setImplementation(next, (IMP)next_event);
    });
    w->grip = [BdGrip new];
    w->grip.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [w->window.contentView addSubview:w->grip positioned:NSWindowAbove relativeTo:nil];
    attend(w);
    return YES;
}

// Shows the canvases of its views, as far as they have one.
static void bring_forward(Win *w) {
    if (!settle_in(w)) return;
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        BdCanvas *c = win_with(&panes[i]) == w ? panes[i].canvas : nil;
        if (c && c.superview != w->window.contentView) [w->window.contentView addSubview:c positioned:NSWindowBelow relativeTo:w->grip];
    }
    place(w);
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        BdCanvas *c = win_with(&panes[i]) == w ? panes[i].canvas : nil;
        c.hidden = NO;
        [c settle];
    }
    BdCanvas *c = w->front ? panes[w->front].canvas : nil;
    [w->window makeFirstResponder:is_toolkits(w) ? w->toolkit : c ?: w->toolkit];
    settle_corner(w);
}

static int32_t show(uint32_t window, uint32_t view, uint32_t under) {
    Win *w = &wins[window];
    if (!settle_in(w)) return 0;
    uint32_t before = w->front;
    if (w->covered != (under != 0)) {
        w->covered = under != 0;
        if (before && w->covered) let_go(&panes[before]);
        BdCanvas *c = before ? panes[before].canvas : nil;
        if (c.superview) {
            [w->window makeFirstResponder:is_toolkits(w) ? w->toolkit : c];
            [w->window invalidateCursorRectsForView:c];
        }
    }
    if (before == view) {
        // A click in the band leaves the toolkit with the keyboard and the pointer. Take them back.
        BdCanvas *c = view ? panes[view].canvas : nil;
        if (c.superview && !is_toolkits(w) && w->window.firstResponder == w->toolkit) [w->window makeFirstResponder:c];
        return 0;
    }
    // If it is no longer to be seen next to others, bd_view_lay comes next and puts it away.
    if (before && is_laid(&panes[before])) step_aside(before);
    else put_away(before);
    if (view) {
        take_in(w, view);
        __atomic_store_n(&panes[view].aside, 0, __ATOMIC_RELEASE);
    }
    w->front = view;
    w->untouched = YES;
    bring_forward(w);
    return 0;
}

// The canvases lie above the toolkit's view, so what it draws never has to make room. AppKit lists the windows that hang
// on this one on the way, which would keep each menu that was ever open without a pool.
int32_t bd_view_show(uint32_t window, uint32_t view, uint32_t under) {
    if (window >= BD_WINDOWS) return 0;
    @autoreleasepool { return show(window, view > BD_VIEWS ? 0 : view, under); }
}

static uint32_t lay(uint32_t window, double width, double height, const BdPane *all, size_t n) {
    if (!settle_in(&wins[window])) return 0;
    Win *w = &wins[window];
    if (n > BD_VIEWS) n = BD_VIEWS;
    if (n == w->laid_n && width == w->laid_w && height == w->laid_h && !memcmp(all, w->laid, n * sizeof *all)) return 0;
    uint32_t some = 0;
    BOOL same = n == w->laid_n;
    for (size_t i = 0; i < n; i++) {
        if (all[i].view && all[i].view <= BD_VIEWS) some |= 1u << all[i].view;
        same = same && all[i].view == w->laid[i].view;
    }
    memcpy(w->laid, all, n * sizeof *all);
    w->laid_n = (uint32_t)n, w->laid_w = width, w->laid_h = height;
    // On their way, which is most of the calls, they only have other places.
    if (same) return place(w), 0;
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        BOOL here = some >> i & 1;
        if (here) take_in(w, i);
        else if (win_with(&panes[i]) != w) continue;
        else if (i != w->front) {
            put_away(i);
            continue;
        }
        __atomic_store_n(&panes[i].laid, here, __ATOMIC_RELEASE);
        __atomic_store_n(&panes[i].aside, i != w->front, __ATOMIC_RELEASE);
        // The numbers over a small picture must not lie on the next one too.
        panes[i].canvas.clipsToBounds = here;
        // Its card has round corners, and a caption at the top. The canvas counts from the top. `place` says how round.
        if (!here) panes[i].canvas.layer.cornerRadius = 0;
        panes[i].canvas.layer.maskedCorners = kCALayerMinXMaxYCorner | kCALayerMaxXMaxYCorner;
    }
    w->picked = 0;
    bring_forward(w);
    return 0;
}

// Like the one in front, they lie above all that the toolkit draws.
uint32_t bd_view_lay(uint32_t window, float w, float h, const BdPane *all, size_t n) {
    if (window >= BD_WINDOWS) return 0;
    @autoreleasepool { return lay(window, w, h, all, n); }
}

uint32_t bd_view_picked(uint32_t window) {
    if (window >= BD_WINDOWS) return 0;
    uint32_t view = wins[window].picked;
    wins[window].picked = 0;
    char rung[16];
    while (view && bell[0] >= 0 && read(bell[0], rung, sizeof rung) > 0) {}
    return view;
}

int32_t bd_view_split(uint32_t window, uint32_t below, uint32_t typing) {
    if (window >= BD_WINDOWS || !settle_in(&wins[window])) return -1;
    Win *w = &wins[window];
    if (w->below != below) {
        w->below = below;
        place(w);
    }
    // The click came first, and the program is only now told of it.
    BOOL now = typing && !w->taken_back;
    w->taken_back = NO;
    if (w->typing == now) return now;
    w->typing = now;
    if (w->front && now) let_go(&panes[w->front]);
    BdCanvas *c = w->front ? panes[w->front].canvas : nil;
    if (c.superview) [w->window makeFirstResponder:is_toolkits(w) ? w->toolkit : c];
    return now;
}

void bd_view_pick(uint32_t view, uint32_t what, uint32_t value) {
    if (view && view <= BD_VIEWS) tell(&panes[view], BD_MENU, what, value, 0, 0);
}

BOOL bd_view_in_front(uint32_t view) {
    Win *w = view ? win_with(pane_of(view)) : NULL;
    return w && w->front == view && w->window.isKeyWindow;
}

int32_t bd_band(uint32_t window, uint32_t height, uint32_t from, uint32_t to) {
    band = height;
    if (window >= BD_WINDOWS || !settle_in(&wins[window])) return 0;
    Win *w = &wins[window];
    NSRect all = w->window.contentView.bounds;
    w->grip.frame = NSMakeRect(from, all.size.height - height, fmax(0, all.size.width - from - to), height);
    BOOL full = (w->window.styleMask & NSWindowStyleMaskFullScreen) != 0;
    // There is no band over a picture in full screen, but the captions of several may be there.
    w->grip.hidden = full && w->front;
    return full;
}

void bd_window(uint32_t window, uint32_t what) {
    if (window >= BD_WINDOWS) return;
    Win *w = &wins[window];
    if (what == BD_MINIMIZE) [w->window performMiniaturize:nil];
    if (what == BD_FILL) toggle_full(w);
    if (what == BD_ZOOM && w->window.styleMask & NSWindowStyleMaskFullScreen) toggle_full(w);
    else if (what == BD_ZOOM) [w->window performZoom:nil];
    if (what != BD_RAISE) return;
    if (w->window.miniaturized) [w->window deminiaturize:nil];
    [w->window makeKeyAndOrderFront:nil];
}

void bd_window_new(uint32_t window, uint32_t at_mouse) {
    if (!window || window >= BD_WINDOWS) return;
    forget(&wins[window]);
    awaited_by_mouse = at_mouse != 0;
    look();
    awaited_at = at_mouse ? NSEvent.mouseLocation : NSMakePoint(last.x + 32, main_top() - last.y - 32);
    await(&wins[window]);
}

NSWindow *bd_window_at(uint32_t window) { return window < BD_WINDOWS ? wins[window].window : nil; }

void bd_window_fold(uint32_t window) {
    bd_tab_unhint();
    if (window && window < BD_WINDOWS && wins[window].window) bd_tab_fold(wins[window].window);
}

static NSRect inside_of(NSWindow *w) { return [w convertRectToScreen:w.contentView.bounds]; }

uint32_t bd_float_room(uint32_t window, int32_t x, int32_t y, BdPlace *out) {
    @autoreleasepool {
        NSWindow *w = bd_window_at(window);
        if (!w.visible) return 0;
        NSRect in = inside_of(w);
        NSPoint at = NSMakePoint(NSMinX(in) + x, NSMaxY(in) - y);
        NSScreen *on = w.screen;
        for (NSScreen *s in NSScreen.screens)
            if (NSMouseInRect(at, s.frame, NO)) on = s;
        if (!on) return 0;
        // Nothing else is on a screen that the window fills.
        NSRect room = w.styleMask & NSWindowStyleMaskFullScreen ? on.frame : on.visibleFrame;
        *out = (BdPlace){(int32_t)lround(NSMinX(room) - NSMinX(in)), (int32_t)lround(NSMaxY(in) - NSMaxY(room)), (int32_t)lround(room.size.width), (int32_t)lround(room.size.height)};
        return 1;
    }
}

uint32_t bd_float(uint32_t id, uint32_t window, const BdPlace *at, uint32_t open) {
    // Called from outside of AppKit: a list of windows that waits for a pool would keep all of them, also those that close.
    @autoreleasepool {
        NSWindow *w = bd_window_at(window);
        int i = w ? find_float(id) : -1;
        if (i < 0) return 0;
        NSPanel *p = floats[i].panel;
        if (p.parentWindow != w) {
            if (!held_in) held_in = (void *)method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(constrainFrameRect:toScreen:)), (IMP)let_up);
            // Above that one, and not above other programs.
            p.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorIgnoresCycle;
            p.level = w.level;
            p.canHide = YES;
            [w addChildWindow:p ordered:NSWindowAbove];
        }
        floats[i].open = open != 0;
        if (p.ignoresMouseEvents == (open != 0)) p.ignoresMouseEvents = !open;
        NSRect in = inside_of(w);
        NSPoint corner = NSMakePoint(NSMinX(in) + at->x, NSMaxY(in) - at->y);
        if (open && (NSMinX(p.frame) != corner.x || NSMaxY(p.frame) != corner.y)) [p setFrameTopLeftPoint:corner];
        return 1;
    }
}

// ---------------------------------------------------------------- back to the tabs

void bd_window_home(uint32_t window, const BdHome *at, const uint8_t *name, size_t len) {
    if (window >= BD_WINDOWS || at->home >= BD_WINDOWS) return;
    wins[window].home = *at;
    wins[window].called = [[NSString alloc] initWithBytes:name length:len encoding:NSUTF8StringEncoding] ?: @"";
}

// Where the mouse is among the tabs it belongs to, unless another window lies over them there. -1: elsewhere.
static double over_tabs(const Win *w) {
    NSWindow *moving = w->window, *tabs = wins[w->home.home].window;
    NSPoint at = NSEvent.mouseLocation;
    NSRect all = tabs.frame;
    double top = NSMaxY(all) - w->home.top;
    if (!w->home.high || !tabs.visible || tabs.miniaturized || at.x < NSMinX(all) || at.x > NSMaxX(all) || at.y > top || at.y < top - w->home.high) return -1;
    double x = at.x - NSMinX(all);
    if (w->home.wide && (x < w->home.left || x >= w->home.left + (double)w->home.wide)) return -1;
    return [NSWindow windowNumberAtPoint:at belowWindowWithWindowNumber:moving.windowNumber] == tabs.windowNumber ? x : -1;
}

// AppKit moves the window and says nothing when it is let go. Over the tabs it lets them shine through, and a picture
// shows which place it would get.
static void follow(Win *w) {
    NSWindow *moving = w->window;
    NSPoint from = moving.frame.origin;
    __block double seen = 1;
    w->moves = YES;
    NSTimer *look = [NSTimer timerWithTimeInterval:1 / 60. repeats:YES block:^(NSTimer *t) {
        BOOL there = w->window == moving, held = there && NSEvent.pressedMouseButtons & 1;
        double x = there && !NSEqualPoints(from, moving.frame.origin) ? over_tabs(w) : -1;
        if (x >= 0) w->over = bd_tab_hint(&w->home, w->called, x) + 1;
        else if (there && w->over) {
            w->over = 0;
            bd_tab_unhint();
        }
        // Let go there, it stays like this until it is a tab.
        double now = x >= 0 ? 0.4 : 1;
        if (there && now != seen) {
            seen = now;
            [NSAnimationContext runAnimationGroup:^(NSAnimationContext *c) {
                c.duration = 0.14;
                moving.animator.alphaValue = now;
            }];
        }
        if (held) return;
        [t invalidate];
        if (there) w->moves = NO;
        if (x >= 0) w->dropped = w->over;
    }];
    [NSRunLoop.mainRunLoop addTimer:look forMode:NSRunLoopCommonModes];
}

int32_t bd_window_over(uint32_t window) {
    if (window >= BD_WINDOWS || (!wins[window].over && !wins[window].moves)) return -2;
    return wins[window].over - 1;
}

int32_t bd_window_dropped(uint32_t window) {
    if (window >= BD_WINDOWS) return -1;
    int32_t at = wins[window].dropped - 1;
    wins[window].dropped = 0;
    if (at >= 0) wins[window].over = 0;
    return at;
}

int32_t bd_view_open(uint32_t view, const BdView *o) {
    Pane *p = pane_of(view);
    if (p == panes) return 0;
    bd_queue_clear(&bd_queues[view]);
    p->view = *o;
    __atomic_store_n(&p->counting, 0, __ATOMIC_RELAXED);
    p->allowed = 0;
    p->picture_w = p->picture_h = 0;
    if (o->hidden) return 1;
    static dispatch_once_t once;
    static BOOL ready;
    dispatch_once(&once, ^{
        ready = open_gpu();
    });
    if (!ready) return 0;
    dispatch_async(dispatch_get_main_queue(), ^{
        // Made on any other thread, a layer takes every frame and never shows one.
        CAMetalLayer *l = [CAMetalLayer layer];
        l.device = gpu;
        l.pixelFormat = MTLPixelFormatBGRA8Unorm;
        l.framebufferOnly = YES;
        l.displaySyncEnabled = NO; // show each frame as soon as it is ready
        l.maximumDrawableCount = 2; // with a third, pictures reach the screen a refresh later
        l.opaque = YES;
        CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        l.colorspace = rgb;
        CGColorSpaceRelease(rgb);
        dispatch_async(drawing, ^{
            p->layer = l;
            p->crowded = 0;
        });
        memset(p->held, 0, sizeof p->held);
        p->buttons = 0;
        p->cursor = nil;
        p->canvas = [[BdCanvas alloc] initWithPane:p layer:l];
        p->canvas.clipsToBounds = is_laid(p);
        if (win_with(p)) bring_forward(win_with(p));
    });
    return 1;
}

void bd_view_close(uint32_t view) {
    Pane *p = pane_of(view);
    close_decoder(p);
    if (p->format) CFRelease(p->format);
    p->format = NULL;
    pthread_mutex_lock(&p->lock);
    if (p->picture) CVPixelBufferRelease(p->picture);
    p->picture = NULL, p->cleared = NO;
    pthread_mutex_unlock(&p->lock);
    if (p->view.hidden || !drawing) return;
    dispatch_sync(drawing, ^{
        p->layer = nil;
    });
    dispatch_async(dispatch_get_main_queue(), ^{
        BdCanvas *c = p->canvas;
        p->canvas = nil;
        // A view closed right after it was opened only got its layer by now.
        dispatch_async(drawing, ^{
            p->layer = nil;
        });
        Win *w = win_of(c.window);
        if (w && w->window.firstResponder == c) [w->window makeFirstResponder:w->toolkit];
        [c removeFromSuperview];
    });
}

void bd_view_scale(uint32_t view, uint32_t scale) {
    Pane *p = pane_of(view);
    p->view.scale = scale;
    refresh_cursor(p);
    draw_soon(p);
}

void bd_view_allow(uint32_t view, uint32_t bits) {
    pane_of(view)->allowed = bits; // draggingUpdated comes several times a second, also when nothing moves
    refresh_cursor(pane_of(view));
}

void bd_view_stats(uint32_t view, const uint8_t *text, size_t len) {
    Pane *p = pane_of(view);
    __atomic_store_n(&p->counting, len > 0, __ATOMIC_RELAXED);
    if (p->view.hidden) return;
    NSString *t = [[NSString alloc] initWithBytes:text length:len encoding:NSUTF8StringEncoding];
    dispatch_async(dispatch_get_main_queue(), ^{
        [p->canvas showStats:t];
    });
}

void bd_view_cursor(uint32_t view, uint32_t size, uint32_t hot, uint32_t scale, const uint8_t *rgba, size_t len) {
    Pane *p = pane_of(view);
    if (p->view.hidden) return;
    uint32_t w = size >> 16, h = size & 0xFFFF;
    NSData *px = len ? [NSData dataWithBytes:rgba length:len] : nil;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSBitmapImageRep *rep = nil;
        uint32_t s = scale ? scale : 1;
        if (px && w && h && px.length >= (size_t)w * h * 4) {
            rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w pixelsHigh:h bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:0 bytesPerRow:w * 4 bitsPerPixel:32];
            memcpy(rep.bitmapData, px.bytes, (size_t)w * h * 4);
        }
        // No shape means the remote hides its pointer, so this one hides too.
        NSImage *img = [[NSImage alloc] initWithSize:rep ? NSMakeSize((double)w / s, (double)h / s) : NSMakeSize(1, 1)];
        if (rep) [img addRepresentation:rep];
        p->cursor = [[NSCursor alloc] initWithImage:img hotSpot:rep ? NSMakePoint((double)(hot >> 16) / s, (double)(hot & 0xFFFF) / s) : NSZeroPoint];
        if (p->canvas) [p->canvas.window invalidateCursorRectsForView:p->canvas];
    });
}

void bd_screen(BdDisplay *d) {
    // Works before any window exists, and without an NSApplication.
    BdDisplay all[16] = {{1920, 1080, 60, 0}};
    uint32_t n = bd_displays(all, 16);
    *d = all[0];
    // The window can go to any of them.
    for (uint32_t i = 1; i < n && i < 16; i++) d->hdr |= all[i].hdr;
}
