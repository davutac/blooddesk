// macOS: shows where visitors point. bd_point.h says how that looks.
//
// The windows let every click through, so that whoever sits here can click what is under them at once.
#import "../bd.h"
#import "../bd_point.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <pthread.h>

static NSColor *color_of(uint32_t rgb) { return [NSColor colorWithSRGBRed:(rgb >> 16 & 255) / 255.0 green:(rgb >> 8 & 255) / 255.0 blue:(rgb & 255) / 255.0 alpha:1]; }

static NSBezierPath *arrow_path(void) {
    NSBezierPath *arrow = [NSBezierPath bezierPath];
    arrow.lineJoinStyle = NSLineJoinStyleRound;
    for (int i = 0; i < 4; i++) {
        NSPoint p = NSMakePoint(BD_ARROW[i][0], BD_ARROW[i][1]);
        if (i) [arrow lineToPoint:p];
        else [arrow moveToPoint:p];
    }
    [arrow closePath];
    return arrow;
}

static void set_shadow(void) {
    NSShadow *shadow = [NSShadow new];
    shadow.shadowColor = [NSColor colorWithWhite:0 alpha:0.35];
    shadow.shadowBlurRadius = 5;
    shadow.shadowOffset = NSMakeSize(0, -1);
    [shadow set];
}

// A layer with a picture that starts BD_POINT_AIR before the place it stands at.
static CALayer *layer_of(double w, double h, double k, void (^draw)(void)) {
    NSSize size = NSMakeSize(w + 2 * BD_POINT_AIR, h + 2 * BD_POINT_AIR);
    NSImage *picture = [NSImage imageWithSize:size flipped:YES drawingHandler:^BOOL(NSRect all) {
        (void)all;
        NSAffineTransform *t = [NSAffineTransform transform];
        [t translateXBy:BD_POINT_AIR yBy:BD_POINT_AIR];
        [t concat];
        draw();
        return YES;
    }];
    CALayer *l = [CALayer layer];
    l.bounds = CGRectMake(0, 0, size.width, size.height);
    l.anchorPoint = CGPointMake(BD_POINT_AIR / size.width, 1 - BD_POINT_AIR / size.height);
    l.contentsScale = k;
    l.contents = [picture layerContentsForContentsScale:k];
    return l;
}

static CALayer *arrow_layer(uint32_t color, double k) {
    return layer_of(BD_POINT_SIZE, BD_POINT_SIZE, k, ^{
        NSBezierPath *arrow = arrow_path();
        [NSGraphicsContext saveGraphicsState];
        set_shadow();
        [NSColor.whiteColor set];
        arrow.lineWidth = 2 * (BD_POINT_ROUND + BD_POINT_LINE);
        [arrow stroke];
        [NSGraphicsContext restoreGraphicsState];
        [color_of(color) set];
        arrow.lineWidth = 2 * BD_POINT_ROUND;
        [arrow fill];
        [arrow stroke];
    });
}

// Also says how wide the box is.
static CALayer *name_layer(NSString *text, uint32_t color, double k, double *w) {
    NSMutableParagraphStyle *line = [NSMutableParagraphStyle new];
    line.lineBreakMode = NSLineBreakByTruncatingTail;
    NSAttributedString *name = [[NSAttributedString alloc] initWithString:text attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:BD_NAME_SIZE weight:NSFontWeightMedium], NSForegroundColorAttributeName : color_of(BD_POINT_INK), NSParagraphStyleAttributeName : line}];
    NSSize s = name.size;
    double wide = fmin(ceil(s.width), BD_NAME_MAX);
    *w = wide + 2 * BD_NAME_PAD;
    return layer_of(*w, BD_NAME_H, k, ^{
        [NSGraphicsContext saveGraphicsState];
        set_shadow();
        [color_of(color) set];
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(0, 0, wide + 2 * BD_NAME_PAD, BD_NAME_H) xRadius:BD_NAME_ROUND yRadius:BD_NAME_ROUND] fill];
        [NSGraphicsContext restoreGraphicsState];
        [name drawWithRect:NSMakeRect(BD_NAME_PAD, (BD_NAME_H - s.height) / 2, wide, s.height) options:NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine];
    });
}

// Only the main thread uses these.
typedef struct {
    uint32_t who; // 0: nobody
    uint32_t turn; // counts what happened to it, so that a plan from before can tell
    BOOL going, moves;
    CGRect screen; // as macOS counts for events: from the top left of the main display
    NSPanel *panel; // as large as that, so that only layers have to move
    NSScreen *on;
    CALayer *all, *arrow, *name;
    BdPointer p; // from the top left of `screen`
} Shown;

@interface BdPointMover : NSObject
@end

static Shown all[BD_POINT_MAX];
static dispatch_source_t clicks; // looks for clicks while there is something to click on
static CADisplayLink *frames;    // for as long as something moves

static void after(double seconds, dispatch_block_t f) { dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), f); }

static void fade(Shown *s, float to, double seconds) {
    CALayer *l = s->all;
    CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"opacity"];
    a.fromValue = @(l.presentationLayer ? l.presentationLayer.opacity : l.opacity);
    a.toValue = @(to);
    a.duration = seconds;
    a.timingFunction = [CAMediaTimingFunction functionWithControlPoints:0.23:1:0.32:1];
    [CATransaction begin];
    CATransaction.disableActions = YES;
    l.opacity = to;
    [l addAnimation:a forKey:@"fade"];
    [CATransaction commit];
}

// Has the layers follow `s->p`.
static void place(Shown *s) {
    const BdPointer *p = &s->p;
    double m[4], x = p->x.at, y = p->y.at, nx, ny, k = s->on.backingScaleFactor;
    bd_point_name(p, &nx, &ny);
    nx += x, ny += y;
    // Between pixels it would look blurred, which only shows while it stands still.
    if (!s->moves) x = round(x * k) / k, y = round(y * k) / k, nx = round(nx * k) / k, ny = round(ny * k) / k;
    [CATransaction begin];
    CATransaction.disableActions = YES;
    bd_point_bend(p, m);
    // Layers count from the bottom.
    s->arrow.position = CGPointMake(x, s->screen.size.height - y);
    s->arrow.affineTransform = CGAffineTransformMake(m[0], -m[2], -m[1], m[3], 0, 0);
    s->name.position = CGPointMake(nx, s->screen.size.height - ny);
    [CATransaction commit];
}

@implementation BdPointMover
- (void)frame:(CADisplayLink *)link {
    static CFTimeInterval before;
    double gone = link.targetTimestamp - before;
    before = link.targetTimestamp;
    // After a pause the time since then counts for nothing.
    if (gone > 0.1 || gone <= 0) gone = link.duration;
    BOOL any = NO;
    for (int i = 0; i < BD_POINT_MAX; i++) {
        if (!all[i].who || !all[i].moves) continue;
        any |= all[i].moves = bd_point_step(&all[i].p, gone) != 0;
        place(&all[i]);
    }
    if (any) return;
    [link invalidate];
    frames = nil;
}
@end

static uint32_t presses(void) {
    // Counting needs no permission, unlike watching.
    const CGEventSourceStateID here = kCGEventSourceStateHIDSystemState;
    return CGEventSourceCounterForEventType(here, kCGEventLeftMouseDown) + CGEventSourceCounterForEventType(here, kCGEventRightMouseDown) + CGEventSourceCounterForEventType(here, kCGEventOtherMouseDown);
}

static void send_away(Shown *s) {
    if (!s->who || s->going) return;
    uint32_t turn = ++s->turn;
    s->going = YES;
    fade(s, 0, BD_POINT_OUT);
    after(BD_POINT_OUT, ^{
        if (s->turn != turn) return;
        [s->panel orderOut:nil];
        s->who = 0;
        s->moves = NO;
        for (int i = 0; i < BD_POINT_MAX; i++)
            if (all[i].who) return;
        if (clicks) dispatch_source_cancel(clicks);
        clicks = nil;
    });
}

static void look_for_clicks(void) {
    if (clicks) return;
    __block uint32_t before = presses();
    clicks = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_timer(clicks, DISPATCH_TIME_NOW, 25 * NSEC_PER_MSEC, 5 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(clicks, ^{
        uint32_t now = presses();
        if (now == before) return;
        before = now;
        CGEventRef e = CGEventCreate(NULL);
        if (!e) return;
        CGPoint at = CGEventGetLocation(e);
        CFRelease(e);
        for (int i = 0; i < BD_POINT_MAX; i++)
            if (all[i].who && bd_point_hit(&all[i].p, at.x - all[i].screen.origin.x, at.y - all[i].screen.origin.y)) send_away(&all[i]);
    });
    dispatch_resume(clicks);
}

static void run_frames(NSScreen *on) {
    if (frames) return;
    frames = [on displayLinkWithTarget:[BdPointMover new] selector:@selector(frame:)];
    [frames addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

static void put(Shown *s, CGPoint tip, BOOL at_once) {
    CGSize size = s->screen.size;
    double x = tip.x - s->screen.origin.x, y = tip.y - s->screen.origin.y;
    bd_point_aim(&s->p, x, y, size.width - x, size.height - y);
    if (at_once || bd_is_calm()) {
        bd_point_land(&s->p);
        s->moves = NO;
        place(s);
        return;
    }
    s->moves = YES;
    run_frames(s->on);
}

static void open_panel(Shown *s) {
    NSPanel *p = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 1, 1) styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    p.releasedWhenClosed = NO;
    p.level = NSScreenSaverWindowLevel; // over the menu bar, the Dock and programs that fill the screen
    p.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
    p.opaque = NO;
    p.backgroundColor = NSColor.clearColor;
    p.hasShadow = NO;
    p.ignoresMouseEvents = YES;
    p.hidesOnDeactivate = NO;
    p.animationBehavior = NSWindowAnimationBehaviorNone;
    p.excludedFromWindowsMenu = YES;
    NSView *v = [NSView new];
    v.layer = [CALayer layer];
    v.wantsLayer = YES;
    p.contentView = v;
    s->panel = p;
    s->all = [CALayer layer];
    [v.layer addSublayer:s->all];
}

// Has the panel cover that display.
static void cover(Shown *s, CGRect screen) {
    s->screen = screen;
    // Windows count from the bottom of the main display.
    NSRect at = NSMakeRect(screen.origin.x, CGDisplayBounds(CGMainDisplayID()).size.height - CGRectGetMaxY(screen), screen.size.width, screen.size.height);
    [s->panel setFrame:at display:NO];
    s->on = NSScreen.mainScreen;
    for (NSScreen *one in NSScreen.screens)
        if (NSPointInRect(NSMakePoint(NSMidX(at), NSMidY(at)), one.frame)) s->on = one;
    if (!frames) return;
    // The screen that counted them until now may be gone.
    [frames invalidate];
    frames = nil;
    run_frames(s->on);
}

static Shown *shown_by(uint32_t who) {
    for (int i = 0; i < BD_POINT_MAX; i++)
        if (all[i].who == who) return &all[i];
    return NULL;
}

static void show(uint32_t who, uint32_t what, CGPoint tip, CGRect screen, uint32_t color, NSString *text) {
    Shown *s = shown_by(who);
    if (what == BD_POINT_DOWN) {
        BOOL fresh = !s;
        if (!s && !(s = shown_by(0))) return;
        if (!s->panel) open_panel(s);
        BOOL back = s->going || fresh, other = !CGRectEqualToRect(screen, s->screen);
        s->who = who;
        s->turn++;
        s->going = NO;
        if (fresh || other) {
            cover(s, screen);
            [s->arrow removeFromSuperlayer];
            [s->name removeFromSuperlayer];
            s->arrow = arrow_layer(color, s->on.backingScaleFactor);
            s->name = name_layer(text, color, s->on.backingScaleFactor, &s->p.name_w);
            [s->all addSublayer:s->name];
            [s->all addSublayer:s->arrow];
        }
        put(s, tip, back || other);
        [s->panel orderFrontRegardless];
        if (fresh) {
            [s->all removeAllAnimations];
            [CATransaction begin];
            CATransaction.disableActions = YES;
            s->all.opacity = 0;
            [CATransaction commit];
        }
        if (back) fade(s, 1, BD_POINT_IN);
        look_for_clicks();
        return;
    }
    // Someone here may have clicked it away. Then it stays away until the next click.
    if (!s || s->going) return;
    if (what == BD_POINT_GONE) return send_away(s);
    if (CGRectEqualToRect(screen, s->screen)) put(s, tip, NO);
    if (what != BD_POINT_UP) return;
    uint32_t turn = ++s->turn;
    after(BD_POINT_MS / 1000.0, ^{
        if (s->turn == turn) send_away(s);
    });
}

// Moves come faster than anyone could see. Those that wait for the main thread become one.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; // guards these
static struct {
    uint32_t who;
    CGPoint tip;
    CGRect screen;
} moves[BD_POINT_MAX];

void bd_point(uint32_t who, uint32_t what, uint32_t x, uint32_t y, uint32_t color, const uint8_t *name, size_t len) {
    CGPoint tip = CGPointZero;
    CGRect screen = CGRectZero;
    if (!who || (!bd_shared_place(x, y, &tip, &screen) && what != BD_POINT_GONE)) return;
    @autoreleasepool {
        if (what == BD_POINT_MOVE) {
            int free = -1, mine = -1;
            pthread_mutex_lock(&lock);
            for (int i = 0; i < BD_POINT_MAX; i++) {
                if (moves[i].who == who) mine = i;
                if (!moves[i].who) free = i;
            }
            int at = mine >= 0 ? mine : free;
            if (at >= 0) moves[at].who = who, moves[at].tip = tip, moves[at].screen = screen;
            pthread_mutex_unlock(&lock);
            if (mine >= 0 || at < 0) return;
            dispatch_async(dispatch_get_main_queue(), ^{
                pthread_mutex_lock(&lock);
                CGPoint last = moves[at].tip;
                CGRect on = moves[at].screen;
                moves[at].who = 0;
                pthread_mutex_unlock(&lock);
                show(who, BD_POINT_MOVE, last, on, 0, nil);
            });
            return;
        }
        NSString *text = [[NSString alloc] initWithBytes:name length:len encoding:NSUTF8StringEncoding] ?: @"";
        if (what == BD_POINT_DOWN) bd_be_app(); // only an app has windows
        dispatch_async(dispatch_get_main_queue(), ^{
            show(who, what, tip, screen, color, text);
        });
    }
}
