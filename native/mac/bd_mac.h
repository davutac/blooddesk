// What the macOS files share.
#pragma once
#include <ApplicationServices/ApplicationServices.h>

// Only an app may ask for the pointer's shape. Whether this program is one by now; asking makes it one.
int bd_be_app(void);

// In sys_mac.m, for the program without a window: brings the one that has one to the front, or starts it.
void bd_open_window(void);

// In host_mac.m: where 65535ths of the shared display are, and that display. 0: it is only a test picture.
int bd_shared_place(uint32_t x, uint32_t y, CGPoint *at, CGRect *screen);
