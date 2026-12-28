// The drop that shows that this computer is shared in the background: in the menu bar, or next to the clock on
// Windows. It is grey while nobody can come in, and has a green dot while someone is here, as the tabs do.
#pragma once
#include "bd.h"
#include "bd_ink.h"

#define BD_TRAY_RED 0xE5232B
#define BD_TRAY_GREY 0x929096 // seen on a light taskbar and on a dark one
#define BD_TRAY_GREEN 0x81C672
#define BD_TRAY_EVEN 24       // straight pieces in each curve

// The outline of the drop in assets/AppIcon.icon, from its tip: two points that bend each curve, and its end.
static const double bd_tray_outline[][6] = {
    {551, 300, 790, 364, 790, 568},
    {790, 729, 667, 846, 501, 846},
    {334, 846, 215, 732, 215, 572},
    {215, 381, 446, 310, 502, 120},
};
#define BD_TRAY_CURVES 4
#define BD_TRAY_POINTS (BD_TRAY_CURVES * BD_TRAY_EVEN)

static inline void bd_tray_points(double out[BD_TRAY_POINTS][2]) {
    double x = 502, y = 120;
    for (int i = 0; i < BD_TRAY_CURVES; i++) {
        const double *c = bd_tray_outline[i];
        for (int k = 0; k < BD_TRAY_EVEN; k++) {
            double t = (double)k / BD_TRAY_EVEN, u = 1 - t;
            out[i * BD_TRAY_EVEN + k][0] = u * u * u * x + 3 * u * u * t * c[0] + 3 * u * t * t * c[2] + t * t * t * c[4];
            out[i * BD_TRAY_EVEN + k][1] = u * u * u * y + 3 * u * u * t * c[1] + 3 * u * t * t * c[3] + t * t * t * c[5];
        }
        x = c[4], y = c[5];
    }
}

static inline int bd_tray_inside(const double at[BD_TRAY_POINTS][2], double x, double y) {
    int in = 0;
    for (int i = 0, j = BD_TRAY_POINTS - 1; i < BD_TRAY_POINTS; j = i++)
        if ((at[i][1] > y) != (at[j][1] > y) && x < (at[j][0] - at[i][0]) * (y - at[i][1]) / (at[j][1] - at[i][1]) + at[i][0]) in = !in;
    return in;
}

// Fills a picture of `size` by `size` pixels, as bd_ink.h has them, with a drop of that colour.
static inline void bd_tray_paint(uint32_t *bits, int size, uint32_t color, int busy) {
    double at[BD_TRAY_POINTS][2], unit = 780.0 / size; // of the outline, in a pixel
    double r = size * 0.21, mid = size - r;            // the dot, in the corner
    bd_tray_points(at);
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            int hits = 0;
            for (int i = 0; i < 64; i++) hits += bd_tray_inside(at, 502.5 + (x + (i % 8 + 0.5) / 8 - size / 2.0) * unit, 483 + (y + (i / 8 + 0.5) / 8 - size / 2.0) * unit);
            double much = hits / 64.0, rgba[4] = {0}, away = hypot(x + 0.5 - mid, y + 0.5 - mid);
            // A gap keeps the dot apart from the drop.
            if (busy) much *= clamp(away - r - size * 0.07 + 0.5);
            lay(rgba, color, much);
            if (busy) lay(rgba, BD_TRAY_GREEN, clamp(r - away + 0.5));
            bits[y * size + x] = join(rgba);
        }
    }
}
