// What the macOS files share.
#pragma once
#include "../bd.h"
#include <ApplicationServices/ApplicationServices.h>

// A picture as bd_ink.h has them, that starts at the top. What it holds is freed along with it.
static inline CGContextRef open_picture(double w, double h, double k) {
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    size_t wide = (size_t)ceil(w * k);
    CGContextRef c = CGBitmapContextCreate(NULL, wide, (size_t)ceil(h * k), 8, wide * 4, rgb, (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGColorSpaceRelease(rgb);
    return c;
}

@class NSWindow, NSPasteboard, NSData, NSString;

// In view_mac.m: one of BD_WINDOWS, if it is there.
NSWindow *bd_window_at(uint32_t window);

// In tab_mac.m: what bd_tab was last told about becomes this window, which is about to appear, or this window
// becomes that.
void bd_tab_unfold(NSWindow *w);
void bd_tab_fold(NSWindow *w);
// Also there: shows which place a window would get that is held `x` points from the left over its home, and answers
// which one that is. It stays until bd_tab_unhint, or until nobody holds anything any more.
int32_t bd_tab_hint(const BdHome *home, NSString *title, double x);
void bd_tab_unhint(void);

// Only an app may ask for the pointer's shape. Whether this program is one by now; asking makes it one.
int bd_be_app(void);

// In sys_mac.m: the paths of the files that hang from the pointer or were copied, each with a zero after it.
NSData *bd_file_paths(NSPasteboard *of);

// In sys_mac.m, for the program without a window: brings the one that has one to the front, or starts it.
void bd_open_window(void);

// In host_mac.m: where 65535ths of the shared display are, and that display. 0: it is only a test picture.
int bd_shared_place(uint32_t x, uint32_t y, CGPoint *at, CGRect *screen);

// In host_mac.m: this computer's screen is being shared, and not a test picture.
int bd_is_shared(void);

// In notice_mac.m: whether the desktop is on the screen, and not the lock screen or that of another user.
int bd_desktop_shows(void);

// In notice_mac.m, only for the main thread: the pills leave so much room under them.
void bd_notice_room(double points);

// In host_mac.m, for any thread: presses the left button, or lets go of it, for files that hang from it, there or where
// the pointer is (NULL). Until then no visitor can use that button. 0: it cannot be pressed now, or it was not.
int bd_carry(int on, const CGPoint *at);
