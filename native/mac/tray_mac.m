// macOS: the item in the menu bar that shows that this computer is shared in the background. Only the main
// thread comes here.
#import "../bd_tray.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <pthread.h>

#define SIZE 18 // in points

@interface BdTray : NSObject
@property NSStatusItem *item;
@property NSMenuItem *words, *share;
@property NSArray<NSMenuItem *> *guests; // right below the words
@property NSData *visits;
@property NSString *names;
@property uint32_t state;
@property int64_t picked;
@end

@implementation BdTray
- (instancetype)init {
    if (!(self = [super init])) return nil;
    NSMenu *menu = [NSMenu new];
    menu.autoenablesItems = NO;
    _words = [menu addItemWithTitle:@"" action:nil keyEquivalent:@""];
    _words.enabled = NO;
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:@"Open BloodDesk" action:@selector(open:) keyEquivalent:@""].target = self;
    _share = [menu addItemWithTitle:@"Share This Computer" action:@selector(flip:) keyEquivalent:@""];
    _share.target = self;
    _item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    _item.menu = menu;
    return self;
}

- (void)open:(id)sender {
    (void)sender;
    bd_open_window();
}

- (void)flip:(id)sender {
    (void)sender;
    self.picked = BD_TRAY_FLIPPED;
}

- (void)dismiss:(NSMenuItem *)sender { self.picked = sender.tag; }

- (void)list:(NSData *)visits names:(NSString *)names {
    if ([visits isEqualToData:self.visits] && [names isEqualToString:self.names]) return;
    self.visits = visits;
    self.names = names;
    for (NSMenuItem *old in self.guests) [self.item.menu removeItem:old];
    NSArray<NSString *> *each = [names componentsSeparatedByString:@"\n"];
    NSMutableArray<NSMenuItem *> *guests = [NSMutableArray new];
    const uint32_t *visit = visits.bytes;
    for (NSUInteger i = 0; i < visits.length / sizeof *visit && i < each.count; i++) {
        NSMenuItem *one = [[NSMenuItem alloc] initWithTitle:[@"Disconnect " stringByAppendingString:each[i]] action:@selector(dismiss:) keyEquivalent:@""];
        one.target = self;
        one.tag = visit[i];
        [self.item.menu insertItem:one atIndex:(NSInteger)i + 1];
        [guests addObject:one];
    }
    self.guests = guests;
}
@end

static NSImage *picture_of(uint32_t state) {
    BOOL busy = state == BD_TRAY_BUSY;
    NSImage *all = [[NSImage alloc] initWithSize:NSMakeSize(SIZE, SIZE)];
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    for (int k = 1; k <= 2; k++) {
        int size = SIZE * k;
        CGContextRef c = CGBitmapContextCreate(NULL, (size_t)size, (size_t)size, 8, (size_t)size * 4, rgb, (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
        if (!c) continue;
        bd_tray_paint(CGBitmapContextGetData(c), size, busy ? BD_TRAY_RED : 0, busy);
        CGImageRef picture = CGBitmapContextCreateImage(c);
        NSBitmapImageRep *one = [[NSBitmapImageRep alloc] initWithCGImage:picture];
        one.size = all.size;
        [all addRepresentation:one];
        CGImageRelease(picture);
        CGContextRelease(c);
    }
    CGColorSpaceRelease(rgb);
    // macOS gives it the colour of the others, except while someone is here.
    all.template = !busy;
    return all;
}

int64_t bd_tray(uint32_t state, const uint8_t *words, size_t len, const uint32_t *visits, size_t count, const uint8_t *names, size_t names_len, const uint8_t *home, size_t home_len) {
    (void)home, (void)home_len; // macOS starts this program with the usual one
    static BdTray *it;
    if (!pthread_main_np()) return 0;
    @autoreleasepool {
        if (state == BD_TRAY_NONE) {
            if (it) [NSStatusBar.systemStatusBar removeStatusItem:it.item];
            it = nil;
            return 0;
        }
        if (!bd_be_app()) return 0; // it will be, the next time
        if (!it) it = [BdTray new];
        NSString *text = [[NSString alloc] initWithBytes:words length:len encoding:NSUTF8StringEncoding] ?: @"";
        NSStatusBarButton *button = it.item.button;
        if (it.state != state) {
            it.state = state;
            it.share.state = state == BD_TRAY_OFF ? NSControlStateValueOff : NSControlStateValueOn;
            button.image = picture_of(state);
            button.appearsDisabled = state == BD_TRAY_OFF || state == BD_TRAY_WAITING;
        }
        if (![it.words.title isEqualToString:text]) {
            it.words.title = text;
            button.toolTip = [@"BloodDesk: " stringByAppendingString:text];
            button.accessibilityLabel = button.toolTip;
        }
        [it list:[NSData dataWithBytes:visits length:count * sizeof *visits]
            names:[[NSString alloc] initWithBytes:names length:names_len encoding:NSUTF8StringEncoding] ?: @""];
        int64_t picked = it.picked;
        it.picked = 0;
        return picked;
    }
}
