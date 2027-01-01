// macOS: the tab outside the band, how it becomes a window and a window becomes a tab, and the picture of the place
// for that. bd_tab.h says how it looks and moves.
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

// A picture of a tab.
typedef struct {
    CGContextRef picture, name;
    BdTab look;
    NSString *title;
    double scale; // of the picture. 0: it has to be drawn again
} Face;

static NSPanel *panel;       // the tab
static CADisplayLink *frames; // it runs as long as that shows
static Face face;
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

// Has it look like that from now on.
static void dress(Face *f, NSString *title, BdTab look) {
    const BdTab *was = &f->look;
    if (![f->title isEqual:title] || was->wide != look.wide || was->live != look.live || was->shell != look.shell || was->hint != look.hint || was->minutes != look.minutes) f->scale = 0;
    f->title = title;
    f->look.wide = look.wide, f->look.live = look.live, f->look.shell = look.shell, f->look.hint = look.hint, f->look.minutes = look.minutes;
}

// Says in `look` where the time in it starts.
static CGContextRef open_name(Face *f, double k) {
    double w = bd_tab_room(&f->look);
    CGContextRef c = open_picture(w, BD_TAB_H, k);
    if (!c) return NULL;
    NSMutableParagraphStyle *cut = [NSMutableParagraphStyle new];
    cut.lineBreakMode = NSLineBreakByTruncatingTail;
    NSAttributedString *text = [[NSAttributedString alloc] initWithString:f->title attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:BD_TAB_SIZE], NSForegroundColorAttributeName : NSColor.whiteColor, NSParagraphStyleAttributeName : cut}];
    double high = ceil(text.size.height), room = w;
    NSAttributedString *time = nil;
    f->look.time_x = (int)CGBitmapContextGetWidth(c);
    if (f->look.minutes >= 0) {
        time = [[NSAttributedString alloc] initWithString:[NSString stringWithFormat:@"%02d:%02d", f->look.minutes / 60, f->look.minutes % 60] attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:BD_TAB_TIME_SIZE], NSForegroundColorAttributeName : NSColor.whiteColor}];
        double from = w - ceil(time.size.width);
        f->look.time_x = (int)floor(from * k);
        room = fmax(0, from - BD_TAB_TIME_GAP);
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
static CGImageRef draw(Face *f, double k, double lift) {
    if (k != f->scale) {
        CGContextRelease(f->name);
        CGContextRelease(f->picture);
        f->name = open_name(f, k);
        f->picture = open_picture(f->look.wide + 2 * BD_TAB_AIR, BD_TAB_H + 2 * BD_TAB_AIR, k);
        f->scale = k;
    }
    if (!f->name || !f->picture) return NULL;
    f->look.lift = lift;
    f->look.name = CGBitmapContextGetData(f->name), f->look.name_w = (int)CGBitmapContextGetWidth(f->name), f->look.name_h = (int)CGBitmapContextGetHeight(f->name);
    bd_tab_paint(CGBitmapContextGetData(f->picture), (int)CGBitmapContextGetWidth(f->picture), (int)CGBitmapContextGetHeight(f->picture), k, &f->look);
    return CGBitmapContextCreateImage(f->picture);
}

// Shows it in its panel, with its top left corner there.
static void show_face(Face *f, NSPanel *p, NSPoint corner, double k, const BdTabMove *m) {
    if (k != f->scale || f->look.lift != m->lift) {
        CGImageRef i = draw(f, k, m->lift);
        [CATransaction begin];
        CATransaction.disableActions = YES;
        p.contentView.layer.contentsScale = k;
        p.contentView.layer.contents = (__bridge id)i;
        [CATransaction commit];
        [p setContentSize:NSMakeSize(f->look.wide + 2 * BD_TAB_AIR, BD_TAB_H + 2 * BD_TAB_AIR)];
        CGImageRelease(i);
    }
    p.alphaValue = bd_tab_seen(m);
    [p setFrameTopLeftPoint:NSMakePoint(corner.x - BD_TAB_AIR, corner.y + BD_TAB_AIR)];
}

static double scale_at(NSPoint p) {
    for (NSScreen *s in NSScreen.screens)
        if (NSMouseInRect(p, s.frame, NO)) return s.backingScaleFactor;
    return NSScreen.mainScreen.backingScaleFactor ?: 2;
}

// ---------------------------------------------------------------- where it is

static BOOL is_held(void) { return NSEvent.pressedMouseButtons & 1; }

// Whether the button has been up for so long that nobody can have missed it. `since`: when that was first seen.
static BOOL is_late(double *since, double now) {
    if (is_held()) *since = 0;
    else if (!*since) *since = now;
    return *since && now - *since > BD_TAB_LATE;
}

// That place in a window, on the screen.
static BOOL find_place(uint32_t window, double x, double y, NSPoint *out) {
    NSWindow *w = bd_window_at(window);
    if (!w.visible || w.miniaturized) return NO;
    *out = NSMakePoint(NSMinX(w.frame) + x, NSMaxY(w.frame) - y);
    return YES;
}

// Its place in the band.
static BOOL find_home(NSPoint *out) { return at.w > 0 && find_place(at.window, at.x, at.y, out); }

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

static void show(void) { show_face(&face, panel, corner(), scale_at(corner()), &move); }

// ---------------------------------------------------------------- where a window would become one

static struct {
    NSPanel *panel;
    CADisplayLink *frames; // it runs as long as that shows
    Face face;
    BdTabMove move;
    BdHome home;
    int32_t place;         // which one of those there
    NSPoint goal;          // where that is, on the screen
    BOOL goes;             // nobody holds a window there any more
    double up_at;          // as above
} hint;

static void show_hint(void) {
    find_place(hint.home.home, hint.home.x + hint.place * hint.home.step, hint.home.y, &hint.goal);
    NSPoint corner = NSMakePoint(hint.goal.x + hint.move.x, hint.goal.y + hint.move.y);
    show_face(&hint.face, hint.panel, corner, scale_at(corner), &hint.move);
}

@implementation BdTabMover
- (void)frame:(CADisplayLink *)link {
    (void)link;
    double now = CACurrentMediaTime();
    BOOL late = is_late(&up_at, now);
    // Nobody wants it any more.
    if ((doing == BD_TAB_HANGS && late) || (doing == BD_TAB_OPENS && now - since > 1)) turn_to(BD_TAB_HOME);
    aim();
    bd_tab_step(&move, now, doing != BD_TAB_HOME, doing == BD_TAB_HOME, bd_is_calm());
    if (move.seen > 0) show();
    else hide();
}

- (void)hint:(CADisplayLink *)link {
    (void)link;
    double now = CACurrentMediaTime();
    // Let go there, it stays until the tab is there, but not if none comes.
    if (is_late(&hint.up_at, now)) hint.goes = YES;
    bd_tab_step_hint(&hint.move, now, hint.goes, bd_is_calm());
    if (hint.move.seen > 0 || !hint.goes) {
        show_hint();
        return;
    }
    [hint.frames invalidate];
    hint.frames = nil;
    [hint.panel orderOut:nil];
}
@end

int32_t bd_tab_hint(const BdHome *home, NSString *title, double x) {
    int32_t place = bd_tab_place(x, home->x, home->step, home->tabs);
    NSPoint to;
    if (!find_place(home->home, home->x + place * home->step, home->y, &to)) return place;
    dress(&hint.face, title, (BdTab){.wide = home->w, .live = home->live != 0, .shell = home->shell != 0, .hint = 1, .minutes = home->w < BD_TAB_MIN ? -1 : home->minutes});
    BOOL comes = !hint.frames;
    // It comes up together with the strip, and from one place to another it slides.
    if (comes) hint.move = (BdTabMove){.y = (double)home->there - home->rise, .lift = 1, .at = CACurrentMediaTime()};
    else if (place != hint.place || home->home != hint.home.home) bd_tab_turn(&hint.move, hint.goal.x + hint.move.x - to.x, hint.goal.y + hint.move.y - to.y);
    hint.home = *home, hint.place = place, hint.goal = to, hint.goes = NO, hint.up_at = 0;
    if (!comes) return place;
    if (!hint.panel) hint.panel = open_panel();
    show_hint();
    [hint.panel orderFrontRegardless];
    hint.frames = [NSScreen.mainScreen displayLinkWithTarget:[BdTabMover new] selector:@selector(hint:)];
    [hint.frames addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    return place;
}

void bd_tab_unhint(void) { hint.goes = YES; }

uint32_t bd_tab(uint32_t what, const BdTabAt *to, const uint8_t *text, size_t len) {
    NSString *called = [[NSString alloc] initWithBytes:text length:len encoding:NSUTF8StringEncoding] ?: @"";
    double now = CACurrentMediaTime();
    BOOL late = is_late(&up_at, now) && what == BD_TAB_HANGS;
    // Where it leaves from is where it was seen last.
    if (what == BD_TAB_HANGS && !frames) {
        if (!is_held()) return !late;
        if (!panel) panel = open_panel();
        doing = BD_TAB_HOME;
        move = (BdTabMove){.seen = 1, .at = now};
        if (!find_home(&goal)) goal = NSMakePoint(NSEvent.mouseLocation.x - to->hold_x, NSEvent.mouseLocation.y + to->hold_y);
        face.scale = 0;
        frames = [NSScreen.mainScreen displayLinkWithTarget:[BdTabMover new] selector:@selector(frame:)];
        [frames addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    }
    dress(&face, called, (BdTab){.wide = bd_tab_wide(to->w), .live = to->live != 0, .shell = to->shell != 0, .minutes = to->minutes});
    at = *to;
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

// A plain sheet goes from one place to the other, and lets what has come there in the meantime shine through.
// `tab_face`: the picture of the tab it was.
static void turn_into(NSRect from, NSRect to, BOOL is_window, double seen, CGImageRef tab_face) {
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
    if (tab_face) {
        CALayer *tab = [CALayer layer];
        tab.contents = (__bridge id)tab_face;
        tab.frame = NSMakeRect(-BD_TAB_AIR, -BD_TAB_H - BD_TAB_AIR, face.look.wide + 2 * BD_TAB_AIR, BD_TAB_H + 2 * BD_TAB_AIR);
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
        CGImageRef was = draw(&face, scale_at(from), move.lift);
        turn_into(tab_at(from, face.look.wide), w.frame, YES, 1, was);
        CGImageRelease(was);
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
