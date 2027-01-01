// macOS host: ScreenCaptureKit -> VideoToolbox, system sound, input injection, pointer shapes.
#import "../bd_hand.h"
#import "../bd_keys.h"
#import "../bd_queue.h"
#import "../bd_sound.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <CoreMedia/CoreMedia.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <VideoToolbox/VideoToolbox.h>

BdQueue bd_queues[BD_SIDES] = {[0 ... BD_SIDES - 1] = BD_QUEUE_INIT};

int32_t bd_wait(uint32_t side, BdEvent *ev, uint32_t timeout_ms) { return side < BD_SIDES && bd_queue_wait(&bd_queues[side], ev, timeout_ms); }
void bd_take(uint32_t side, uint8_t *buf, size_t len) {
    if (side < BD_SIDES) bd_queue_take(&bd_queues[side], buf, len);
}
void bd_poke(uint32_t side) {
    if (side < BD_SIDES) bd_push(&bd_queues[side], (BdEvent){.kind = BD_POKE}, NULL, 0);
}

static BdQueue *const out = &bd_queues[BD_HOST];

uint32_t bd_clock_us(void) { return (uint32_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000); }

static uint32_t to_us(CMTime t) { return (uint32_t)(uint64_t)(CMTimeGetSeconds(t) * 1e6); }

// ---------------------------------------------------------------- encoder

// Everything below runs on `work`, except the encoder's own output callback.
static dispatch_queue_t work;
static BdCapture want;
static VTCompressionSessionRef encoder;
static uint32_t enc_w, enc_h, enc_codec;
static uint32_t shown;    // key of the display that is being captured
static uint32_t shown_id; // atomic: what the system calls that one until it goes. 0: there is none
static uint32_t enc_key; // atomic: and of the one in the encoder
static uint32_t opened; // atomic: tells callbacks of an old encoder from the current one
static CVPixelBufferRef last_frame;
static BOOL waiting; // the last frame has yet to go into the encoder
static uint32_t waiting_ts;
static BOOL key_wanted;
static int in_encoder; // atomic
static uint32_t busy_us;      // atomic: how long the encoder takes for a frame, smoothed
static uint32_t busy_from_us; // atomic: when it started on the one it is at
static dispatch_source_t place; // fires when the waiting frame should go in
static int refine_left;
static uint64_t frame_serial;
static int64_t pts;

static uint8_t *put_unit(uint8_t *p, const uint8_t *data, size_t len) {
    p[0] = (uint8_t)(len >> 24), p[1] = (uint8_t)(len >> 16), p[2] = (uint8_t)(len >> 8), p[3] = (uint8_t)len;
    memcpy(p + 4, data, len);
    return p + 4 + len;
}

static void send_in(void *unused);

static void on_encoded(void *ctx, void *src, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sb) {
    // Before looking whether this encoder is still the one: the next one may be for another display.
    uint32_t key_of = __atomic_load_n(&enc_key, __ATOMIC_ACQUIRE);
    if ((uintptr_t)ctx != __atomic_load_n(&opened, __ATOMIC_ACQUIRE)) return;
    // It started on this frame when that went in, or when the one before came out.
    uint32_t now = bd_clock_us(), alone = now - (uint32_t)((uintptr_t)src >> 32), after = now - __atomic_exchange_n(&busy_from_us, now, __ATOMIC_RELAXED);
    uint32_t took = alone < after ? alone : after, busy = __atomic_load_n(&busy_us, __ATOMIC_RELAXED);
    __atomic_store_n(&busy_us, busy ? (busy * 7 + took) / 8 : took, __ATOMIC_RELAXED);
    __atomic_sub_fetch(&in_encoder, 1, __ATOMIC_RELAXED);
    dispatch_async_f(work, NULL, send_in);
    if (status || !sb) return;
    CFArrayRef atts = CMSampleBufferGetSampleAttachmentsArray(sb, false);
    BOOL key = YES;
    if (atts && CFArrayGetCount(atts)) key = !CFDictionaryContainsKey(CFArrayGetValueAtIndex(atts, 0), kCMSampleAttachmentKey_NotSync);
    CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sb);
    size_t len = bb ? CMBlockBufferGetDataLength(bb) : 0;
    if (!len) return;
    CMFormatDescriptionRef fd = CMSampleBufferGetFormatDescription(sb);
    const uint8_t *set[8];
    size_t set_len[8], sets = 0, extra = 0;
    FourCharCode type = CMFormatDescriptionGetMediaSubType(fd);
    if (key && type != kCMVideoCodecType_AV1) {
        OSStatus (*get)(CMFormatDescriptionRef, size_t, const uint8_t **, size_t *, size_t *, int *) = type == kCMVideoCodecType_H264 ? CMVideoFormatDescriptionGetH264ParameterSetAtIndex : CMVideoFormatDescriptionGetHEVCParameterSetAtIndex;
        get(fd, 0, NULL, NULL, &sets, NULL);
        if (sets > 8) sets = 8;
        for (size_t i = 0; i < sets; i++) {
            if (get(fd, i, &set[i], &set_len[i], NULL, NULL)) return;
            extra += 4 + set_len[i];
        }
    }
    uint8_t *buf = malloc(extra + len), *p = buf;
    if (!buf) return;
    for (size_t i = 0; i < sets; i++) p = put_unit(p, set[i], set_len[i]);
    CMBlockBufferCopyDataBytes(bb, 0, len, p);
    BdEvent ev = {.kind = BD_VIDEO, .a = key, .b = enc_codec, .c = key_of, .ts = (uint32_t)(uintptr_t)src, .len = (uint32_t)(extra + len)};
    bd_push_owned(out, ev, buf);
}

static void set_rate(void) {
    // An average, with bursts held to one and a half times that over any half second.
    int64_t bits = (int64_t)want.kbps * 1000;
    VTSessionSetProperty(encoder, kVTCompressionPropertyKey_AverageBitRate, (__bridge CFTypeRef) @(bits));
    VTSessionSetProperty(encoder, kVTCompressionPropertyKey_DataRateLimits, (__bridge CFTypeRef) @[ @(bits * 3 / 32), @0.5 ]);
    VTSessionSetProperty(encoder, kVTCompressionPropertyKey_ExpectedFrameRate, (__bridge CFTypeRef) @(want.fps));
}

static void close_encoder(void) {
    if (!encoder) return;
    VTCompressionSessionInvalidate(encoder);
    CFRelease(encoder);
    encoder = NULL;
    __atomic_add_fetch(&opened, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&in_encoder, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&busy_us, 0, __ATOMIC_RELAXED);
}

// 4:2:2 would keep coloured text sharp in HDR too, but takes the encoder far too long.
static CFStringRef profile_of(uint32_t codec) {
    // By itself the encoder keeps the level of the rate it began with, also once that is too low. src/rate.blood stays below these.
    if (codec & BD_AVC) return codec == BD_H264 ? kVTProfileLevel_H264_High_4_2 : kVTProfileLevel_H264_High_5_1;
    return codec == BD_HEVC_422 ? kVTProfileLevel_HEVC_Main42210_AutoLevel : codec == BD_HEVC_HDR ? kVTProfileLevel_HEVC_Main10_AutoLevel : kVTProfileLevel_HEVC_Main_AutoLevel;
}

static CMVideoCodecType type_of(uint32_t codec) { return codec & BD_AVC ? kCMVideoCodecType_H264 : codec == BD_AV1 ? kCMVideoCodecType_AV1 : kCMVideoCodecType_HEVC; }

static BOOL open_encoder(uint32_t w, uint32_t h) {
    if (encoder && enc_w == w && enc_h == h && enc_codec == want.codec) return YES;
    close_encoder();
    NSDictionary *spec = @{(id)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder : @YES};
    OSStatus s = VTCompressionSessionCreate(NULL, (int32_t)w, (int32_t)h, type_of(want.codec), (__bridge CFDictionaryRef)spec, NULL, NULL, on_encoded, (void *)(uintptr_t)opened, &encoder);
    (void)spec.count; // keeps the dictionary alive across the call above
    if (s) {
        encoder = NULL;
        return NO;
    }
    enc_w = w, enc_h = h, enc_codec = want.codec;
    __atomic_store_n(&enc_key, shown, __ATOMIC_RELEASE);
#define SET(k, v) VTSessionSetProperty(encoder, k, v)
    if (want.codec != BD_AV1) SET(kVTCompressionPropertyKey_ProfileLevel, profile_of(want.codec));
    SET(kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    SET(kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue);
    SET(kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
    SET(kVTCompressionPropertyKey_AllowOpenGOP, kCFBooleanFalse);
    // Key frames only when the viewer needs one.
    SET(kVTCompressionPropertyKey_MaxKeyFrameInterval, (__bridge CFTypeRef) @(INT32_MAX));
    SET(kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, (__bridge CFTypeRef) @(86400));
    BOOL hdr = want.codec == BD_HEVC_HDR;
    SET(kVTCompressionPropertyKey_ColorPrimaries, hdr ? kCVImageBufferColorPrimaries_ITU_R_2020 : kCVImageBufferColorPrimaries_ITU_R_709_2);
    SET(kVTCompressionPropertyKey_TransferFunction, hdr ? kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ : kCVImageBufferTransferFunction_ITU_R_709_2);
    SET(kVTCompressionPropertyKey_YCbCrMatrix, hdr ? kCVImageBufferYCbCrMatrix_ITU_R_2020 : kCVImageBufferYCbCrMatrix_ITU_R_709_2);
#undef SET
    set_rate();
    VTCompressionSessionPrepareToEncodeFrames(encoder);
    key_wanted = YES;
    return YES;
}

static void send_in_after(uint32_t us) { dispatch_source_set_timer(place, dispatch_time(DISPATCH_TIME_NOW, us * NSEC_PER_USEC), DISPATCH_TIME_FOREVER, 0); }

// Lets the waiting frame into the encoder if it is time. Called again whenever one comes out.
static void send_in(void *unused) {
    int inside = __atomic_load_n(&in_encoder, __ATOMIC_RELAXED);
    if (!waiting || !last_frame || inside > 1) return;
    if (inside) {
        // The encoder starts on a frame while it finishes the one before, so the next has to be there a little
        // early to keep it busy. Any earlier and it would only stand in line, where no newer one can replace it.
        uint32_t busy = __atomic_load_n(&busy_us, __ATOMIC_RELAXED), spent = bd_clock_us() - __atomic_load_n(&busy_from_us, __ATOMIC_RELAXED), early = busy * 7 / 10;
        if (spent < early) return send_in_after(early - spent);
    }
    // What is encoded has to be sent, so while the network is behind better wait with a frame that is not.
    if (bd_queue_videos(out) > 1) return send_in_after(2000);
    waiting = NO;
    CVPixelBufferRef frame = last_frame;
    if (!open_encoder((uint32_t)CVPixelBufferGetWidth(frame), (uint32_t)CVPixelBufferGetHeight(frame))) {
        bd_push(out, (BdEvent){.kind = BD_CAPTURE_LOST}, NULL, 0);
        return;
    }
    NSDictionary *opts = key_wanted ? @{(id)kVTEncodeFrameOptionKey_ForceKeyFrame : @YES} : nil;
    key_wanted = NO;
    uint32_t now = bd_clock_us();
    if (!__atomic_fetch_add(&in_encoder, 1, __ATOMIC_RELAXED)) __atomic_store_n(&busy_from_us, now, __ATOMIC_RELAXED);
    void *src = (void *)((uintptr_t)now << 32 | waiting_ts);
    OSStatus s = VTCompressionSessionEncodeFrame(encoder, frame, CMTimeMake(pts++, (int32_t)(want.fps ? want.fps : 60)), kCMTimeInvalid, (__bridge CFDictionaryRef)opts, src, NULL);
    (void)opts.count;
    if (s) {
        __atomic_sub_fetch(&in_encoder, 1, __ATOMIC_RELAXED);
        close_encoder(); // the next frame opens a fresh one
    }
}

// Encodes the last frame. One that has to wait makes room for a newer one, which costs less delay than a queue.
static void encode(uint32_t ts) {
    waiting = YES;
    waiting_ts = ts;
    send_in(NULL);
}

// Once the picture stops moving, sends it again a few times so that it sharpens to full quality.
static void refine_later(uint64_t serial) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_MSEC), work, ^{
        if (serial != frame_serial || !last_frame || refine_left <= 0) return;
        refine_left--;
        encode(bd_clock_us());
        refine_later(serial);
    });
}

static void on_frame(CVPixelBufferRef frame, uint32_t ts) {
    CVPixelBufferRetain(frame);
    if (last_frame) CVPixelBufferRelease(last_frame);
    last_frame = frame;
    refine_left = 5;
    encode(ts);
    refine_later(++frame_serial);
}

// ---------------------------------------------------------------- sound

static dispatch_queue_t hearing; // never waits for a picture

static BdCutter cutter;

// What is heard after this has nothing to do with what was heard before, and may be for someone else.
static void end_sound(void) {
    dispatch_sync(hearing, ^{
        cutter = (BdCutter){0};
        bd_push(&bd_queues[BD_SOUND], (BdEvent){.kind = BD_AUDIO}, NULL, 0);
    });
}

static void on_sound(CMSampleBufferRef sb) {
    const AudioStreamBasicDescription *f = CMAudioFormatDescriptionGetStreamBasicDescription(CMSampleBufferGetFormatDescription(sb));
    if (!f || !(f->mFormatFlags & kAudioFormatFlagIsFloat) || f->mBitsPerChannel != 32) return;
    struct {
        AudioBufferList list;
        AudioBuffer more[7];
    } bufs;
    CMBlockBufferRef hold = NULL;
    // It refuses a list that is larger than it needs, too.
    size_t size = 0;
    CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sb, &size, NULL, 0, NULL, NULL, 0, NULL);
    if (!size || size > sizeof bufs || CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sb, NULL, &bufs.list, size, NULL, NULL, 0, &hold)) return;
    uint32_t frames = (uint32_t)CMSampleBufferGetNumSamples(sb);
    BOOL planar = (f->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
    uint32_t ch = f->mChannelsPerFrame;
    const float *l = bufs.list.mBuffers[0].mData, *r = l;
    uint32_t step = planar ? 1 : ch;
    if (ch > 1) r = planar ? bufs.list.mBuffers[1].mData : l + 1;
    for (uint32_t i = 0; l && r && i < frames; i++) {
        float a = l[i * step] * 32767.f, b = r[i * step] * 32767.f;
        int cut = bd_hear(&cutter, (int16_t)(a > 32767 ? 32767 : a < -32768 ? -32768 : a), (int16_t)(b > 32767 ? 32767 : b < -32768 ? -32768 : b));
        if (cut) bd_push(&bd_queues[BD_SOUND], (BdEvent){.kind = BD_AUDIO}, cutter.at, cut == BD_CUT_BLOCK ? sizeof cutter.at : 0);
    }
    if (hold) CFRelease(hold);
}

// ---------------------------------------------------------------- capture

static SCStream *stream;
static uint32_t generation; // tells callbacks of an old capture from the current one
static BOOL pointer_in_picture;

@interface BdCaptureSink : NSObject <SCStreamOutput, SCStreamDelegate>
@property uint32_t generation;
@end

@implementation BdCaptureSink
- (void)stream:(SCStream *)s didOutputSampleBuffer:(CMSampleBufferRef)sb ofType:(SCStreamOutputType)type {
    if (self.generation != generation || !CMSampleBufferIsValid(sb)) return;
    if (type == SCStreamOutputTypeAudio) {
        if (want.audio) on_sound(sb);
        return;
    }
    CFArrayRef atts = CMSampleBufferGetSampleAttachmentsArray(sb, false);
    if (!atts || !CFArrayGetCount(atts)) return;
    NSDictionary *info = (__bridge NSDictionary *)CFArrayGetValueAtIndex(atts, 0);
    if ([info[SCStreamFrameInfoStatus] integerValue] != SCFrameStatusComplete) return;
    CVPixelBufferRef frame = CMSampleBufferGetImageBuffer(sb);
    if (frame) on_frame(frame, to_us(CMSampleBufferGetPresentationTimeStamp(sb)));
}
- (void)stream:(SCStream *)s didStopWithError:(NSError *)error {
    dispatch_async(work, ^{
        if (self.generation == generation) bd_push(out, (BdEvent){.kind = BD_CAPTURE_LOST}, NULL, 0);
    });
}
@end

static BdCaptureSink *sink;

static uint32_t display_ids(CGDirectDisplayID *ids) {
    uint32_t n = 0;
    if (CGGetActiveDisplayList(16, ids, &n)) return 0;
    return n; // the main display is always first
}

static uint32_t key_of_display(CGDirectDisplayID id) {
    CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(id);
    if (!uuid) return BD_DISPLAY_UNKNOWN;
    CFUUIDBytes b = CFUUIDGetUUIDBytes(uuid);
    CFRelease(uuid);
    return bd_display_key((const uint8_t *)&b, sizeof b);
}

// The display to share. Never another one than was asked for: whoever looks may not be allowed to see it.
static BOOL wanted_display(CGDirectDisplayID *id) {
    CGDirectDisplayID ids[16];
    uint32_t n = display_ids(ids);
    BOOL keyed = NO;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t key = key_of_display(ids[i]);
        *id = ids[i];
        if (key && key == want.key) return YES;
        keyed |= key != BD_DISPLAY_UNKNOWN;
    }
    if (!n || (keyed && want.key)) return NO;
    *id = ids[want.display < n ? want.display : 0];
    return YES;
}

// The narrow range is what a stream means when it does not say, so nobody can get it wrong.
static OSType frame_format(void) {
    return want.codec == BD_HEVC_422 ? kCVPixelFormatType_32BGRA : want.codec == BD_HEVC_HDR ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
}

static SCStreamConfiguration *stream_config(void) {
    SCStreamConfiguration *c = [SCStreamConfiguration new];
    c.width = want.w;
    c.height = want.h;
    c.minimumFrameInterval = CMTimeMake(1, (int32_t)want.fps);
    c.pixelFormat = frame_format();
    if (want.codec == BD_HEVC_HDR) {
        // For any screen rather than this one, so that white is the same everywhere.
        c.captureDynamicRange = SCCaptureDynamicRangeHDRCanonicalDisplay;
        c.colorMatrix = kCVImageBufferYCbCrMatrix_ITU_R_2020;
        c.colorSpaceName = kCGColorSpaceITUR_2100_PQ;
    } else {
        c.colorMatrix = kCGDisplayStreamYCbCrMatrix_ITU_R_709_2;
        c.colorSpaceName = kCGColorSpaceSRGB;
    }
    c.queueDepth = 5;
    c.scalesToFit = YES;
    c.showsCursor = want.cursor || pointer_in_picture;
    c.capturesAudio = want.audio != 0;
    c.excludesCurrentProcessAudio = YES;
    c.sampleRate = 48000;
    c.channelCount = 2;
    return c;
}

// A sleeping screen has no picture. Wakes it, and keeps it awake while someone is looking.
static IOPMAssertionID awake, touched;

static void stay_awake(BOOL on) {
    if (on) {
        IOPMAssertionDeclareUserActivity(CFSTR("BloodDesk visitor"), kIOPMUserActiveLocal, &touched);
        if (!awake) IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleDisplaySleep, kIOPMAssertionLevelOn, CFSTR("BloodDesk visitor"), &awake);
    } else if (awake) {
        IOPMAssertionRelease(awake);
        awake = 0;
    }
}

static void lost(uint32_t gen) {
    dispatch_async(work, ^{
        if (gen == generation) bd_push(out, (BdEvent){.kind = BD_CAPTURE_LOST}, NULL, 0);
    });
}

static void start_stream(void) {
    uint32_t gen = generation;
    stay_awake(YES);
    CGDirectDisplayID target = 0;
    BOOL there = wanted_display(&target);
    __atomic_store_n(&shown_id, there ? target : 0, __ATOMIC_RELEASE);
    if (!there) return lost(gen);
    shown = key_of_display(target);
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:YES completionHandler:^(SCShareableContent *content, NSError *error) {
        dispatch_async(work, ^{
            if (gen != generation) return;
            SCDisplay *display = nil;
            for (SCDisplay *d in content.displays)
                if (d.displayID == target) display = d;
            if (!display) return lost(gen);
            sink = [BdCaptureSink new];
            sink.generation = gen;
            SCContentFilter *all = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
            stream = [[SCStream alloc] initWithFilter:all configuration:stream_config() delegate:sink];
            [stream addStreamOutput:sink type:SCStreamOutputTypeScreen sampleHandlerQueue:work error:nil];
            [stream addStreamOutput:sink type:SCStreamOutputTypeAudio sampleHandlerQueue:hearing error:nil];
            [stream startCaptureWithCompletionHandler:^(NSError *e) {
                if (e) lost(gen);
            }];
        });
    }];
}

// ---------------------------------------------------------------- synthetic capture, for measuring

static dispatch_source_t ticker;
static CVPixelBufferPoolRef pool;

static void paint(CVPixelBufferRef frame, uint32_t n) {
    CVPixelBufferLockBaseAddress(frame, 0);
    size_t planes = CVPixelBufferGetPlaneCount(frame), h = CVPixelBufferGetHeight(frame);
    uint8_t *y = planes ? CVPixelBufferGetBaseAddressOfPlane(frame, 0) : CVPixelBufferGetBaseAddress(frame);
    size_t row = planes ? CVPixelBufferGetBytesPerRowOfPlane(frame, 0) : CVPixelBufferGetBytesPerRow(frame);
    static uint8_t lines[64][16384];
    static uint16_t deep[64][16384];
    static BOOL ready;
    if (!ready) {
        // Rows of something like text: dark runs on a light page. In HDR that page is a little brighter than
        // white, and samples sit in the high bits of sixteen.
        for (int l = 0; l < 64; l++)
            for (int x = 0; x < 16384; x++) {
                BOOL ink = l % 16 < 11 && ((x / 5 * 2654435761u + (uint32_t)(l / 3) * 40503u) >> 15) % 5 < 2;
                lines[l][x] = ink ? 30 : 230;
                deep[l][x] = (uint16_t)((ink ? 200 : 620) << 6);
            }
        ready = YES;
    }
    BOOL ten = want.codec == BD_HEVC_HDR;
    size_t stride = row, most = ten ? sizeof deep[0] : sizeof lines[0];
    if (row > most) row = most;
    for (size_t i = 0; i < h; i++) memcpy(y + i * stride, ten ? (void *)deep[(i + n * 6) % 64] : lines[(i + n * 6) % 64], row);
    if (planes > 1) {
        uint8_t *c = CVPixelBufferGetBaseAddressOfPlane(frame, 1);
        size_t size = CVPixelBufferGetBytesPerRowOfPlane(frame, 1) * CVPixelBufferGetHeightOfPlane(frame, 1);
        if (ten) memset_pattern4(c, (uint16_t[]){512 << 6, 512 << 6}, size);
        else memset(c, 128, size);
    }
    CVPixelBufferUnlockBaseAddress(frame, 0);
}

static void start_synthetic(void) {
    shown = want.key;
    NSDictionary *attrs = @{
        (id)kCVPixelBufferPixelFormatTypeKey : @(frame_format()),
        (id)kCVPixelBufferWidthKey : @(want.w),
        (id)kCVPixelBufferHeightKey : @(want.h),
        (id)kCVPixelBufferIOSurfacePropertiesKey : @{}
    };
    CVPixelBufferPoolCreate(NULL, NULL, (__bridge CFDictionaryRef)attrs, &pool);
    (void)attrs.count;
    __block uint32_t n = 0;
    ticker = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, work);
    dispatch_source_set_timer(ticker, DISPATCH_TIME_NOW, NSEC_PER_SEC / want.fps, 100000);
    dispatch_source_set_event_handler(ticker, ^{
        CVPixelBufferRef frame = NULL;
        if (!pool || CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &frame)) return;
        paint(frame, n++);
        on_frame(frame, bd_clock_us());
        CVPixelBufferRelease(frame);
        if (want.audio && n % 2) {
            // Not silence, which would not be sent, but nothing anyone could hear.
            int16_t pcm[BD_BLOCK * 2];
            for (int i = 0; i < BD_BLOCK * 2; i++) pcm[i] = 1;
            bd_push(&bd_queues[BD_SOUND], (BdEvent){.kind = BD_AUDIO}, pcm, sizeof pcm);
        }
    });
    dispatch_resume(ticker);
}

// ---------------------------------------------------------------- pointer shape

static dispatch_source_t pointer_timer;
static uint64_t pointer_hash;

static void send_pointer(void) {
    if (!bd_be_app()) return;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSCursor *cursor = NSCursor.currentSystemCursor;
#pragma clang diagnostic pop
    if (!cursor) {
        // This macOS no longer tells. Draw the pointer into the picture instead.
        if (!pointer_in_picture) {
            pointer_in_picture = YES;
            bd_push(out, (BdEvent){.kind = BD_CURSOR}, NULL, 0);
            [stream updateConfiguration:stream_config() completionHandler:nil];
        }
        return;
    }
    NSSize size = cursor.image.size;
    uint32_t scale = 2, w = (uint32_t)(size.width * scale), h = (uint32_t)(size.height * scale);
    if (w > 128 || h > 128) scale = 1, w = (uint32_t)size.width, h = (uint32_t)size.height;
    if (!w || !h || w > 256 || h > 256) return;
    static uint8_t rgba[256 * 256 * 4];
    memset(rgba, 0, w * h * 4);
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(rgba, w, h, 8, w * 4, rgb, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(rgb);
    if (!ctx) return;
    NSRect box = NSMakeRect(0, 0, w, h);
    CGImageRef img = [cursor.image CGImageForProposedRect:&box context:nil hints:nil];
    if (img) CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
    CGContextRelease(ctx);
    uint64_t hash = 1469598103934665603ull ^ ((uint64_t)w << 32 | h);
    for (uint32_t i = 0; i < w * h * 4; i++) hash = (hash ^ rgba[i]) * 1099511628211ull;
    if (hash == pointer_hash) return;
    pointer_hash = hash;
    NSPoint hot = cursor.hotSpot;
    BdEvent ev = {.kind = BD_CURSOR, .a = w << 16 | h, .b = (uint32_t)(hot.x * scale) << 16 | (uint32_t)(hot.y * scale), .c = scale};
    bd_push(out, ev, rgba, w * h * 4);
}

static void start_pointer(void) {
    pointer_hash = 0;
    if (pointer_timer || want.synthetic) return;
    pointer_timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, work);
    dispatch_source_set_timer(pointer_timer, DISPATCH_TIME_NOW, 33 * NSEC_PER_MSEC, 5 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(pointer_timer, ^{
        @autoreleasepool {
            send_pointer();
        }
    });
    dispatch_resume(pointer_timer);
}

// ---------------------------------------------------------------- control

static void on_displays(CGDirectDisplayID d, CGDisplayChangeSummaryFlags flags, void *ctx) {
    if (!(flags & kCGDisplayBeginConfigurationFlag)) bd_push(out, (BdEvent){.kind = BD_DISPLAYS}, NULL, 0);
}

static void prepare(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        work = dispatch_queue_create("blooddesk.capture", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
        hearing = dispatch_queue_create("blooddesk.sound", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
        place = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, DISPATCH_TIMER_STRICT, work);
        dispatch_source_set_event_handler_f(place, send_in);
        dispatch_resume(place);
        CGDisplayRegisterReconfigurationCallback(on_displays, NULL);
    });
}

static void stop_all(void) {
    generation++;
    if (stream) {
        [stream stopCaptureWithCompletionHandler:nil];
        stream = nil;
        sink = nil;
    }
    if (ticker) {
        dispatch_source_cancel(ticker);
        ticker = nil;
    }
    if (pool) {
        CVPixelBufferPoolRelease(pool);
        pool = NULL;
    }
    if (pointer_timer) {
        dispatch_source_cancel(pointer_timer);
        pointer_timer = nil;
    }
    if (last_frame) CVPixelBufferRelease(last_frame);
    last_frame = NULL;
    waiting = NO;
    frame_serial++;
    close_encoder();
}

int32_t bd_capture_start(const BdCapture *c) {
    prepare();
    BdCapture next = *c;
    if (!next.synthetic && !CGPreflightScreenCaptureAccess()) return 0;
    if (!next.synthetic) bd_hand_watch(YES);
    if (!next.fps) next.fps = 60;
    dispatch_sync(work, ^{
        BOOL running = stream || ticker;
        BOOL same_source = running && next.display == want.display && next.key == want.key && next.synthetic == want.synthetic && (next.codec == BD_HEVC_HDR) == (want.codec == BD_HEVC_HDR);
        // Someone who needs H.264 may not be able to decode the last frame of before, which can be larger.
        if ((next.codec & BD_AVC) != (want.codec & BD_AVC)) same_source = NO;
        BOOL same_picture = same_source && next.w == want.w && next.h == want.h && next.codec == want.codec && next.fps == want.fps && next.audio == want.audio && next.cursor == want.cursor;
        BOOL hushed = want.audio && !next.audio;
        want = next;
        if (hushed) end_sound();
        if (same_picture) {
            if (encoder) set_rate();
            return;
        }
        if (same_source && stream) {
            [stream updateConfiguration:stream_config() completionHandler:nil];
            if (encoder) set_rate();
            return;
        }
        stop_all();
        end_sound();
        if (next.synthetic) start_synthetic();
        else start_stream();
        start_pointer();
    });
    return 1;
}

void bd_capture_stop(void) {
    prepare();
    dispatch_sync(work, ^{
        stop_all();
        stay_awake(NO);
    });
    bd_input_release(3);
    bd_hand_watch(NO);
    bd_queue_clear(out);
    bd_queue_clear(&bd_queues[BD_SOUND]);
    end_sound();
}

void bd_key_frame(void) {
    prepare();
    dispatch_async(work, ^{
        key_wanted = YES;
        pointer_hash = 0;
        // On a still screen no new frame is coming, so send the last one again.
        if (last_frame) encode(bd_clock_us());
    });
}

int32_t bd_soften(uint32_t what) { return (void)what, 0; } // every Mac has a chip for it
void bd_encoders_forget(void) {}
uint32_t bd_encoders(void) {
    static uint32_t found;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        CFArrayRef list = NULL;
        VTCopyVideoEncoderList(NULL, &list);
        for (NSDictionary *e in (__bridge NSArray *)list) {
            if (![e[(id)kVTVideoEncoderList_IsHardwareAccelerated] boolValue]) continue;
            uint32_t type = [e[(id)kVTVideoEncoderList_CodecType] unsignedIntValue];
            if (type == kCMVideoCodecType_HEVC) found |= BD_HEVC;
            if (type == kCMVideoCodecType_AV1) found |= BD_AV1;
            if (type == kCMVideoCodecType_H264) found |= BD_AVC; // of any size on Apple silicon
        }
        if (list) CFRelease(list);
        if (found & BD_HEVC) {
            // Ask for the others and see: Apple silicon has them.
            NSDictionary *spec = @{(id)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder : @YES};
            VTCompressionSessionRef s = NULL;
            if (!VTCompressionSessionCreate(NULL, 1920, 1080, kCMVideoCodecType_HEVC, (__bridge CFDictionaryRef)spec, NULL, NULL, on_encoded, NULL, &s) && s) {
                if (!VTSessionSetProperty(s, kVTCompressionPropertyKey_ProfileLevel, profile_of(BD_HEVC_422))) found |= BD_HEVC_422;
#if defined(__arm64__)
                // The system captures HDR on Apple silicon only.
                if (!VTSessionSetProperty(s, kVTCompressionPropertyKey_ProfileLevel, profile_of(BD_HEVC_HDR))) found |= BD_HEVC_HDR;
#endif
                VTCompressionSessionInvalidate(s);
                CFRelease(s);
            }
            (void)spec.count;
        }
    });
    return found;
}

// Whether a display can show more than white. macOS gives it that room whenever a window asks, so a display
// that can is one that may do so any moment.
static BOOL goes_beyond_white(CGDirectDisplayID id) {
    @autoreleasepool {
        for (NSScreen *s in NSScreen.screens)
            if ([s.deviceDescription[@"NSScreenNumber"] unsignedIntValue] == id) return s.maximumPotentialExtendedDynamicRangeColorComponentValue > 1;
    }
    return NO;
}

uint32_t bd_displays(BdDisplay *list, size_t max) {
    CGDirectDisplayID ids[16];
    uint32_t n = display_ids(ids);
    for (uint32_t i = 0; i < n && i < max; i++) {
        CGDisplayModeRef m = CGDisplayCopyDisplayMode(ids[i]);
        double hz = m ? CGDisplayModeGetRefreshRate(m) : 0;
        list[i] = (BdDisplay){m ? (uint32_t)CGDisplayModeGetPixelWidth(m) : 1920, m ? (uint32_t)CGDisplayModeGetPixelHeight(m) : 1080, hz > 1 ? (uint32_t)(hz + 0.5) : 60, goes_beyond_white(ids[i]), key_of_display(ids[i])};
        CGRect at = CGDisplayBounds(ids[i]);
        list[i].at = (BdPlace){(int32_t)at.origin.x, (int32_t)at.origin.y, (int32_t)at.size.width, (int32_t)at.size.height};
        if (m) CGDisplayModeRelease(m);
    }
    return n;
}

uint32_t bd_display_name(uint32_t key, uint8_t *buf, size_t len) {
    @autoreleasepool {
        for (NSScreen *s in NSScreen.screens) {
            if (key_of_display([s.deviceDescription[@"NSScreenNumber"] unsignedIntValue]) != key) continue;
            NSData *name = [s.localizedName dataUsingEncoding:NSUTF8StringEncoding];
            memcpy(buf, name.bytes, name.length < len ? name.length : len);
            return (uint32_t)name.length;
        }
    }
    return 0;
}

// A Mac's display keeps the size its owner gave it.
uint32_t bd_sizes(uint32_t display, BdDisplay *list, size_t max) {
    (void)display, (void)list, (void)max;
    return 0;
}

int32_t bd_resize(uint32_t display, uint32_t w, uint32_t h) {
    (void)display, (void)w, (void)h;
    return 0;
}

void bd_resize_undo(void) {}
void bd_screen_on(void) {}
int32_t bd_is_bare(void) { return 0; }
uint32_t bd_monitor_state(void) { return BD_MONITOR_NONE; }
uint32_t bd_monitor_setup(uint32_t on) {
    (void)on;
    return 1;
}
int32_t bd_monitor_ask(uint32_t w, uint32_t h, uint32_t hz) {
    (void)w, (void)h, (void)hz;
    return 0;
}
int32_t bd_monitor_show(uint32_t w, uint32_t h, uint32_t hz) {
    (void)w, (void)h, (void)hz;
    return 0;
}
void bd_monitor_hdr(uint32_t on) { (void)on; }
void bd_monitor_hide(void) {}
uint32_t bd_helper_state(void) { return BD_HELPER_NONE; }
uint32_t bd_helper_setup(uint32_t on) {
    (void)on;
    return 1;
}
uint32_t bd_helper_run(uint32_t whom, uint32_t number) {
    (void)whom, (void)number;
    return 1;
}

// ---------------------------------------------------------------- input

static pthread_mutex_t input_lock = PTHREAD_MUTEX_INITIALIZER;
static CGEventSourceRef source;
static BOOL keys_down[256];
static uint32_t buttons_down;
static BOOL carries; // the left one is, for the files that hang from the pointer. Nobody else may let go of it
static CGEventFlags mods;
static CGPoint pointer;
static int clicks[5];
static uint32_t click_at[5];
static CGPoint click_where[5];
static double wheel_x, wheel_y;

int bd_shared_place(uint32_t x, uint32_t y, CGPoint *at, CGRect *screen) {
    CGDirectDisplayID id = __atomic_load_n(&shown_id, __ATOMIC_ACQUIRE);
    if (want.synthetic || !id) return 0;
    CGRect b = *screen = CGDisplayBounds(id);
    // The last pixel is inside the display; its far edge is not.
    *at = CGPointMake(b.origin.x + (b.size.width - 1) * x / 65535.0, b.origin.y + (b.size.height - 1) * y / 65535.0);
    return b.size.width > 0;
}

int bd_is_shared(void) { return want.fps && !want.synthetic; }

static void post(CGEventRef e) {
    if (!e) return;
    CGEventSetFlags(e, mods | (CGEventGetFlags(e) & (kCGEventFlagMaskNumericPad | kCGEventFlagMaskSecondaryFn)));
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

static void press_key(uint32_t hid, BOOL down) {
    static const struct { uint8_t hid; CGEventFlags flag; } MODS[] = {
        {0xE0, kCGEventFlagMaskControl | 0x01}, {0xE1, kCGEventFlagMaskShift | 0x02}, {0xE2, kCGEventFlagMaskAlternate | 0x20}, {0xE3, kCGEventFlagMaskCommand | 0x08},
        {0xE4, kCGEventFlagMaskControl | 0x2000}, {0xE5, kCGEventFlagMaskShift | 0x04}, {0xE6, kCGEventFlagMaskAlternate | 0x40}, {0xE7, kCGEventFlagMaskCommand | 0x10},
    };
    for (size_t i = 0; i < BD_KEY_COUNT; i++) {
        if (BD_KEYS[i].hid != hid || BD_KEYS[i].mac == 0xFF) continue;
        BOOL repeat = down && keys_down[hid];
        keys_down[hid] = down;
        BOOL is_mod = hid >= 0xE0 && hid <= 0xE7;
        if (is_mod) {
            if (repeat) return;
            mods = 0;
            for (size_t k = 0; k < 8; k++)
                if (keys_down[MODS[k].hid]) mods |= MODS[k].flag;
        }
        CGEventRef e = CGEventCreateKeyboardEvent(source, BD_KEYS[i].mac, down);
        if (e && is_mod) CGEventSetType(e, kCGEventFlagsChanged);
        if (e && repeat) CGEventSetIntegerValueField(e, kCGKeyboardEventAutorepeat, 1);
        post(e);
        return;
    }
}

// Programs take the text of a key press over the key itself.
static void type(uint32_t c) {
    UniChar units[2] = {(UniChar)c};
    if (c > 0xFFFF) units[0] = (UniChar)(0xD7C0 + (c >> 10)), units[1] = (UniChar)(0xDC00 | (c & 0x3FF));
    for (int down = 1; down >= 0; down--) {
        CGEventRef e = CGEventCreateKeyboardEvent(source, 0, down);
        if (e) CGEventKeyboardSetUnicodeString(e, c > 0xFFFF ? 2 : 1, units);
        post(e);
    }
}

static void press_button(uint32_t b, BOOL down) {
    static const CGEventType DOWN[] = {kCGEventLeftMouseDown, kCGEventRightMouseDown, kCGEventOtherMouseDown};
    static const CGEventType UP[] = {kCGEventLeftMouseUp, kCGEventRightMouseUp, kCGEventOtherMouseUp};
    if (b > 4) return;
    if (down) {
        uint32_t now = bd_clock_us();
        BOOL again = clicks[b] && now - click_at[b] < (uint32_t)(NSEvent.doubleClickInterval * 1e6) && fabs(click_where[b].x - pointer.x) < 4 && fabs(click_where[b].y - pointer.y) < 4;
        clicks[b] = again ? clicks[b] + 1 : 1;
        click_at[b] = now;
        click_where[b] = pointer;
        buttons_down |= 1u << b;
    } else {
        if (!(buttons_down & 1u << b)) return;
        buttons_down &= ~(1u << b);
    }
    CGEventRef e = CGEventCreateMouseEvent(source, (down ? DOWN : UP)[b > 2 ? 2 : b], pointer, (CGMouseButton)b);
    if (e) CGEventSetIntegerValueField(e, kCGMouseEventClickState, clicks[b]);
    post(e);
}

static void move_to(CGPoint p) {
    CGEventType type = buttons_down & 1 ? kCGEventLeftMouseDragged : buttons_down & 2 ? kCGEventRightMouseDragged : buttons_down ? kCGEventOtherMouseDragged : kCGEventMouseMoved;
    CGMouseButton b = buttons_down & 1 ? kCGMouseButtonLeft : buttons_down & 2 ? kCGMouseButtonRight : buttons_down & 4 ? kCGMouseButtonCenter : 0;
    CGEventRef e = CGEventCreateMouseEvent(source, type, p, b);
    if (e) {
        CGEventSetIntegerValueField(e, kCGMouseEventDeltaX, (int64_t)(p.x - pointer.x));
        CGEventSetIntegerValueField(e, kCGMouseEventDeltaY, (int64_t)(p.y - pointer.y));
    }
    pointer = p;
    post(e);
}

static void open_source(void) {
    if (source) return;
    source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    // Remote input should not make the local keyboard and mouse stutter.
    if (source) CGEventSourceSetLocalEventsSuppressionInterval(source, 0);
}

// Someone at this computer may have moved it since.
static void find_pointer(void) {
    CGEventRef e = CGEventCreate(NULL);
    if (!e) return;
    pointer = CGEventGetLocation(e);
    CFRelease(e);
}

static void drop_all(void) { bd_carry(0, NULL); }

int bd_carry(int on, const CGPoint *at) {
    if (on && (want.synthetic || !AXIsProcessTrusted())) return 0;
    static dispatch_once_t once;
    // Else the button would stay down after this program is gone.
    dispatch_once(&once, ^{ atexit(drop_all); });
    pthread_mutex_lock(&input_lock);
    open_source();
    int done = on ? !(buttons_down & 1) : carries;
    if (done) {
        find_pointer();
        // In one go: whoever moves the pointer has to wait for this.
        if (at && (at->x != pointer.x || at->y != pointer.y)) move_to(*at);
        press_button(0, on != 0);
        carries = on != 0;
    }
    pthread_mutex_unlock(&input_lock);
    return done;
}

void bd_input(uint32_t kind, int32_t a, int32_t b, int32_t c, int32_t d) {
    if (want.synthetic) return; // measuring must not touch the real machine
    pthread_mutex_lock(&input_lock);
    open_source();
    if (kind == BD_KEY) press_key((uint32_t)a & 0xFF, b != 0);
    if (kind == BD_TYPED) type((uint32_t)a);
    CGPoint p;
    CGRect screen;
    BOOL there = (kind == BD_MOVE || kind == BD_BUTTON) && bd_shared_place((uint32_t)c, (uint32_t)d, &p, &screen);
    if (kind == BD_MOVE && there) move_to(p);
    if (kind == BD_BUTTON) {
        if (there && (p.x != pointer.x || p.y != pointer.y)) move_to(p);
        // Without that display there is nothing to click on, but a button still has to come up.
        if ((there || !b) && !(carries && !a)) press_button((uint32_t)a, b != 0);
    }
    if (kind == BD_WHEEL) {
        wheel_x += a / 10.0, wheel_y += b / 10.0;
        int32_t dx = (int32_t)wheel_x, dy = (int32_t)wheel_y;
        wheel_x -= dx, wheel_y -= dy;
        if (dx || dy) post(CGEventCreateScrollWheelEvent2(source, kCGScrollEventUnitPixel, 2, dy, dx, 0));
    }
    pthread_mutex_unlock(&input_lock);
}

void bd_input_release(uint32_t what) {
    pthread_mutex_lock(&input_lock);
    for (uint32_t k = 0; what & 2 && k < 256; k++)
        if (keys_down[k]) press_key(k, NO);
    if (what & 1 && buttons_down) {
        // Wherever the pointer is by now, it stays there.
        find_pointer();
        for (uint32_t b = 0; b < 5; b++)
            if (buttons_down & 1u << b && !(carries && !b)) press_button(b, NO);
    }
    pthread_mutex_unlock(&input_lock);
}
