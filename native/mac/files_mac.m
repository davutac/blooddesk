// macOS: files of a visitor, pulled over the desktop as if someone had picked them up here. Whatever they are dropped
// on asks for each of them, and says where it wants it: they are promises, as those of a mail program are.
//
// The system starts to pull only for a press of the mouse in a window of ours. So one that nobody sees comes up under
// the pointer, and the button goes down the way it does for a visitor.
#import "../bd.h"
#import "../bd_queue.h"
#import "bd_mac.h"
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#define REACH 160.0       // how large that window is: the pointer may be on its way
#define ICON 48.0
#define TRIES 25          // to have the window under the pointer, and how long between them
#define TRY_MS 15
#define PRESS_MS 600      // after that the press got lost

// Where a parcel is, for this file. Only the main thread changes it.
typedef enum {
    REACHES, // the window comes up, and the button goes down
    PULLED,  // it hangs from the pointer
    ENDED    // it was let go
} Stage;

@interface BdParcel : NSObject <NSFilePromiseProviderDelegate, NSDraggingSource>
- (instancetype)initWithNumber:(uint32_t)n list:(NSString *)list;
- (void)reach;
- (void)pull:(NSEvent *)e;
- (void)forget;
- (void)item:(uint32_t)i done:(BOOL)ok;
@end

// It takes the press, and refuses whatever hangs from the pointer.
@interface BdCatch : NSView
@property(weak) BdParcel *parcel;
@end

static NSMutableDictionary<NSNumber *, BdParcel *> *parcels; // only for the main thread

static void raise_parcel(uint32_t parcel, uint32_t what, uint32_t item, const char *path) {
    BdQueue *q = &bd_queues[BD_FILES];
    bd_push(q, (BdEvent){.kind = BD_PARCEL, .a = parcel, .b = what, .c = item}, path, path ? strlen(path) : 0);
}

static void later(uint32_t ms, dispatch_block_t f) { dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)ms * (int64_t)NSEC_PER_MSEC), dispatch_get_main_queue(), f); }

@implementation BdCatch
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return YES; }
- (void)mouseDown:(NSEvent *)e { [self.parcel pull:e]; }
@end

@implementation BdParcel {
    uint32_t number;
    NSMutableArray<NSDictionary *> *items; // those that are not inside of others: "i", "name", "type"
    NSOperationQueue *asks;
    NSMutableDictionary<NSNumber *, void (^)(NSError *)> *waiting; // guarded by itself: whoever took one of them, until it is there
    NSPanel *panel;
@public
    Stage stage;
    BOOL gone; // guarded by `waiting`: nobody gets any of it
}

- (instancetype)initWithNumber:(uint32_t)n list:(NSString *)list {
    if (!(self = [super init])) return nil;
    number = n;
    items = [NSMutableArray new];
    waiting = [NSMutableDictionary new];
    asks = [NSOperationQueue new];
    asks.maxConcurrentOperationCount = 1;
    NSUInteger i = 0;
    for (NSString *line in [list componentsSeparatedByString:@"\n"]) {
        NSRange size = line.length > 2 ? [line rangeOfString:@" " options:0 range:NSMakeRange(2, line.length - 2)] : NSMakeRange(NSNotFound, 0);
        if (size.location == NSNotFound) continue;
        NSString *name = [line substringFromIndex:NSMaxRange(size)], *end = name.pathExtension;
        unichar kind = [line characterAtIndex:0];
        if (![name containsString:@"/"]) {
            // Some folders are one thing to people, such as a program.
            UTType *plain = kind == 'D' ? UTTypeFolder : kind == 'P' ? UTTypeUnixExecutable : UTTypeData;
            UTType *type = end.length ? [UTType typeWithFilenameExtension:end conformingToType:kind == 'D' ? UTTypeDirectory : UTTypeData] : nil;
            [items addObject:@{@"i" : @(i), @"name" : name, @"type" : type && !type.dynamic ? type : plain}];
        }
        i++;
    }
    return self;
}

- (void)cover {
    if (!panel) {
        panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, REACH, REACH) styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
        panel.releasedWhenClosed = NO;
        panel.level = NSScreenSaverWindowLevel + 1; // also over the cards
        panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
        panel.opaque = NO;
        panel.backgroundColor = NSColor.clearColor;
        panel.hasShadow = NO;
        panel.hidesOnDeactivate = NO;
        panel.animationBehavior = NSWindowAnimationBehaviorNone;
        panel.excludedFromWindowsMenu = YES;
        panel.ignoresMouseEvents = NO; // said aloud it holds for places with nothing in them, too
        BdCatch *v = [BdCatch new];
        v.parcel = self;
        panel.contentView = v;
    }
    NSPoint at = NSEvent.mouseLocation;
    [panel setFrameOrigin:NSMakePoint(round(at.x - REACH / 2), round(at.y - REACH / 2))];
    [panel orderFrontRegardless];
}

- (void)uncover {
    [panel orderOut:nil];
    panel = nil;
}

// Calls `f` once the window is what the pointer is over, and `fail` if it never is.
- (void)under:(int)tries then:(dispatch_block_t)f fail:(dispatch_block_t)fail {
    if (stage == ENDED) return [self uncover];
    if (panel && [NSWindow windowNumberAtPoint:NSEvent.mouseLocation belowWindowWithWindowNumber:0] == panel.windowNumber) return f();
    if (!tries) return fail();
    [self cover];
    later(TRY_MS, ^{ [self under:tries - 1 then:f fail:fail]; });
}

- (void)stuck {
    if (stage != REACHES) return;
    stage = ENDED;
    [self uncover];
    if (!gone) raise_parcel(number, BD_PARCEL_STUCK, 0, NULL);
}

- (void)reach {
    if (!items.count) return [self stuck];
    [self under:TRIES then:^{
        if (self->gone || !bd_carry(1, NULL)) return [self stuck];
        later(PRESS_MS, ^{
            if (self->stage != REACHES) return;
            bd_carry(0, NULL);
            [self stuck];
        });
    } fail:^{ [self stuck]; }];
}

- (void)pull:(NSEvent *)e {
    // Someone at this computer clicked there.
    if (stage != REACHES || gone) return;
    NSMutableArray<NSDraggingItem *> *all = [NSMutableArray new];
    NSPoint at = [panel.contentView convertPoint:e.locationInWindow fromView:nil];
    for (NSDictionary *x in items) {
        UTType *type = x[@"type"];
        NSFilePromiseProvider *p = [[NSFilePromiseProvider alloc] initWithFileType:type.identifier delegate:self];
        p.userInfo = x;
        NSDraggingItem *one = [[NSDraggingItem alloc] initWithPasteboardWriter:p];
        NSImage *icon = [NSWorkspace.sharedWorkspace iconForContentType:type];
        double off = 4.0 * (double)MIN(all.count, 4u);
        [one setDraggingFrame:NSMakeRect(at.x - ICON / 2 + off, at.y - ICON / 2 - off, ICON, ICON) contents:icon];
        [all addObject:one];
    }
    stage = PULLED;
    NSDraggingSession *s = [panel.contentView beginDraggingSessionWithItems:all event:e source:self];
    s.animatesToStartingPositionsOnCancelOrFail = NO;
    if (all.count > 1) s.draggingFormation = NSDraggingFormationStack;
}

// Nobody gets any of it from now on.
- (void)forget {
    NSArray<void (^)(NSError *)> *all;
    @synchronized(waiting) {
        gone = YES;
        all = waiting.allValues;
        [waiting removeAllObjects];
    }
    for (void (^f)(NSError *) in all) f([NSError errorWithDomain:NSCocoaErrorDomain code:NSUserCancelledError userInfo:nil]);
    if (stage != PULLED) return;
    // Dropped where nothing takes it. If that window does not come up, whatever takes it gets nothing.
    dispatch_block_t drop = ^{ bd_carry(0, NULL); };
    [self under:TRIES then:drop fail:drop];
}

- (void)item:(uint32_t)i done:(BOOL)ok {
    void (^f)(NSError *);
    @synchronized(waiting) {
        f = waiting[@(i)];
        [waiting removeObjectForKey:@(i)];
    }
    if (f) f(ok ? nil : [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileWriteUnknownError userInfo:nil]);
}

- (BOOL)isOver {
    @synchronized(waiting) { return stage == ENDED && !waiting.count; }
}

// ---------------------------------------------------------------- what the system asks

- (NSDragOperation)draggingSession:(NSDraggingSession *)s sourceOperationMaskForDraggingContext:(NSDraggingContext)c { return NSDragOperationCopy; }
// The visitor may hold keys that mean something on their computer.
- (BOOL)ignoreModifierKeysForDraggingSession:(NSDraggingSession *)s { return YES; }

- (void)draggingSession:(NSDraggingSession *)s willBeginAtPoint:(NSPoint)p {
    if (!gone) raise_parcel(number, BD_PARCEL_LIFTED, 0, NULL);
    // Not before it has begun: the window is where it begins.
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!self->gone) [self uncover];
    });
}

- (void)draggingSession:(NSDraggingSession *)s endedAtPoint:(NSPoint)p operation:(NSDragOperation)what {
    stage = ENDED;
    [self uncover];
    bd_carry(0, NULL); // someone at this computer may have let go of it
    if (!gone && what == NSDragOperationNone) raise_parcel(number, BD_PARCEL_SPURNED, 0, NULL);
}

- (NSString *)filePromiseProvider:(NSFilePromiseProvider *)p fileNameForType:(NSString *)type { return p.userInfo[@"name"]; }
- (NSOperationQueue *)operationQueueForFilePromiseProvider:(NSFilePromiseProvider *)p { return asks; }

- (void)filePromiseProvider:(NSFilePromiseProvider *)p writePromiseToURL:(NSURL *)url completionHandler:(void (^)(NSError *))f {
    NSNumber *i = p.userInfo[@"i"];
    BOOL late;
    @synchronized(waiting) {
        late = gone || waiting[i];
        if (!late) waiting[i] = [f copy];
    }
    if (late) return f([NSError errorWithDomain:NSCocoaErrorDomain code:NSUserCancelledError userInfo:nil]);
    // A full queue drops what comes. Someone may take thousands of them at once.
    BdQueue *q = &bd_queues[BD_FILES];
    for (;;) {
        bd_lock(&q->lock);
        uint32_t n = q->count;
        bd_unlock(&q->lock);
        if (n < BD_QUEUE_MAX / 2) break;
        usleep(2000);
    }
    raise_parcel(number, BD_PARCEL_TAKEN, i.unsignedIntValue, url.path.fileSystemRepresentation);
}
@end

void bd_parcel_lift(uint32_t parcel, const uint8_t *list, size_t len) {
    NSString *text = [[NSString alloc] initWithBytes:list length:len encoding:NSUTF8StringEncoding];
    bd_be_app(); // only an app has windows
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!parcels) parcels = [NSMutableDictionary new];
        for (NSNumber *n in parcels.allKeys)
            if ([parcels[n] isOver]) [parcels removeObjectForKey:n];
        BdParcel *p = [[BdParcel alloc] initWithNumber:parcel list:text ?: @""];
        parcels[@(parcel)] = p;
        [p reach];
    });
}

// Right here: the pointer may go on before the main thread gets to it.
void bd_parcel_drop(uint32_t parcel, uint32_t x, uint32_t y) {
    (void)parcel;
    CGPoint at;
    CGRect screen;
    bd_carry(0, bd_shared_place(x, y, &at, &screen) ? &at : NULL);
}

void bd_parcel_abort(uint32_t parcel) {
    dispatch_async(dispatch_get_main_queue(), ^{ [parcels[@(parcel)] forget]; });
}

int32_t bd_parcel_put(uint32_t parcel, uint32_t item, const uint8_t *data, size_t len, uint32_t last) {
    (void)parcel, (void)item, (void)data, (void)len, (void)last;
    return 1; // each of them has a path here
}

void bd_parcel_done(uint32_t parcel, uint32_t item, uint32_t ok) {
    dispatch_async(dispatch_get_main_queue(), ^{ [parcels[@(parcel)] item:item done:ok != 0]; });
}

uint32_t bd_downloads(uint8_t *buf, size_t len) {
    @autoreleasepool {
        const char *path = NSSearchPathForDirectoriesInDomains(NSDownloadsDirectory, NSUserDomainMask, YES).firstObject.fileSystemRepresentation;
        size_t n = path ? strlen(path) : 0;
        if (!n || n > len) return 0;
        memcpy(buf, path, n);
        return (uint32_t)n;
    }
}

uint32_t bd_compose(const uint8_t *text, size_t len, uint8_t *out, size_t room) {
    @autoreleasepool {
        NSString *was = [[NSString alloc] initWithBytes:text length:len encoding:NSUTF8StringEncoding];
        NSData *is = [was.precomposedStringWithCanonicalMapping dataUsingEncoding:NSUTF8StringEncoding];
        if (!is.length || is.length > room || (is.length == len && !memcmp(is.bytes, text, len))) return 0;
        memcpy(out, is.bytes, is.length);
        return (uint32_t)is.length;
    }
}

void bd_mark_foreign(const uint8_t *path, size_t len) {
    @autoreleasepool {
        NSString *p = [[NSString alloc] initWithBytes:path length:len encoding:NSUTF8StringEncoding];
        NSDictionary *from = @{(__bridge NSString *)kLSQuarantineAgentNameKey : @"BloodDesk", (__bridge NSString *)kLSQuarantineTypeKey : (__bridge NSString *)kLSQuarantineTypeOtherDownload};
        if (p.length) [[NSURL fileURLWithPath:p] setResourceValue:from forKey:NSURLQuarantinePropertiesKey error:NULL];
    }
}
