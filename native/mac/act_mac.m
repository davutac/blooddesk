// macOS: what a visitor can have this computer do, besides using its mouse and its keyboard. Who may do that is
// up to src/host.blood. Nothing here blocks the input of the people at a Mac, and it has no Ctrl+Alt+Del.
#import "../bd.h"
#import "bd_mac.h"
#import <dlfcn.h>
#import <stdatomic.h>

// What Lock Screen in the Apple menu does. macOS has no public call for it, only a shortcut that its owner may
// have given to something else.
static int (*find_lock(void))(void) {
    static int (*lock)(void);
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        void *login = dlopen("/System/Library/PrivateFrameworks/login.framework/login", RTLD_LAZY);
        if (login) lock = (int (*)(void))dlsym(login, "SACLockScreenImmediate");
    });
    return lock;
}

// Whether macOS lets this program ask loginwindow, which everyone's session belongs to, for a restart. With `ask` it
// asks the owner if they have not decided yet, and waits for them.
static OSStatus may_restart(BOOL ask, AEAddressDesc *to) {
    static const char WHO[] = "com.apple.loginwindow";
    OSStatus e = AECreateDesc(typeApplicationBundleID, WHO, sizeof WHO - 1, to);
    return e ? e : AEDeterminePermissionToAutomateTarget(to, kCoreEventClass, kAERestart, ask);
}

// This one also counts while the Mac is asleep.
static uint64_t now_s(void) { return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) / NSEC_PER_SEC; }

static _Atomic uint32_t wanted; // goes up with every restart that someone wants, and when they no longer do

static void restart(void) {
    uint32_t mine = ++wanted;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        AEAddressDesc to = {typeNull, NULL};
        AppleEvent e = {typeNull, NULL}, reply = {typeNull, NULL};
        uint64_t from = now_s();
        // Whoever answers much later is not thinking of a restart any more, and the visitor may be gone. The next one
        // then needs no answer.
        if (!may_restart(YES, &to) && now_s() - from < 60 && wanted == mine && !AECreateAppleEvent(kCoreEventClass, kAERestart, &to, kAutoGenerateReturnID, kAnyTransactionID, &e))
            AESendMessage(&e, &reply, kAENoReply, kAEDefaultTimeout);
        AEDisposeDesc(&reply);
        AEDisposeDesc(&e);
        AEDisposeDesc(&to);
    });
}

// Asking macOS takes a moment, so whoever wants to know gets what it said a moment ago.
static BOOL is_refused(void) {
    static atomic_bool refused = true;
    static _Atomic uint64_t next;
    uint64_t now = now_s(), due = next;
    if (now >= due && atomic_compare_exchange_strong(&next, &due, now + 5))
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            AEAddressDesc to = {typeNull, NULL};
            OSStatus e = may_restart(NO, &to);
            refused = e && e != errAEEventWouldRequireUserConsent;
            AEDisposeDesc(&to);
        });
    return refused;
}

uint32_t bd_acts(void) {
    if (!bd_is_shared()) return 0;
    return (find_lock() ? BD_ACT_LOCK : 0) | (is_refused() ? 0 : BD_ACT_RESTART) | (AXIsProcessTrusted() ? BD_ACT_TYPE : 0);
}

void bd_do(uint32_t what, uint32_t on) {
    if (what == BD_ACT_RESTART && !on) wanted++;
    if (!on || !bd_is_shared()) return;
    if (what == BD_ACT_LOCK && find_lock()) find_lock()();
    if (what == BD_ACT_RESTART) restart();
}
