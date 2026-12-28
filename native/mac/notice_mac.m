// macOS: says who came or left, in pills at the bottom of the screen. bd_notice.h says how that looks.
//
// Their window takes neither clicks nor the keyboard. Only the main thread touches what is in here.
#import "../bd.h"
#import "../bd_notice.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

// The words, and the pill around them.
@interface BdPill : NSObject
@property CALayer *layer;
- (instancetype)initWithNews:(const BdNews *)n scale:(double)k;
- (void)look:(BdNoticeLook)l;
- (int)moveOn:(double)now newer:(int)newer crowded:(BOOL)crowded; // as bd_notice_step
@end

// A picture as bd_ink.h has them, that starts at the top. What it holds is freed along with it.
static CGContextRef open_picture(double w, double h, double k) {
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    size_t wide = (size_t)ceil(w * k);
    CGContextRef c = CGBitmapContextCreate(NULL, wide, (size_t)ceil(h * k), 8, wide * 4, rgb, (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGColorSpaceRelease(rgb);
    return c;
}

@implementation BdPill {
    CGContextRef all, words;
    BdNoticeText text;
    double scale;
    BOOL rests; // and its picture shows that
@public
    BdNoticeTime time;
}

- (instancetype)initWithNews:(const BdNews *)n scale:(double)k {
    if (!(self = [super init])) return nil;
    NSMutableParagraphStyle *cut = [NSMutableParagraphStyle new];
    cut.lineBreakMode = NSLineBreakByTruncatingTail;
    NSAttributedString *name = [[NSAttributedString alloc] initWithString:@(n->name) ?: @"" attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:BD_NOTICE_SIZE weight:NSFontWeightSemibold], NSForegroundColorAttributeName : NSColor.whiteColor, NSParagraphStyleAttributeName : cut}];
    NSAttributedString *rest = [[NSAttributedString alloc] initWithString:[@" " stringByAppendingString:@(n->words) ?: @""] attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:BD_NOTICE_SIZE weight:NSFontWeightRegular], NSForegroundColorAttributeName : NSColor.whiteColor}];
    double name_w = fmin(ceil(name.size.width), BD_NOTICE_NAME_MAX), high = ceil(name.size.height), wide = name_w + ceil(rest.size.width), top = floor((BD_NOTICE_H - high) / 2 * k) / k;
    scale = k;
    words = open_picture(wide, BD_NOTICE_H, k);
    if (!words) return nil;
    CGContextTranslateCTM(words, 0, CGBitmapContextGetHeight(words));
    CGContextScaleCTM(words, k, -k);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:words flipped:YES];
    [name drawWithRect:NSMakeRect(0, top, name_w, high) options:NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine];
    [rest drawAtPoint:NSMakePoint(name_w, top)];
    [NSGraphicsContext restoreGraphicsState];
    text = (BdNoticeText){CGBitmapContextGetData(words), (int)CGBitmapContextGetWidth(words), (int)CGBitmapContextGetHeight(words), (int)lround(name_w * k), BD_NOTICE_TEXT_X + wide + BD_NOTICE_PAD, n->came != 0};
    all = open_picture(2 * ceil(bd_notice_wide(&text) / 2), bd_notice_high(), k);
    if (!all) return nil;
    _layer = [CALayer layer];
    _layer.contentsScale = k;
    _layer.frame = CGRectMake(0, 0, CGBitmapContextGetWidth(all) / k, CGBitmapContextGetHeight(all) / k);
    return self;
}

- (void)dealloc {
    CGContextRelease(all);
    CGContextRelease(words);
}

- (void)look:(BdNoticeLook)l {
    bd_notice_paint(CGBitmapContextGetData(all), (int)CGBitmapContextGetWidth(all), (int)CGBitmapContextGetHeight(all), scale, &text, l);
    CGImageRef picture = CGBitmapContextCreateImage(all);
    [CATransaction begin];
    CATransaction.disableActions = YES;
    _layer.contents = (__bridge id)picture;
    _layer.opacity = (float)l.seen;
    [CATransaction commit];
    CGImageRelease(picture);
}

- (int)moveOn:(double)now newer:(int)newer crowded:(BOOL)crowded {
    int calm = bd_is_calm(), how = bd_notice_step(&time, now, newer, crowded, calm);
    BOOL still = bd_notice_rests(&time, now);
    if (!still || !rests) [self look:bd_notice_now(&time, now, calm)];
    rests = still;
    [CATransaction begin];
    CATransaction.disableActions = YES;
    // Between pixels the words would look blurred, which only shows while it stands still.
    double up = how == 1 ? round(time.up * scale) / scale : time.up;
    _layer.position = CGPointMake(CGRectGetMidX(_layer.superlayer.bounds), _layer.bounds.size.height / 2 + up);
    [CATransaction commit];
    return how;
}
@end

@interface BdNoticeMover : NSObject
@end

static BdNewsLine line;
static NSPanel *panel; // room for all of them, so that only layers have to move
static NSMutableArray<BdPill *> *pills; // the oldest first
static CADisplayLink *frames;
static uint32_t turn; // counts the plans to look again, so that only the last one counts

static void after(double seconds, dispatch_block_t f) { dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), f); }

static void run_frames(void) {
    turn++;
    if (frames) return;
    frames = [pills.count ? panel.screen ?: NSScreen.mainScreen : NSScreen.mainScreen displayLinkWithTarget:[BdNoticeMover new] selector:@selector(frame:)];
    [frames addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

static void stop_frames(void) {
    [frames invalidate];
    frames = nil;
}

static void look_again(double seconds) {
    uint32_t mine = ++turn;
    after(fmax(seconds, 0), ^{
        if (turn == mine) run_frames();
    });
}

static void open_panel(void) {
    panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 1, 1) styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    panel.releasedWhenClosed = NO;
    panel.level = NSScreenSaverWindowLevel; // over the Dock and programs that fill the screen
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
    panel.opaque = NO;
    panel.backgroundColor = NSColor.clearColor;
    panel.hasShadow = NO;
    panel.ignoresMouseEvents = YES;
    panel.hidesOnDeactivate = NO;
    panel.animationBehavior = NSWindowAnimationBehaviorNone;
    panel.excludedFromWindowsMenu = YES;
    NSView *v = [NSView new];
    v.layer = [CALayer layer];
    v.wantsLayer = YES;
    panel.contentView = v;
}

// Whether the desktop is on the screen, and not the lock screen or that of another user.
static BOOL is_seen(void) {
    NSDictionary *now = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    return [now[(__bridge NSString *)kCGSessionOnConsoleKey] boolValue] && ![now[@"CGSSessionScreenIsLocked"] boolValue];
}

// Adds the next one at the bottom.
static void add_next(double now) {
    BdNews n;
    // The screen with the keyboard, but never two at once.
    NSScreen *on = pills.count ? panel.screen ?: NSScreen.mainScreen : NSScreen.mainScreen;
    if (!on || !bd_news_next(&line, &n)) return;
    if (!panel) open_panel();
    BdPill *pill = [[BdPill alloc] initWithNews:&n scale:on.backingScaleFactor];
    if (!pill) return;
    if (!pills) pills = [NSMutableArray new];
    if (!pills.count) {
        NSRect room = on.visibleFrame;
        double w = 640, h = bd_notice_high() + (BD_NOTICE_MAX - 1) * BD_NOTICE_STEP;
        [panel setFrame:NSMakeRect(round(NSMidX(room) - w / 2), NSMinY(room) + BD_NOTICE_LOW - BD_NOTICE_BELOW, w, h) display:NO];
    }
    pill->time = (BdNoticeTime){.came = now, .at = now};
    [pills addObject:pill];
    [panel.contentView.layer addSublayer:pill.layer];
    [panel orderFrontRegardless];
    NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification, @{NSAccessibilityAnnouncementKey : [NSString stringWithFormat:@"%@ %@", @(n.name) ?: @"", @(n.words) ?: @""], NSAccessibilityPriorityKey : @(NSAccessibilityPriorityMedium)});
}

@implementation BdNoticeMover
- (void)frame:(CADisplayLink *)link {
    (void)link;
    double now = CACurrentMediaTime(), next = INFINITY;
    BOOL moves = NO, hidden = NO;
    if (line.count && bd_notice_may_come((int)pills.count, pills.count ? pills.lastObject->time.came : 0, now)) {
        hidden = !is_seen();
        if (!hidden) add_next(now);
    }
    BOOL crowded = line.count && pills.count == BD_NOTICE_MAX;
    for (NSUInteger i = 0; i < pills.count;) {
        BdPill *p = pills[i];
        BOOL first = crowded && !i;
        int how = [p moveOn:now newer:(int)(pills.count - 1 - i) crowded:first];
        if (!how) {
            [p.layer removeFromSuperlayer];
            [pills removeObjectAtIndex:i];
            moves = YES;
            continue;
        }
        moves |= how == 2;
        next = fmin(next, bd_notice_end(&p->time, first));
        i++;
    }
    if (!pills.count) [panel orderOut:nil];
    // One that waits for room is looked after by the oldest, and one that waits for its moment by the frames.
    if (moves || (line.count && !hidden && pills.count < BD_NOTICE_MAX)) return;
    stop_frames();
    if (hidden) next = fmin(next, now + 1);
    if (next < INFINITY) look_again(next - now);
}
@end

void bd_notice(uint32_t who, uint32_t came, const uint8_t *name, size_t name_len, const uint8_t *words, size_t words_len) {
    BdNews n = bd_news_of(who, came, name, name_len, words, words_len);
    bd_be_app(); // only an app has windows
    dispatch_async(dispatch_get_main_queue(), ^{
        bd_news_add(&line, &n);
        run_frames();
    });
}
