// Pictures for windows that let what is under them shine through.
#pragma once
#include "../bd.h"
#include "../bd_ink.h"
#include <windows.h>

// In view_win.c: one of BD_WINDOWS, if it is there.
HWND bd_window_at(uint32_t window);

// In tab_win.c: shows which place a window would get that is held `x` points from the left over its home, and answers
// which one that is. It stays until bd_tab_unhint, or until nobody holds anything any more. A strip that comes up for
// it does so right behind the window `held`.
int32_t bd_tab_hint(const BdHome *home, const WCHAR *title, double x);
void bd_tab_unhint(void);
#define BD_TITLE_MAX 256

// In notice_win.c.
BOOL bd_desktop_shows(void);        // and not the lock screen, the sign-in screen or a prompt for an administrator
void bd_notice_room(double points); // how high the cards under the pills are. Any thread

typedef struct {
    HDC dc;
    HBITMAP bitmap;
    uint32_t *bits; // as in bd_ink.h
    int w, h;
} Canvas;

static inline void drop_canvas(Canvas *c) {
    if (c->dc) DeleteDC(c->dc);
    if (c->bitmap) DeleteObject(c->bitmap);
    *c = (Canvas){0};
}

// `k`: pixels in a point.
static inline BOOL open_canvas(Canvas *c, double w, double h, double k) {
    drop_canvas(c);
    c->w = (int)ceil(w * k), c->h = (int)ceil(h * k);
    BITMAPINFO about = {.bmiHeader = {.biSize = sizeof about.bmiHeader, .biWidth = c->w, .biHeight = -c->h, .biPlanes = 1, .biBitCount = 32}};
    c->dc = CreateCompatibleDC(NULL);
    c->bitmap = c->dc ? CreateDIBSection(c->dc, &about, DIB_RGB_COLORS, (void **)&c->bits, NULL, 0) : NULL;
    // Both are dropped together, so what was selected before does not matter.
    if (c->bitmap) SelectObject(c->dc, c->bitmap);
    else drop_canvas(c);
    return c->bits != NULL;
}

static inline void show_canvas(HWND w, const Canvas *c, int x, int y, double seen) {
    BLENDFUNCTION how = {.BlendOp = AC_SRC_OVER, .SourceConstantAlpha = (BYTE)lround(255 * seen), .AlphaFormat = AC_SRC_ALPHA};
    UpdateLayeredWindow(w, NULL, &(POINT){x, y}, &(SIZE){c->w, c->h}, c->dc, &(POINT){0, 0}, 0, &how, ULW_ALPHA);
}
