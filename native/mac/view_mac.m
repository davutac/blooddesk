// macOS viewer: VideoToolbox -> Metal, inside the window the toolkit made; keyboard and mouse, sound.
#import "../bd_bits.h"
#import "../bd_corner.h"
#import "../bd_keys.h"
#import "../bd_layout.h"
#import "../bd_queue.h"
#import "../bd_sound.h"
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
    int counting;             // atomic. The numbers over the picture need BD_SHOWN
    uint32_t allowed;
    pthread_mutex_t lock;     // guards the picture
    CVPixelBufferRef picture;
    uint32_t picture_ts, picture_at; // when it was made there, and decoded here
    BOOL picture_hdr;
    double picture_w, picture_h;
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
} Pane;

static Pane panes[BD_VIEWS + 1] = {[0 ... BD_VIEWS] = {.lock = PTHREAD_MUTEX_INITIALIZER}};
static uint32_t front; // atomic, written by the main thread. 0: none
static BOOL untouched; // the view in front has not been clicked since it came there
static BOOL covered;   // the toolkit shows something over it, and has the mouse and the keyboard

static Pane *pane_of(uint32_t view) { return &panes[view && view <= BD_VIEWS ? view : 0]; }
static uint32_t side_of(const Pane *p) { return (uint32_t)(p - panes); }
static BOOL is_front(const Pane *p) { return __atomic_load_n(&front, __ATOMIC_ACQUIRE) == side_of(p); }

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
    "struct U { float4 rect; float4 range; };\n"
    "vertex V vs(uint i [[vertex_id]], constant U &u [[buffer(0)]]) {\n"
    "  float2 c = float2(i & 1, i >> 1);\n"
    "  return { float4(mix(u.rect.xy, u.rect.zw, c), 0, 1), c };\n"
    "}\n"
    "fragment float4 fs(V v [[stage_in]], constant U &u [[buffer(0)]], texture2d<float> luma [[texture(0)]], texture2d<float> chroma [[texture(1)]]) {\n"
    "  constexpr sampler s(filter::linear, address::clamp_to_edge);\n"
    "  float y = (luma.sample(s, v.uv).r - u.range.x) * u.range.y;\n"
    "  float2 c = (chroma.sample(s, v.uv).rg - u.range.z) * u.range.w;\n"
    "  return float4(y + 1.5748 * c.y, y - 0.1873 * c.x - 0.4681 * c.y, y + 1.8556 * c.x, 1);\n"
    "}\n"
    // The colours of BT.2100 (PQ), as light in the colours of sRGB: 1 is the white of ordinary windows, and
    // what is outside those colours is negative.
    "fragment float4 fs_hdr(V v [[stage_in]], constant U &u [[buffer(0)]], texture2d<float> luma [[texture(0)]], texture2d<float> chroma [[texture(1)]]) {\n"
    "  constexpr sampler s(filter::linear, address::clamp_to_edge);\n"
    "  float y = (luma.sample(s, v.uv).r - u.range.x) * u.range.y;\n"
    "  float2 c = (chroma.sample(s, v.uv).rg - u.range.z) * u.range.w;\n"
    "  float3 e = saturate(float3(y + 1.4746 * c.y, y - 0.16455 * c.x - 0.57135 * c.y, y + 1.8814 * c.x));\n"
    "  float3 p = pow(e, 1 / 78.84375);\n"
    "  float3 l = pow(max(p - 0.8359375, 0) / (18.8515625 - 18.6875 * p), 1 / 0.1593017578125) * (10000.0 / WHITE);\n"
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

static BdRect rect_in(const Pane *v, CGSize s) { return bd_layout(v->view.scale, s.width, s.height, v->picture_w, v->picture_h, v->mouse_x, v->mouse_y); }

// Draws a picture into `r` of a texture. `hold` has to be let go once the graphics chip is done.
static BOOL put_picture(id<MTLCommandBuffer> cb, id<MTLTexture> to, CVPixelBufferRef p, BOOL hdr, BdRect r, CVMetalTextureRef hold[2]) {
    OSType f = CVPixelBufferGetPixelFormatType(p);
    BOOL ten = f == kCVPixelFormatType_422YpCbCr10BiPlanarVideoRange || f == kCVPixelFormatType_422YpCbCr10BiPlanarFullRange || f == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange || f == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    BOOL full = f == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange || f == kCVPixelFormatType_422YpCbCr10BiPlanarFullRange || f == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    id<MTLTexture> y = plane(p, 0, ten ? MTLPixelFormatR16Unorm : MTLPixelFormatR8Unorm, &hold[0]);
    id<MTLTexture> c = plane(p, 1, ten ? MTLPixelFormatRG16Unorm : MTLPixelFormatRG8Unorm, &hold[1]);
    if (!to || !y || !c) return NO;
    // Ten bit samples sit in the high bits of sixteen.
    float unit = ten ? 65535.f / 64.f / 1023.f : 1.f, top = ten ? 1023.f : 255.f, step = ten ? 4.f : 1.f, w = to.width, h = to.height;
    struct {
        float rect[4], range[4];
    } u = {{(float)(r.x / w * 2 - 1), (float)(1 - r.y / h * 2), (float)((r.x + r.w) / w * 2 - 1), (float)(1 - (r.y + r.h) / h * 2)},
           {full ? 0 : 16 * step / top / unit, full ? unit : unit * top / (219 * step), 128 * step / top / unit, full ? unit : unit * top / (224 * step)}};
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

static void draw_now(Pane *v) {
    CAMetalLayer *layer = v->layer;
    if (!layer) return;
    pthread_mutex_lock(&v->lock);
    BOOL any = v->picture != NULL, hdr = v->picture_hdr;
    uint32_t ts = v->picture_ts;
    pthread_mutex_unlock(&v->lock);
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
    BOOL drawn = d && put_picture(cb, d.texture, p, hdr, rect_in(v, size), hold);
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

static void refresh_cursor(Pane *v);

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
    if (resized) refresh_cursor(v);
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

// Splits off the parameter sets in front of a key frame. Blood already checked every length.
static size_t hevc_sets(const uint8_t *data, size_t len, CMVideoFormatDescriptionRef *f) {
    const uint8_t *set[8];
    size_t set_len[8], n = 0, at = 0;
    while (at + 5 <= len) {
        uint32_t size = be32(data + at);
        int type = data[at + 4] >> 1 & 0x3F;
        if (type < 32 || type > 34 || n == 8) break;
        set[n] = data + at + 4, set_len[n++] = size;
        at += 4 + size;
    }
    if (n >= 3) CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, n, set, set_len, 4, NULL, f);
    return at;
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
    size_t skip = key && !av1 ? hevc_sets(data, len, &f) : 0;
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

uint32_t bd_decoders(void) {
    uint32_t d = 0;
    if (VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC)) d |= BD_HEVC;
#if defined(__arm64__)
    // Every Apple silicon decoder takes 10 bit, and 4:2:2.
    if (d) d |= BD_HEVC_422 | BD_HEVC_HDR;
#endif
    if (VTIsHardwareDecodeSupported(kCMVideoCodecType_AV1)) d |= BD_AV1 | BD_AV1_HDR;
    return d;
}

// ---------------------------------------------------------------- sound

static BdSound sound;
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
    bd_sound_play(&sound, io->mBuffers[0].mData, frames);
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
static void hush(void) {
    pthread_mutex_lock(&sound_lock);
    if (speaking) AudioOutputUnitStop(speaker);
    speaking = NO;
    bd_sound_drop(&sound);
    pthread_mutex_unlock(&sound_lock);
}

void bd_view_audio(uint32_t view, uint32_t lost, const uint8_t *data, size_t len) {
    Pane *v = pane_of(view);
    if (v->view.hidden || !is_front(v)) return;
    pthread_mutex_lock(&sound_lock);
    if (!speaker) open_speaker();
    if (speaker && !speaking && is_front(v)) speaking = !AudioOutputUnitStart(speaker);
    if (speaking && bd_sound_put(&sound, data, (uint32_t)(len / 4), lost)) bd_echo_mark();
    pthread_mutex_unlock(&sound_lock);
}

void bd_sound_told(BdHeard *out) { *out = (BdHeard){bd_sound_get(&sound.held) * 125 / 6, bd_sound_get(&sound.gaps)}; }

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

// The free part of the band of tabs moves the window, as a title bar does.
@interface BdGrip : NSView
@end

static NSWindow *window;
static NSView *toolkit; // draws everything that is not a canvas
static BdGrip *grip;
static uint32_t band = 52;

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

static BOOL filled; // the window fills the screen, and is not on its way there or back

static void toggle_full(void) {
    if (front) let_go(&panes[front]);
    [window toggleFullScreen:nil];
}

// Control-Command-F, as everywhere on a Mac. With Option too, as it used to be here.
static BOOL is_full_key(NSEvent *e) {
    const NSEventModifierFlags both = NSEventModifierFlagControl | NSEventModifierFlagCommand;
    return e.type == NSEventTypeKeyDown && e.keyCode == 0x03 && (e.modifierFlags & (both | NSEventModifierFlagShift)) == both;
}

// The button that leaves it. bd_corner.h says when it shows.
@interface BdCorner : NSView
@end

// A window of its own, or what macOS slides in at the top of the screen would cover it.
static NSPanel *corner;
static NSTimer *corner_timer; // for as long as it shows
static double corner_until;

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
    toggle_full();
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
    if (inside) toggle_full();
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

static void open_corner(void) {
    corner = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, BD_CORNER_SIZE, BD_CORNER_SIZE) styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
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
}

static void fade_corner(double to, double seconds, void (^then)(void)) {
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *c) {
        c.duration = seconds;
        c.timingFunction = [CAMediaTimingFunction functionWithControlPoints:0.23:1:0.32:1];
        corner.animator.alphaValue = to;
    } completionHandler:then];
}

static void drop_corner(void) {
    [corner_timer invalidate];
    corner_timer = nil;
    [corner orderOut:nil];
}

static BOOL is_in_corner(NSPoint at, BOOL shown) {
    NSRect all = window.frame;
    return bd_in_corner(NSMaxX(all) - at.x, NSMaxY(all) - at.y, shown);
}

static void show_corner(double seconds) {
    corner_until = CACurrentMediaTime() + seconds;
    if (corner_timer) return;
    if (!corner) open_corner();
    NSRect all = window.frame;
    [corner setFrameOrigin:NSMakePoint(NSMaxX(all) - BD_CORNER_RIGHT - BD_CORNER_SIZE, NSMaxY(all) - BD_CORNER_TOP - BD_CORNER_SIZE)];
    if (!corner.visible) corner.alphaValue = 0;
    [corner orderFrontRegardless];
    fade_corner(1, BD_CORNER_IN, nil);
    corner_timer = [NSTimer timerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *t) {
        double now = CACurrentMediaTime();
        if (is_in_corner(NSEvent.mouseLocation, YES)) corner_until = fmax(corner_until, now + BD_CORNER_STAY);
        if (now < corner_until) return;
        [corner_timer invalidate];
        corner_timer = nil;
        fade_corner(0, BD_CORNER_OUT, ^{
            // The mouse may have brought it back since.
            if (!corner_timer) [corner orderOut:nil];
        });
    }];
    [NSRunLoop.mainRunLoop addTimer:corner_timer forMode:NSRunLoopCommonModes];
}

// Only over a remote screen: everywhere else the band has such a button.
static void settle_corner(void) {
    static BOOL was;
    BOOL now = filled && front;
    if (now && !was) show_corner(BD_CORNER_FIRST);
    if (!now) drop_corner();
    was = now;
}

// ---------------------------------------------------------------- views

static NSColor *grey(uint32_t level, double alpha) { return color_of(level * 0x010101, alpha); }

@implementation BdStats
- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(NSPoint)p { return nil; }
// Names in grey, values and whole sentences in white, one under the other.
- (NSAttributedString *)lines {
    NSMutableParagraphStyle *columns = [NSMutableParagraphStyle new];
    columns.tabStops = @[ [[NSTextTab alloc] initWithTextAlignment:NSTextAlignmentLeft location:104 options:@{}] ];
    columns.minimumLineHeight = columns.maximumLineHeight = 18;
    NSFont *font = [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightRegular];
    NSMutableAttributedString *all = [[NSMutableAttributedString alloc] initWithString:self.text attributes:@{NSFontAttributeName : font, NSParagraphStyleAttributeName : columns, NSForegroundColorAttributeName : grey(0x9E, 1)}];
    [self.text enumerateSubstringsInRange:NSMakeRange(0, self.text.length) options:NSStringEnumerationByLines usingBlock:^(NSString *line, NSRange r, NSRange whole, BOOL *stop) {
        NSUInteger tab = [line rangeOfString:@"\t"].location;
        if (tab == NSNotFound) tab = 0;
        [all addAttribute:NSForegroundColorAttributeName value:grey(0xEC, 1) range:NSMakeRange(r.location + tab, r.length - tab)];
    }];
    return all;
}
- (void)setText:(NSString *)text {
    _text = [text copy];
    self.accessibilityLabel = text;
    self.frame = NSMakeRect(12, 12, 276, ceil([[self lines] boundingRectWithSize:NSMakeSize(1000, 1000) options:NSStringDrawingUsesLineFragmentOrigin].size.height) + 18);
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
    [grey(0x0F, 0.82) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:8 yRadius:8] fill];
    [[self lines] drawWithRect:NSInsetRect(self.bounds, 12, 9) options:NSStringDrawingUsesLineFragmentOrigin];
}
@end

@implementation BdCanvas {
    Pane *pane;
    CAMetalLayer *metal;
    BdStats *stats;
}
- (instancetype)initWithPane:(Pane *)p layer:(CAMetalLayer *)l {
    pane = p;
    metal = l;
    self = [super initWithFrame:NSZeroRect];
    self.wantsLayer = YES;
    self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
    self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.hidden = YES;
    self.accessibilityElement = YES;
    self.accessibilityRole = NSAccessibilityImageRole;
    self.accessibilityLabel = @"Remote screen";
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
- (void)updateLayer { draw_soon(pane); }
// Matches the layer to the view.
- (void)settle {
    double k = self.window.backingScaleFactor ?: 2;
    metal.contentsScale = k;
    metal.drawableSize = CGSizeMake(self.bounds.size.width * k, self.bounds.size.height * k);
    [self.window invalidateCursorRectsForView:self];
    draw_soon(pane);
}
- (void)setFrameSize:(NSSize)s {
    [super setFrameSize:s];
    [self settle];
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
    if (covered) {
        [self addCursorRect:self.bounds cursor:NSCursor.arrowCursor];
        return;
    }
    double k = metal.contentsScale ?: 2;
    BdRect r = rect_in(pane, metal.drawableSize);
    [self addCursorRect:NSIntersectionRect(self.bounds, NSMakeRect(r.x / k, r.y / k, r.w / k, r.h / k)) cursor:[self pointer]];
}
- (BOOL)locate:(NSEvent *)e x:(uint32_t *)x y:(uint32_t *)y {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    double k = metal.contentsScale ?: 2;
    CGSize s = metal.drawableSize;
    pane->mouse_x = p.x * k, pane->mouse_y = p.y * k;
    BdRect r = rect_in(pane, s);
    if (pane->view.scale >= 10 && (r.w > s.width || r.h > s.height)) draw_soon(pane);
    return bd_to_picture(r, pane->mouse_x, pane->mouse_y, x, y);
}
- (void)moved:(NSEvent *)e {
    uint32_t x, y;
    BOOL inside = [self locate:e x:&x y:&y];
    // The view underneath has a cursor for the whole window, and sometimes it wins.
    NSCursor *c = inside ? [self pointer] : NSCursor.arrowCursor;
    if (NSCursor.currentCursor != c) [c set];
    if (inside || pane->buttons) tell(pane, BD_MOVE, 0, 0, x, y);
    if (filled && !corner_timer && !NSEvent.pressedMouseButtons && is_in_corner([window convertPointToScreen:e.locationInWindow], NO)) show_corner(BD_CORNER_STAY);
}
- (void)button:(NSEvent *)e down:(BOOL)down {
    if (down && !self.window.isKeyWindow) {
        // Only the left button does this by itself.
        [NSApp activate];
        [self.window makeKeyAndOrderFront:nil];
        return;
    }
    // The rest of a double click that brought up this view was not meant for it.
    if (down && untouched && e.clickCount > 1) return;
    if (down) untouched = NO;
    uint32_t x, y, b = (uint32_t)e.buttonNumber;
    BOOL inside = [self locate:e x:&x y:&y];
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
    // A wheel click on a plain mouse counts lines, a trackpad counts points.
    double k = e.hasPreciseScrollingDeltas ? 10 : 160;
    int32_t dx = (int32_t)lround(e.scrollingDeltaX * k), dy = (int32_t)lround(e.scrollingDeltaY * k);
    if (dx || dy) tell(pane, BD_WHEEL, (uint32_t)dx, (uint32_t)dy, 0, 0);
}
@end

// Any thread.
static void refresh_cursor(Pane *v) {
    if (v->view.hidden) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (v->canvas) [window invalidateCursorRectsForView:v->canvas];
    });
}

// ---------------------------------------------------------------- window

@implementation BdGrip
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (void)mouseDown:(NSEvent *)e {
    if (e.clickCount != 2) {
        [self.window performWindowDragWithEvent:e];
        return;
    }
    NSString *act = [NSUserDefaults.standardUserDefaults stringForKey:@"AppleActionOnDoubleClick"];
    if ([act isEqualToString:@"Minimize"]) [self.window performMiniaturize:nil];
    else if (![act isEqualToString:@"None"]) [self.window performZoom:nil];
}
@end

static BOOL no(id self, SEL _cmd) { return NO; }

static NSEvent *remote_key(NSEvent *e) {
    if (!window || NSApp.keyWindow != window) return e;
    if (is_full_key(e)) {
        if (!e.isARepeat) toggle_full();
        return nil;
    }
    if (!front || covered) return e;
    on_key_event(&panes[front], e);
    return nil;
}

// The toolkit keeps modifier keys to itself, before any monitor hears of them. So they are read here,
// as they leave the queue, and then go on to the toolkit.
static NSEvent *(*take_event)(id, SEL, NSEventMask, NSDate *, NSRunLoopMode, BOOL);
static NSEvent *next_event(id self, SEL _cmd, NSEventMask mask, NSDate *until, NSRunLoopMode mode, BOOL dequeue) {
    NSEvent *e = take_event(self, _cmd, mask, until, mode, dequeue);
    if (dequeue && e.type == NSEventTypeFlagsChanged) remote_key(e);
    return e;
}

// ---------------------------------------------------------------- where the window is

static BdPlace wanted, last;
static void (*center)(id, SEL);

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

// The toolkit centres its window before it shows it. This one time the window goes elsewhere.
static void put(NSWindow *self, SEL _cmd) {
    method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(center)), (IMP)center);
    [self setFrameTopLeftPoint:NSMakePoint(wanted.x, main_top() - wanted.y)];
}

// The size is the toolkit's business: it makes the window as large as it is told.
void bd_window_put(const BdPlace *at, uint32_t zoomed) {
    (void)zoomed; // here that is a size like any other
    wanted = *at;
    if (wanted.w > 0 && !center) center = (void *)method_setImplementation(class_getInstanceMethod(NSWindow.class, @selector(center)), (IMP)put);
}

// On its way into full screen the window may have the size already, but not yet the style.
static void look(void) {
    if (!(window.styleMask & NSWindowStyleMaskFullScreen) && !NSEqualRects(window.frame, window.screen.frame)) last = place_of(window.frame);
}

int32_t bd_window_where(BdPlace *out) {
    if (window) look();
    *out = last;
    return last.w > 0;
}

// Full screen has no band: the picture gets everything.
static void place(Pane *p) {
    NSRect r = window.contentView.bounds;
    if (!(window.styleMask & NSWindowStyleMaskFullScreen)) r.size.height -= band;
    p->canvas.frame = r;
}

// Finds the toolkit's window and makes room in it. Until there is one, this does nothing.
static BOOL settle_in(void) {
    if (window) return YES;
    for (NSWindow *w in NSApp.windows)
        for (NSView *v in w.contentView.subviews)
            if ([v.className isEqualToString:@"UiMetalView"]) window = w, toolkit = v;
    if (!window) return NO;
    // The tabs sit where AppKit expects a title bar, and a press on a tab must not move the window.
    class_addMethod(toolkit.class, @selector(mouseDownCanMoveWindow), (IMP)no, "c@:");
    grip = [BdGrip new];
    grip.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [window.contentView addSubview:grip positioned:NSWindowAbove relativeTo:nil];
    // While a remote screen is in front every key goes to it, including shortcuts a menu would take.
    [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown | NSEventMaskKeyUp handler:^NSEvent *(NSEvent *e) { return remote_key(e); }];
    Method next = class_getInstanceMethod(object_getClass(NSApp), @selector(nextEventMatchingMask:untilDate:inMode:dequeue:));
    take_event = (void *)method_setImplementation(next, (IMP)next_event);
    NSNotificationCenter *news = NSNotificationCenter.defaultCenter;
    [news addObserverForName:NSWindowDidResignKeyNotification object:window queue:nil usingBlock:^(NSNotification *n) {
        if (front) let_go(&panes[front]);
    }];
    for (NSNotificationName name in @[ NSWindowDidEnterFullScreenNotification, NSWindowDidExitFullScreenNotification ])
        [news addObserverForName:name object:window queue:nil usingBlock:^(NSNotification *n) {
            filled = (window.styleMask & NSWindowStyleMaskFullScreen) != 0;
            for (uint32_t i = 1; i <= BD_VIEWS; i++)
                if (panes[i].canvas) place(&panes[i]);
            settle_corner();
        }];
    [news addObserverForName:NSWindowWillExitFullScreenNotification object:window queue:nil usingBlock:^(NSNotification *n) {
        filled = NO;
        settle_corner();
    }];
    [news addObserverForName:NSWindowWillCloseNotification object:window queue:nil usingBlock:^(NSNotification *n) {
        look();
        __atomic_store_n(&front, 0, __ATOMIC_RELEASE);
        for (uint32_t i = 1; i <= BD_VIEWS; i++) panes[i].canvas = nil;
        filled = NO;
        settle_corner();
        window = nil, toolkit = nil, grip = nil;
    }];
    return YES;
}

// Shows the canvas of the view in front, once it has one.
static void bring_forward(void) {
    if (!settle_in()) return;
    for (uint32_t i = 1; i <= BD_VIEWS; i++) {
        BdCanvas *c = panes[i].canvas;
        if (!c) continue;
        if (c.superview != window.contentView) [window.contentView addSubview:c positioned:NSWindowBelow relativeTo:grip];
        if (i == front) place(&panes[i]);
        c.hidden = i != front;
    }
    BdCanvas *c = front ? panes[front].canvas : nil;
    [window makeFirstResponder:covered ? toolkit : c ?: toolkit];
    [c settle];
    settle_corner();
}

// The canvases lie above the toolkit's view, so what it draws never has to make room.
int32_t bd_view_show(uint32_t view, uint32_t under) {
    if (view > BD_VIEWS) view = 0;
    uint32_t before = front;
    if (covered != (under != 0)) {
        covered = under != 0;
        if (before && covered) let_go(&panes[before]);
        BdCanvas *c = before ? panes[before].canvas : nil;
        if (c.superview) {
            [window makeFirstResponder:covered ? toolkit : c];
            [window invalidateCursorRectsForView:c];
        }
    }
    if (before == view) {
        // A click in the band leaves the toolkit with the keyboard and the pointer. Take them back.
        BdCanvas *c = view ? panes[view].canvas : nil;
        if (c.superview && !covered && window.firstResponder == toolkit) [window makeFirstResponder:c];
        return 0;
    }
    if (before) let_go(&panes[before]);
    __atomic_store_n(&front, view, __ATOMIC_RELEASE);
    untouched = YES;
    hush();
    bring_forward();
    return 0;
}

void bd_view_pick(uint32_t view, uint32_t what, uint32_t value) {
    if (view && view <= BD_VIEWS) tell(&panes[view], BD_MENU, what, value, 0, 0);
}

BOOL bd_view_in_front(uint32_t view) { return view && view == front && window.isKeyWindow; }

int32_t bd_band(uint32_t height, uint32_t from, uint32_t to) {
    band = height;
    if (!settle_in()) return 0;
    NSRect all = window.contentView.bounds;
    grip.frame = NSMakeRect(from, all.size.height - height, fmax(0, all.size.width - from - to), height);
    return (window.styleMask & NSWindowStyleMaskFullScreen) != 0;
}

void bd_window(uint32_t what) {
    if (what == BD_MINIMIZE) [window performMiniaturize:nil];
    if (what == BD_FILL) toggle_full();
    if (what == BD_ZOOM && window.styleMask & NSWindowStyleMaskFullScreen) toggle_full();
    else if (what == BD_ZOOM) [window performZoom:nil];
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
        bring_forward();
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
    p->picture = NULL;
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
        if (c && window.firstResponder == c) [window makeFirstResponder:toolkit];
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
    pane_of(view)->allowed = bits;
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
        if (p->canvas) [window invalidateCursorRectsForView:p->canvas];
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
