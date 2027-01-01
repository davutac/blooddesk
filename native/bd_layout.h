// Where the picture goes in the window, and where the pointer is in the picture.
#pragma once
#include "bd.h"
#include <stdint.h>

// Scale settings. Values of 10 and up are a percentage of the remote's own pixels.
enum { BD_FIT = 0, BD_STRETCH = 1 };

typedef struct {
    double x, y, w, h;
} BdRect;

// All sizes in window pixels. When the picture is larger than the window it pans with the pointer:
// a pointer at an edge of the window shows that edge of the picture.
static inline BdRect bd_layout(uint32_t scale, double vw, double vh, double pw, double ph, double mx, double my) {
    BdRect r = {0, 0, vw, vh};
    if (scale == BD_STRETCH || pw <= 0 || ph <= 0 || vw <= 0 || vh <= 0) return r;
    double k = scale == BD_FIT ? (vw / pw < vh / ph ? vw / pw : vh / ph) : scale / 100.0;
    r.w = pw * k;
    r.h = ph * k;
    double fx = mx < 0 ? 0 : mx > vw ? 1 : mx / vw, fy = my < 0 ? 0 : my > vh ? 1 : my / vh;
    r.x = r.w > vw ? (vw - r.w) * fx : (double)(int64_t)((vw - r.w) / 2);
    r.y = r.h > vh ? (vh - r.h) * fy : (double)(int64_t)((vh - r.h) / 2);
    return r;
}

// A window position as 65535ths of the picture. Returns 0 outside it.
static inline int bd_to_picture(BdRect r, double mx, double my, uint32_t *x, uint32_t *y) {
    double fx = r.w > 0 ? (mx - r.x) / r.w : 0, fy = r.h > 0 ? (my - r.y) / r.h : 0;
    int inside = fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1;
    fx = fx < 0 ? 0 : fx > 1 ? 1 : fx;
    fy = fy < 0 ? 0 : fy > 1 ? 1 : fy;
    *x = (uint32_t)(fx * 65535 + 0.5);
    *y = (uint32_t)(fy * 65535 + 0.5);
    return inside;
}

// Where one of several views lies once the inside of its window is so much larger than its place was made for, in points.
static inline BdRect bd_pane_in(const BdPane *p, double more_w, double more_h) {
    // The toolkit says how large a window is in sixteenths.
    if (more_w > -0.25 && more_w < 0.25) more_w = 0;
    if (more_h > -0.25 && more_h < 0.25) more_h = 0;
    if (more_h < -p->room) more_h = -p->room;
    BdRect r = {p->x + more_w * p->left, p->y + more_h * p->top, p->w + more_w * (p->right - p->left), p->h + more_h * (p->foot - p->top)};
    if (r.w < 1) r.w = 1;
    // A card that is too low for a picture says by how much. Until it has room, that waits next to the window, where nobody
    // can click into it instead of the caption.
    if (r.h < 1) r.x = -r.w - 1, r.h = 1;
    return r;
}
