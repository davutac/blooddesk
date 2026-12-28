// Pictures drawn pixel by pixel: 0xAARRGGBB, where red, green and blue are multiplied by how much they cover
// already.
#pragma once
#include <math.h>
#include <stdint.h>

static inline double clamp(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

static inline uint32_t join(const double rgba[4]) { return (uint32_t)lround(rgba[3]) << 24 | (uint32_t)lround(rgba[0]) << 16 | (uint32_t)lround(rgba[1]) << 8 | (uint32_t)lround(rgba[2]); }

// Puts a colour on top that covers that much.
static inline void lay(double rgba[4], uint32_t color, double much) {
    for (int i = 0; i < 3; i++) rgba[i] = rgba[i] * (1 - much) + (color >> (16 - 8 * i) & 255) * much;
    rgba[3] = rgba[3] * (1 - much) + 255 * much;
}

// How far a place, counted from the middle of a box with round corners, is from its edge. Inside it is less than 0.
static inline double from_box(double x, double y, double w, double h, double r) {
    double dx = fabs(x) - w / 2 + r, dy = fabs(y) - h / 2 + r;
    return hypot(fmax(dx, 0), fmax(dy, 0)) + fmin(fmax(dx, dy), 0) - r;
}

static inline uint32_t mix(uint32_t a, uint32_t b, double much) {
    uint32_t c = 0;
    for (int i = 16; i >= 0; i -= 8) c |= (uint32_t)lround((a >> i & 255) * (1 - much) + (b >> i & 255) * much) << i;
    return c;
}

// The same as from_box, for what reaches from one place to another and is `r` and `s` thick at them.
static inline double from_drop(double x, double y, double ax, double ay, double r, double bx, double by, double s) {
    double dx = bx - ax, dy = by - ay, t = clamp(((x - ax) * dx + (y - ay) * dy) / fmax(dx * dx + dy * dy, 1e-9));
    return hypot(x - ax - dx * t, y - ay - dy * t) - (r + (s - r) * t);
}

// Two shapes that run into each other where they are closer than about `k`, as liquids do.
static inline double merge(double a, double b, double k) {
    double h = fmax(k - fabs(a - b), 0) / k;
    return fmin(a, b) - h * h * k / 4;
}
