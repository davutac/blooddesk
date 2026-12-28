// macOS: notices when someone at this computer uses the mouse. bd_hand.h says what for.
#import "../bd.h"
#import "../bd_hand.h"
#import <ApplicationServices/ApplicationServices.h>
#import <pthread.h>
#import <time.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; // guards all of these
static BdHand hand;
static BOOL wanted, watching;

static uint64_t now_ms(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000; }

static CGEventRef on_mouse(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *its) {
    (void)proxy;
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        CGEventTapEnable(*(CFMachPortRef *)its, true);
        return e;
    }
    // Events that a program made, such as those we make for a visitor, carry its number.
    if (CGEventGetIntegerValueField(e, kCGEventSourceUnixProcessID)) return e;
    uint64_t now = now_ms();
    uint32_t button = (uint32_t)CGEventGetIntegerValueField(e, kCGMouseEventButtonNumber);
    pthread_mutex_lock(&lock);
    switch (type) {
    case kCGEventLeftMouseDown:
    case kCGEventRightMouseDown:
    case kCGEventOtherMouseDown: bd_hand_pressed(&hand, button, 1, now); break;
    case kCGEventLeftMouseUp:
    case kCGEventRightMouseUp:
    case kCGEventOtherMouseUp: bd_hand_pressed(&hand, button, 0, now); break;
    case kCGEventScrollWheel:
        // After a swipe the system goes on scrolling by itself.
        if (!CGEventGetIntegerValueField(e, kCGScrollWheelEventMomentumPhase)) hand.used = now;
        break;
    default: bd_hand_moved(&hand, CGEventGetIntegerValueField(e, kCGMouseEventDeltaX), CGEventGetIntegerValueField(e, kCGMouseEventDeltaY), now);
    }
    pthread_mutex_unlock(&lock);
    return e;
}

static CFMachPortRef open_tap(CFMachPortRef *its) {
    static const CGEventType WHICH[] = {
        kCGEventMouseMoved, kCGEventLeftMouseDragged, kCGEventRightMouseDragged, kCGEventOtherMouseDragged, kCGEventScrollWheel,
        kCGEventLeftMouseDown, kCGEventLeftMouseUp, kCGEventRightMouseDown, kCGEventRightMouseUp, kCGEventOtherMouseDown, kCGEventOtherMouseUp,
    };
    // Without this permission a visitor cannot move the pointer either. Trying would only raise a question.
    if (!AXIsProcessTrusted()) return NULL;
    CGEventMask all = 0;
    for (size_t i = 0; i < sizeof WHICH / sizeof *WHICH; i++) all |= CGEventMaskBit(WHICH[i]);
    CFMachPortRef tap = CGEventTapCreate(kCGSessionEventTap, kCGTailAppendEventTap, kCGEventTapOptionListenOnly, all, on_mouse, its);
    CFRunLoopSourceRef source = tap ? CFMachPortCreateRunLoopSource(NULL, tap, 0) : NULL;
    if (source) {
        CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
        CFRelease(source);
    }
    return tap;
}

static void *watch(void *unused) {
    (void)unused;
    pthread_setname_np("bd hand");
    CFMachPortRef tap = NULL;
    for (;;) {
        pthread_mutex_lock(&lock);
        BOOL on = watching = wanted;
        pthread_mutex_unlock(&lock);
        if (!on) break;
        // The owner may give the permission in the middle of a visit.
        if (!tap) tap = open_tap(&tap);
        if (!tap || CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1, false) == kCFRunLoopRunFinished) usleep(500000);
    }
    if (tap) {
        CFMachPortInvalidate(tap);
        CFRelease(tap);
    }
    return NULL;
}

void bd_hand_watch(int on) {
    pthread_t t;
    pthread_mutex_lock(&lock);
    wanted = on != 0;
    if (on && !watching && !pthread_create(&t, NULL, watch, NULL)) {
        watching = YES;
        pthread_detach(t);
    }
    pthread_mutex_unlock(&lock);
}

uint32_t bd_mouse_idle(void) {
    pthread_mutex_lock(&lock);
    uint32_t down = 0;
    for (uint32_t b = 0; hand.held >> b; b++)
        if (CGEventSourceButtonState(kCGEventSourceStateHIDSystemState, (CGMouseButton)b)) down |= 1u << b;
    uint32_t ms = bd_hand_idle(&hand, down, now_ms());
    pthread_mutex_unlock(&lock);
    return ms;
}
