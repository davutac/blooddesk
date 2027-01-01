// macOS: the cards that say how files are on their way, or ask whether they or a visitor may come.
// bd_card.h says how they look.
//
// Each has a window of its own, which takes clicks, but never the keyboard. Only the main thread touches what is in here.
#import "../bd.h"
#import "../bd_card.h"
#import "../bd_queue.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#define TOO_SOON 0.45 // nobody can have read it by then, so a click was meant for what was there before
#define MANY 256u     // cards at once. All visitors together have no more

@class BdFileCard;

@interface BdCardView : NSView
@property(weak) BdFileCard *card;
@end

// One of its buttons, for those who cannot see it.
@interface BdCardButton : NSAccessibilityElement
@property(weak) BdFileCard *card;
@property int button;
@end

@interface BdFileCard : NSObject
- (instancetype)initWithNews:(const BdCardNews *)n on:(NSScreen *)s;
- (void)hear:(const BdCardNews *)n;
- (void)leave;
- (void)click:(int)button;
- (NSRect)box; // where it is on the screen right now, without its shadow
- (void)mouse:(NSPoint)at down:(int)down; // -1: it is as it was. The place is one on the screen
- (int)moveOn:(double)now;                // as bd_card_step
- (NSArray *)parts;
- (void)goTo:(uint32_t)to; // all of them get another place on the screen
- (void)close;
@end

static NSMutableArray<BdFileCard *> *cards; // the oldest first
static BOOL is_open;                         // the mouse is over them
static BdFileCard *held;                     // the mouse was pressed on that one, and not let go yet
static CADisplayLink *frames;
static uint32_t where = BD_CARDS_BOTTOM;

// The layout has y grow downwards. Its places are those of the screen with that turned around.
static BdCardBox turned_over(NSRect r) { return (BdCardBox){NSMinX(r), -NSMaxY(r), NSWidth(r), NSHeight(r)}; }
static NSRect turned_back(BdCardBox b) { return NSMakeRect(b.x, -b.y - b.h, b.w, b.h); }

@interface BdCardMover : NSObject
@end

static void mouse_at(NSPoint at, int down); // on the screen. `down` is as in BdFileCard

static void run_frames(void) {
    if (frames || !cards.count) return;
    frames = [NSScreen.mainScreen displayLinkWithTarget:[BdCardMover new] selector:@selector(frame:)];
    [frames addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}

static NSAttributedString *styled(const char *text, double size, NSFontWeight weight, NSLineBreakMode cut) {
    NSMutableParagraphStyle *how = [NSMutableParagraphStyle new];
    how.lineBreakMode = cut;
    return [[NSAttributedString alloc] initWithString:@(text) ?: @"" attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:size weight:weight], NSForegroundColorAttributeName : NSColor.whiteColor, NSParagraphStyleAttributeName : how}];
}

@implementation BdFileCard {
    BdCardView *view;
    NSOpenPanel *chooser;
    CGContextRef all, words;
    double k, across; // pixels in a point, and how wide the picture is
    int over, pressed;
    BOOL dirty;
@public
    NSPanel *panel;
    BdCardNews news;
    BdCardPlan plan;
    BdCardTime time;
    BdCardGoal goal; // where it belongs
    int place;       // how many are in front of it, or -1 as long as nobody knows
    double moved;    // when it got to belong somewhere else
    BdCardBox room;  // what its screen leaves for windows
}

- (instancetype)initWithNews:(const BdCardNews *)n on:(NSScreen *)s {
    if (!(self = [super init])) return nil;
    place = -1;
    k = s.backingScaleFactor;
    room = turned_over(s.visibleFrame);
    over = pressed = -1;
    panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 1, 1) styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    panel.releasedWhenClosed = NO;
    panel.level = NSScreenSaverWindowLevel; // as the pills
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
    panel.opaque = NO;
    panel.backgroundColor = NSColor.clearColor;
    panel.hasShadow = NO;
    panel.hidesOnDeactivate = NO;
    panel.animationBehavior = NSWindowAnimationBehaviorNone;
    panel.excludedFromWindowsMenu = YES;
    panel.title = n->what == BD_CARD_KNOCKS ? @"Visitor" : @"Files";
    view = [BdCardView new];
    view.card = self;
    view.layer = [CALayer layer];
    view.wantsLayer = YES;
    view.layer.contentsScale = k;
    view.layer.contentsGravity = kCAGravityResize;
    panel.contentView = view;
    [self take:n];
    time = bd_card_begin(&plan, CACurrentMediaTime(), 0, n->share);
    time.pinned = bd_card_spot(where).hangs;
    if (!all || !words) return nil;
    [self announce];
    return self;
}

- (void)dealloc {
    CGContextRelease(all);
    CGContextRelease(words);
}

- (void)take:(const BdCardNews *)n {
    BOOL turned = n->what != news.what;
    news = *n;
    int count = news.count > 2 ? news.count - 2 : 0;
    NSMutableArray<NSAttributedString *> *labels = [NSMutableArray new];
    double wide[BD_CARD_BUTTONS] = {0};
    for (int i = 0; i < count; i++) {
        BOOL strong = i == count - 1;
        labels[(NSUInteger)i] = styled(news.lines[2 + i], BD_CARD_LINE_SIZE, strong ? NSFontWeightSemibold : NSFontWeightRegular, NSLineBreakByClipping);
        wide[i] = ceil(labels[(NSUInteger)i].size.width);
    }
    if (turned) {
        [chooser cancel:nil];
        plan = bd_card_plan(news.what, wide, count);
        over = pressed = -1;
        double need = bd_card_wide(fmax(plan.w, time.w.at));
        if (need > across) {
            across = need;
            CGContextRelease(all);
            all = open_picture(across, bd_card_high(), k);
        }
    }
    CGContextRelease(words);
    words = open_picture(plan.w, plan.h, k);
    dirty = YES;
    if (!words) return;
    CGContextTranslateCTM(words, 0, CGBitmapContextGetHeight(words));
    CGContextScaleCTM(words, k, -k);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:words flipped:YES];
    // The end of a name says what it is.
    [self write:styled(news.lines[0], BD_CARD_TITLE_SIZE, NSFontWeightSemibold, NSLineBreakByTruncatingMiddle) in:plan.title middle:NO];
    [self write:styled(news.lines[1], BD_CARD_LINE_SIZE, NSFontWeightRegular, NSLineBreakByTruncatingTail) in:plan.line middle:NO];
    if (plan.percent.w > 0) {
        char text[8];
        bd_card_percent(text, news.share);
        NSMutableAttributedString *much = [styled(news.what == BD_CARD_KNOCKS ? news.lines[BD_CARD_LINES - 1] : text, BD_CARD_PERCENT_SIZE, NSFontWeightSemibold, NSLineBreakByClipping) mutableCopy];
        // So that it does not tremble as it counts.
        [much addAttribute:NSFontAttributeName value:[NSFont monospacedDigitSystemFontOfSize:BD_CARD_PERCENT_SIZE weight:NSFontWeightSemibold] range:NSMakeRange(0, much.length)];
        BdCardBox b = plan.percent;
        double w = ceil(much.size.width);
        [self write:much in:(BdCardBox){b.x + b.w - w, b.y, w, b.h} middle:NO];
    }
    for (int i = 0; news.what == BD_CARD_ASKS && i < plan.count; i++) [self write:labels[(NSUInteger)i] in:plan.buttons[i] middle:YES];
    [NSGraphicsContext restoreGraphicsState];
}

- (void)write:(NSAttributedString *)text in:(BdCardBox)b middle:(BOOL)centred {
    NSSize s = text.size;
    double w = fmin(ceil(s.width), b.w), h = ceil(s.height), y = floor((b.y + (b.h - h) / 2) * k) / k, x = centred ? floor((b.x + (b.w - w) / 2) * k) / k : b.x;
    [text drawWithRect:NSMakeRect(x, y, w, h) options:NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine];
}

- (void)hear:(const BdCardNews *)n {
    if (time.left) return;
    BOOL turned = n->what != news.what;
    [self take:n];
    if (!turned) return;
    time.turned = CACurrentMediaTime();
    [self announce];
}

- (void)announce {
    view.accessibilityLabel = [NSString stringWithFormat:@"%@, %@", @(news.lines[0]) ?: @"", @(news.lines[1]) ?: @""];
    NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification, @{NSAccessibilityAnnouncementKey : view.accessibilityLabel, NSAccessibilityPriorityKey : @(NSAccessibilityPriorityMedium)});
}

- (NSArray *)parts {
    NSMutableArray *each = [NSMutableArray new];
    BdCardBox at = bd_card_place(&time, across);
    for (int i = 0; i < plan.count; i++) {
        BdCardBox b = plan.buttons[i];
        BdCardButton *one = [BdCardButton new];
        one.card = self;
        one.button = i;
        one.accessibilityParent = view;
        one.accessibilityRole = NSAccessibilityButtonRole;
        one.accessibilityLabel = @(news.lines[2 + i]) ?: @"";
        one.accessibilityFrame = NSMakeRect(NSMinX(panel.frame) + at.x + b.x, NSMaxY(panel.frame) - at.y - b.y - b.h, b.w, b.h);
        [each addObject:one];
    }
    return each;
}

- (void)leave {
    if (time.left) return;
    [chooser cancel:nil];
    panel.ignoresMouseEvents = YES;
    time.left = CACurrentMediaTime();
}

- (void)say:(uint32_t)what path:(NSString *)path {
    const char *utf8 = path.fileSystemRepresentation;
    bd_push(&bd_queues[bd_files_side(news.parcel)], (BdEvent){.kind = BD_PARCEL, .a = news.parcel, .b = what}, utf8, utf8 ? strlen(utf8) : 0);
}

- (void)click:(int)button {
    if (time.left || button < 0) return;
    uint32_t what = bd_card_means(news.what, button);
    if (what == BD_PARCEL_ACCEPTED && news.what == BD_CARD_ASKS) {
        uint8_t path[4096];
        size_t len = bd_downloads(path, sizeof path);
        bd_push(&bd_queues[bd_files_side(news.parcel)], (BdEvent){.kind = BD_PARCEL, .a = news.parcel, .b = what}, path, len);
    } else if (what) {
        [self say:what path:nil];
    } else if (chooser) {
        [chooser makeKeyAndOrderFront:nil];
    } else {
        chooser = [NSOpenPanel openPanel];
        chooser.canChooseFiles = NO;
        chooser.canChooseDirectories = YES;
        chooser.canCreateDirectories = YES;
        chooser.prompt = @"Save Here";
        chooser.message = [NSString stringWithFormat:@"Where to put %@", @(news.lines[0]) ?: @""];
        [NSApp activate];
        __weak BdFileCard *me = self;
        [chooser beginWithCompletionHandler:^(NSModalResponse r) {
            BdFileCard *card = me;
            if (!card) return;
            NSString *path = r == NSModalResponseOK ? card->chooser.URL.path : nil;
            card->chooser = nil;
            // Without a folder the question is still there.
            if (path && card->news.what == BD_CARD_ASKS && !card->time.left) [card say:BD_PARCEL_ACCEPTED path:path];
        }];
    }
}

- (NSRect)box { return turned_back(bd_card_slid(&time, bd_card_on_screen(bd_card_spot(where), &room, time.up.at, time.reach.at, time.w.at, time.h.at, time.deep.at))); }

- (void)goTo:(uint32_t)to {
    bd_card_go(&time, bd_card_spot(where), bd_card_spot(to), &room);
    moved = CACurrentMediaTime();
}

- (void)mouse:(NSPoint)p down:(int)down {
    BdCardBox at = bd_card_place(&time, across);
    // Nobody can see what is on one that is behind others.
    int hit = goal.deep > 0 ? -1 : bd_card_hit(news.what, &plan, p.x - NSMinX(panel.frame) - at.x, NSMaxY(panel.frame) - p.y - at.y), was = over;
    // The second click of two would hit the cross, which is where the button was that the first one hit.
    if (down == 1) pressed = CACurrentMediaTime() < fmax(time.turned, moved) + TOO_SOON ? -1 : hit;
    over = hit;
    if (down == 0) {
        int button = pressed;
        pressed = -1;
        if (button >= 0 && button == hit) [self click:hit];
    }
    if (over != was || down >= 0) run_frames();
}

- (int)moveOn:(double)now {
    int stale, calm = bd_is_calm();
    BdCardSpot spot = bd_card_spot(where);
    time.hangs = spot.hangs;
    // A button that is held down, but not under the mouse any more, does nothing.
    goal.share = news.share, goal.over = pressed < 0 || pressed == over ? over : -1, goal.pressed = pressed >= 0 && pressed == over, goal.calm = calm;
    int how = bd_card_step(&time, news.what, &plan, &goal, now, &stale);
    if (dirty) stale = BD_CARD_ALL;
    dirty = NO;
    BdCardLook l = bd_card_look(&time, news.what, calm);
    // It is painted anew before it can be seen again.
    if (stale && l.seen > 0) {
        BdCardWords w = {CGBitmapContextGetData(words), (int)CGBitmapContextGetWidth(words), (int)CGBitmapContextGetHeight(words)};
        bd_card_paint(CGBitmapContextGetData(all), (int)CGBitmapContextGetWidth(all), (int)CGBitmapContextGetHeight(all), k, news.what, &plan, &w, &time, l, stale);
        CGImageRef picture = CGBitmapContextCreateImage(all);
        [CATransaction begin];
        CATransaction.disableActions = YES;
        view.layer.contents = (__bridge id)picture;
        [CATransaction commit];
        CGImageRelease(picture);
    }
    if (view.layer.opacity != (float)l.seen) {
        [CATransaction begin];
        CATransaction.disableActions = YES;
        view.layer.opacity = (float)l.seen;
        [CATransaction commit];
    }
    NSRect to = turned_back(bd_card_frame(spot, &room, &time, across));
    to.origin = NSMakePoint(round(NSMinX(to) * k) / k, round(NSMinY(to) * k) / k);
    if (!NSEqualRects(panel.frame, to)) [panel setFrame:to display:NO];
    if (!panel.visible && how) [panel orderFrontRegardless];
    return how;
}

- (void)close { [panel orderOut:nil]; }
@end

@implementation BdCardButton
- (BOOL)accessibilityPerformPress {
    [self.card click:self.button];
    return self.card != nil;
}
@end

@implementation BdCardView
- (instancetype)init {
    if (!(self = [super initWithFrame:NSZeroRect])) return nil;
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect owner:self userInfo:nil]];
    return self;
}
// The program does not have to be in front for that.
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return YES; }
- (BOOL)isAccessibilityElement { return YES; }
- (NSAccessibilityRole)accessibilityRole { return NSAccessibilityGroupRole; }
- (NSArray *)accessibilityChildren { return [self.card parts]; }
// Their windows lie over each other, with a lot around each card that cannot be seen. So it counts where the mouse is, and not
// which of them hears of it.
- (void)at:(NSEvent *)e down:(int)down { mouse_at([self.window convertPointToScreen:e.locationInWindow], down); }
- (void)mouseMoved:(NSEvent *)e { [self at:e down:-1]; }
- (void)mouseEntered:(NSEvent *)e { [self at:e down:-1]; }
- (void)mouseExited:(NSEvent *)e { mouse_at(NSEvent.mouseLocation, -1); }
- (void)mouseDragged:(NSEvent *)e { [self at:e down:-1]; }
- (void)mouseDown:(NSEvent *)e { [self at:e down:1]; }
- (void)mouseUp:(NSEvent *)e { [self at:e down:0]; }
@end

// Says where each belongs, and how much room they take from the pills. Those that leave have none. Answers whether another one
// is in front of others now.
static BOOL arrange(double now) {
    int count = (int)MIN(cards.count, MANY), n = 0, order[MANY];
    BdFileCard *__unsafe_unretained stay[MANY];
    uint32_t what[MANY];
    const BdCardPlan *plans[MANY];
    BdCardGoal to[MANY] = {0};
    BOOL other = NO;
    for (int i = (int)cards.count - count; i < (int)cards.count; i++) {
        BdFileCard *c = cards[(NSUInteger)i];
        if (!c->time.left) stay[n] = c, what[n] = c->news.what, plans[n++] = &c->plan;
    }
    bd_notice_room(bd_card_pushes(bd_card_spot(where), bd_card_stack(what, plans, n, is_open, to, order)));
    for (int i = 0; i < n; i++) {
        BdFileCard *c = stay[order[i]];
        if (c->place < 0 || c->goal.up != to[order[i]].up) c->moved = now;
        other |= c->place != i;
        c->goal = to[order[i]], c->place = i;
    }
    return other;
}

// The order of the windows is that of the stack. One that leaves the front stays there until it is gone.
static void put_in_order(void) {
    for (BdFileCard *c in [cards sortedArrayUsingComparator:^NSComparisonResult(BdFileCard *a, BdFileCard *b) {
             int x = a->time.left && !a->place ? -1 : a->place, y = b->time.left && !b->place ? -1 : b->place;
             return x < y ? NSOrderedDescending : x > y ? NSOrderedAscending : NSOrderedSame;
         }])
        [c->panel orderFrontRegardless];
}

// Whether the mouse is still over them, or between two of them.
static BOOL is_under_mouse(void) {
    double high = 0, wide = 0;
    NSPoint at = NSEvent.mouseLocation;
    if (held) return YES;
    for (BdFileCard *c in cards)
        if (!c->time.left) high = fmax(high, c->goal.up + c->goal.h), wide = fmax(wide, c->goal.w);
    return cards.count && bd_card_near(bd_card_spot(where), &cards.lastObject->room, wide, high, at.x, -at.y);
}

static void mouse_at(NSPoint at, int down) {
    BdFileCard *hit = nil;
    for (BdFileCard *c in cards)
        if (!c->time.left && NSPointInRect(at, [c box]) && (!hit || c->place < hit->place)) hit = c;
    // One that slides past the mouse was not meant.
    if (hit && !bd_card_slides(&hit->time)) is_open = YES;
    if (down == 1) held = hit;
    BdFileCard *mine = held ?: hit;
    if (down == 0) held = nil;
    for (BdFileCard *c in [cards copy]) [c mouse:c == mine ? at : NSMakePoint(-1e6, -1e6) down:c == mine ? down : -1];
    run_frames();
}

@implementation BdCardMover
- (void)frame:(CADisplayLink *)link {
    (void)link;
    double now = CACurrentMediaTime();
    // Nobody says so when the mouse leaves the room between two of them.
    if (is_open) is_open = is_under_mouse();
    BOOL other = arrange(now), moves = is_open;
    for (NSUInteger i = 0; i < cards.count;) {
        BdFileCard *c = cards[i];
        int how = [c moveOn:now];
        if (!how) {
            if (held == c) held = nil;
            [c close];
            [cards removeObjectAtIndex:i];
            moves = YES;
            continue;
        }
        moves |= how == 2;
        i++;
    }
    if (other) put_in_order();
    if (moves) return;
    [frames invalidate];
    frames = nil;
}
@end

static BdFileCard *card_of(uint32_t parcel) {
    for (BdFileCard *c in cards)
        if (c->news.parcel == parcel) return c;
    return nil;
}

// The screen where someone is, but never two at once.
static NSScreen *screen_now(void) {
    if (cards.count) return cards.firstObject->panel.screen ?: NSScreen.mainScreen;
    for (NSScreen *s in NSScreen.screens)
        if (NSMouseInRect(NSEvent.mouseLocation, s.frame, NO)) return s;
    return NSScreen.mainScreen;
}

void bd_parcel_card(uint32_t parcel, uint32_t what, uint32_t share, const uint8_t *text, size_t len) {
    BdCardNews n = bd_card_news(parcel, what, share, text, len);
    if (what) bd_be_app(); // only an app has windows
    dispatch_async(dispatch_get_main_queue(), ^{
        BdFileCard *c = card_of(parcel);
        // Whoever wants to come in waits until someone can see it. How much time is left is said again and again, so it comes then.
        if (!c && what == BD_CARD_KNOCKS && !bd_desktop_shows()) return;
        NSScreen *on = c || !what ? nil : screen_now();
        if (c && what) [c hear:&n];
        else if (c) [c leave];
        else if (on && (c = [[BdFileCard alloc] initWithNews:&n on:on])) {
            if (!cards) cards = [NSMutableArray new];
            [cards addObject:c];
            arrange(CACurrentMediaTime());
            // It does not come from anywhere else. That it has a place now is news for the windows.
            c->time.up.at = c->goal.up, c->time.deep.at = c->goal.deep, c->time.w.at = c->goal.w, c->time.h.at = c->goal.h, c->time.reach.at = c->goal.reach;
            c->place = -1;
        }
        run_frames();
    });
}

void bd_cards_at(uint32_t at) {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (at == where) return;
        for (BdFileCard *c in cards) [c goTo:at];
        where = at;
        is_open = NO;
        run_frames();
    });
}
