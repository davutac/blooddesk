// macOS: the tab outside the band, and how it becomes a window and a window becomes a tab. bd_tab.h says how it
// looks and moves.
//
// Its windows take neither clicks nor the keyboard. Only the main thread touches what is in here.
#import "../bd.h"
#import "../bd_tab.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#define GROUND 0x110E0F // of our windows
#define WINDOW_ROUND 16.0
#define UNFOLD 0.34 // seconds
#define FOLD 0.28

@interface BdTabMover : NSObject
@end

static NSPanel *panel;       // the tab
static CADisplayLink *frames; // it runs as long as that shows
static CGContextRef picture, name;
static BdTab look;
static NSString *title;
static double scale;         // of the picture. 0: it has to be drawn again
static uint32_t doing;       // one of BD_TAB_*
static BdTabAt at;
static BdTabMove move;
static NSPoint goal;         // where its top left corner belongs, on the screen
static double up_at;         // when the button was first seen to be up. 0: it is down
static double since;         // when it began to wait for its window

static NSPanel *open_panel(void) {
    NSPanel *p = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 1, 1) styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    p.releasedWhenClosed = NO;
    p.level = NSPopUpMenuWindowLevel;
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
    return p;
}

// ---------------------------------------------------------------- the picture

// Says in `look` where the time in it starts.
static CGContextRef open_name(double w, double k) {
    CGContextRef c = open_picture(w, BD_TAB_H, k);
    if (!c) return NULL;
    NSMutableParagraphStyle *cut = [NSMutableParagraphStyle new];
    cut.lineBreakMode = NSLineBreakByTruncatingTail;
    NSAttributedString *text = [[NSAttributedString alloc] initWithString:title attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:BD_TAB_SIZE], NSForegroundColorAttributeName : NSColor.whiteColor, NSParagraphStyleAttributeName : cut}];
    double high = ceil(text.size.height), room = w;
    NSAttributedString *time = nil;
    look.time_x = (int)CGBitmapContextGetWidth(c);
    if (look.minutes >= 0) {
        time = [[NSAttributedString alloc] initWithString:[NSString stringWithFormat:@"%02d:%02d", look.minutes / 60, look.minutes % 60] attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:BD_TAB_TIME_SIZE], NSForegroundColorAttributeName : NSColor.whiteColor}];
        double from = w - ceil(time.size.width);
        look.time_x = (int)floor(from * k);
        room = from - BD_TAB_TIME_GAP;
    }
    CGContextTranslateCTM(c, 0, CGBitmapContextGetHeight(c));
    CGContextScaleCTM(c, k, -k);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:c flipped:YES];
    [text drawWithRect:NSMakeRect(0, floor((BD_TAB_H - high) / 2 * k) / k, room, high) options:NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine];
    [time drawAtPoint:NSMakePoint(w - ceil(time.size.width), floor((BD_TAB_H - ceil(time.size.height)) / 2 * k) / k)];
    [NSGraphicsContext restoreGraphicsState];
    return c;
}

// Whoever calls this releases it. NULL: there is no memory for one.
static CGImageRef draw(double k) {
    if (k != scale) {
        CGContextRelease(name);
        CGContextRelease(picture);
        name = open_name(look.wide - BD_TAB_TEXT_X - BD_TAB_TEXT_END, k);
        picture = open_picture(look.wide + 2 * BD_TAB_AIR, BD_TAB_H + 2 * BD_TAB_AIR, k);
        scale = k;
    }
    if (!name || !picture) return NULL;
    look.lift = move.lift;
    look.name = CGBitmapContextGetData(name), look.name_w = (int)CGBitmapContextGetWidth(name), look.name_h = (int)CGBitmapContextGetHeight(name);
    bd_tab_paint(CGBitmapContextGetData(picture), (int)CGBitmapContextGetWidth(picture), (int)CGBitmapContextGetHeight(picture), k, &look);
    return CGBitmapContextCreateImage(picture);
}

static double scale_at(NSPoint p) {
    for (NSScreen *s in NSScreen.screens)
        if (NSMouseInRect(p, s.frame, NO)) return s.backingScaleFactor;
    return scale ?: 2;
}

// ---------------------------------------------------------------- where it is

static BOOL is_held(void) { return NSEvent.pressedMouseButtons & 1; }

// Whether the button has been up for so long that nobody can have missed it.
static BOOL is_late(double now) {
    if (is_held()) up_at = 0;
    else if (!up_at) up_at = now;
    return up_at && now - up_at > BD_TAB_LATE;
}

// Its place in the band.
static BOOL find_home(NSPoint *out) {
    NSWindow *w = bd_window_at(at.window);
    if (at.w <= 0 || !w.visible || w.miniaturized) return NO;
    *out = NSMakePoint(NSMinX(w.frame) + at.x, NSMaxY(w.frame) - at.y);
    return YES;
}

// Otherwise it belongs where it did.
static void aim(void) {
    if (doing == BD_TAB_HOME) find_home(&goal);
    if (doing != BD_TAB_HANGS || !is_held()) return;
    NSPoint mouse = NSEvent.mouseLocation;
    goal = NSMakePoint(mouse.x - at.hold_x, mouse.y + at.hold_y);
}

static NSPoint corner(void) { return NSMakePoint(goal.x + move.x, goal.y + move.y); }

static void turn_to(uint32_t what) {
    NSPoint before = corner();
    doing = what;
    aim();
    bd_tab_turn(&move, before.x - goal.x, before.y - goal.y);
}

static void hide(void) {
    [frames invalidate];
    frames = nil;
    [panel orderOut:nil];
}

static void show(void) {
    double k = scale_at(corner());
    if (k != scale || look.lift != move.lift) {
        CGImageRef i = draw(k);
        [CATransaction begin];
        CATransaction.disableActions = YES;
        panel.contentView.layer.contentsScale = k;
        panel.contentView.layer.contents = (__bridge id)i;
        [CATransaction commit];
        [panel setContentSize:NSMakeSize(look.wide + 2 * BD_TAB_AIR, BD_TAB_H + 2 * BD_TAB_AIR)];
        CGImageRelease(i);
    }
    panel.alphaValue = bd_tab_seen(&move);
    [panel setFrameTopLeftPoint:NSMakePoint(corner().x - BD_TAB_AIR, corner().y + BD_TAB_AIR)];
}

@implementation BdTabMover
- (void)frame:(CADisplayLink *)link {
    (void)link;
    double now = CACurrentMediaTime();
    BOOL late = is_late(now);
    // Nobody wants it any more.
    if ((doing == BD_TAB_HANGS && late) || (doing == BD_TAB_OPENS && now - since > 1)) turn_to(BD_TAB_HOME);
    aim();
    bd_tab_step(&move, now, doing != BD_TAB_HOME, doing == BD_TAB_HOME, bd_is_calm());
    if (move.seen > 0) show();
    else hide();
}
@end

uint32_t bd_tab(uint32_t what, const BdTabAt *to, const uint8_t *text, size_t len) {
    NSString *called = [[NSString alloc] initWithBytes:text length:len encoding:NSUTF8StringEncoding] ?: @"";
    double now = CACurrentMediaTime(), wide = bd_tab_wide(to->w);
    BOOL late = is_late(now) && what == BD_TAB_HANGS;
    // Where it leaves from is where it was seen last.
    if (what == BD_TAB_HANGS && !frames) {
        if (!is_held()) return !late;
        if (!panel) panel = open_panel();
        doing = BD_TAB_HOME;
        move = (BdTabMove){.seen = 1, .at = now};
        if (!find_home(&goal)) goal = NSMakePoint(NSEvent.mouseLocation.x - to->hold_x, NSEvent.mouseLocation.y + to->hold_y);
        scale = 0;
        frames = [NSScreen.mainScreen displayLinkWithTarget:[BdTabMover new] selector:@selector(frame:)];
        [frames addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    }
    if (![title isEqual:called] || look.wide != wide || look.live != (to->live != 0) || look.shell != (to->shell != 0) || look.minutes != to->minutes) scale = 0;
    title = called, look.wide = wide, look.live = to->live != 0, look.shell = to->shell != 0, look.minutes = to->minutes, at = *to;
    if (what == BD_TAB_OPENS) since = now;
    if (what != doing) turn_to(what);
    if (frames && !panel.visible) {
        show();
        [panel orderFrontRegardless];
    }
    return !late;
}

// ---------------------------------------------------------------- a window

static NSPanel *sheet; // what a tab and a window have between them
static uint32_t turn;  // counts them, so that an earlier one does not end a later one

static CABasicAnimation *change(NSString *what, id from, id to) {
    CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:what];
    a.fromValue = from, a.toValue = to;
    return a;
}

// Fades between two moments, counted in parts of the whole.
static CAKeyframeAnimation *fade(double from, double to, double begins, double ends) {
    CAKeyframeAnimation *a = [CAKeyframeAnimation animationWithKeyPath:@"opacity"];
    a.values = @[ @(from), @(from), @(to), @(to) ];
    a.keyTimes = @[ @0, @(begins), @(ends), @1 ];
    return a;
}

static id color(uint32_t rgb) { return (__bridge id)[NSColor colorWithSRGBRed:(rgb >> 16 & 255) / 255. green:(rgb >> 8 & 255) / 255. blue:(rgb & 255) / 255. alpha:1].CGColor; }

// Its inside is counted from the top left corner, so that what is in it stays there.
static NSValue *inside(NSRect r) { return [NSValue valueWithRect:NSMakeRect(0, -r.size.height, r.size.width, r.size.height)]; }

// A plain sheet goes from one place to the other, and lets what has come there in the meantime shine through. `face`:
// the picture of the tab it was.
static void turn_into(NSRect from, NSRect to, BOOL is_window, double seen, CGImageRef face) {
    if (!sheet) sheet = open_panel();
    NSRect all = NSInsetRect(NSUnionRect(from, to), -BD_TAB_AIR, -BD_TAB_AIR);
    NSPoint a = NSMakePoint(NSMinX(from) - NSMinX(all), NSMaxY(from) - NSMinY(all)), b = NSMakePoint(NSMinX(to) - NSMinX(all), NSMaxY(to) - NSMinY(all));
    uint32_t mine = ++turn;
    [CATransaction begin];
    CATransaction.disableActions = YES;
    CATransaction.completionBlock = ^{
        if (turn == mine) [sheet orderOut:nil];
    };
    [sheet setFrame:all display:NO];
    CALayer *box = [CALayer layer];
    box.anchorPoint = CGPointMake(0, 1);
    box.position = b;
    box.bounds = inside(to).rectValue;
    box.opacity = 0;
    CAAnimationGroup *way = [CAAnimationGroup animation];
    way.animations = @[
        change(@"position", [NSValue valueWithPoint:a], [NSValue valueWithPoint:b]), change(@"bounds", inside(from), inside(to)),
        change(@"cornerRadius", @(is_window ? BD_TAB_ROUND : WINDOW_ROUND), @(is_window ? WINDOW_ROUND : BD_TAB_ROUND)),
        change(@"backgroundColor", color(is_window ? BD_TAB_BACK : GROUND), color(is_window ? GROUND : BD_TAB_BACK))
    ];
    way.duration = is_window ? UNFOLD : FOLD;
    way.timingFunction = [CAMediaTimingFunction functionWithControlPoints:0.32:0.72:0:1];
    CAKeyframeAnimation *leave = fade(seen, 0, 0.6, 1);
    leave.duration = way.duration;
    [box addAnimation:way forKey:@"way"];
    [box addAnimation:leave forKey:@"leave"];
    if (face) {
        CALayer *tab = [CALayer layer];
        tab.contents = (__bridge id)face;
        tab.frame = NSMakeRect(-BD_TAB_AIR, -BD_TAB_H - BD_TAB_AIR, look.wide + 2 * BD_TAB_AIR, BD_TAB_H + 2 * BD_TAB_AIR);
        tab.opacity = 0;
        CAKeyframeAnimation *go = fade(1, 0, 0, 0.4);
        go.duration = way.duration;
        [tab addAnimation:go forKey:@"go"];
        [box addSublayer:tab];
    }
    sheet.contentView.layer.sublayers = @[ box ];
    [CATransaction commit];
    [sheet orderFrontRegardless];
    // Now, because a window takes a while to open.
    [CATransaction flush];
}

static NSRect tab_at(NSPoint corner, double wide) { return NSMakeRect(corner.x, corner.y - BD_TAB_H, wide, BD_TAB_H); }

void bd_tab_unfold(NSWindow *w) {
    NSPoint from = corner();
    if (doing != BD_TAB_OPENS || (!frames && !find_home(&from))) return;
    BOOL calm = bd_is_calm();
    if (!frames) move.lift = 0;
    if (!calm) {
        CGImageRef face = draw(scale_at(from));
        turn_into(tab_at(from, look.wide), w.frame, YES, 1, face);
        CGImageRelease(face);
    }
    hide();
    doing = BD_TAB_HOME;
    // It comes once the sheet covers it. The system does not draw what nobody can see, so there is always a trace.
    w.alphaValue = 0.01;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, calm ? 0 : (int64_t)(0.45 * UNFOLD * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        [NSAnimationContext runAnimationGroup:^(NSAnimationContext *c) {
            c.duration = 0.25 * UNFOLD;
            w.animator.alphaValue = 1;
        }];
    });
}

void bd_tab_fold(NSWindow *w) {
    NSPoint to;
    if (bd_is_calm() || !w.visible || w.miniaturized || w.styleMask & NSWindowStyleMaskFullScreen || !find_home(&to)) return;
    turn_into(w.frame, tab_at(to, at.w), NO, w.alphaValue, NULL);
}
