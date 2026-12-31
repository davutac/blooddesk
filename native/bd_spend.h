// How finely the encoder of Windows itself draws each picture. It cannot be left to that: without regular key frames
// its own control only ever gets coarser, and it does not follow a bitrate that changes. So it is told a QP for every
// picture, the step between two shades: 6 more take about half the bits.
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define BD_QP_STILL 16.0  // the finest, for a picture that stands still. Below 6 the encoder writes nonsense
#define BD_QP_MOVING 20.0 // finer is not to be seen in motion, and makes the next change expensive
#define BD_QP_MOST 46.0
#define BD_LOOK_EVERY 8 // pixels, both ways, when two pictures are compared

typedef struct {
    double qp;
    double ahead;   // bytes that went out before their time
    double rate;    // bytes in a microsecond
    double area;    // pixels
    double period;  // microseconds between two pictures at best
    double changed; // how much of this picture is new, from 0 to 1
    double before;  // and of the last one
} BdSpend;

static inline double bd_within(double v, double least, double most) { return v < least ? least : v > most ? most : v; }

// For a whole new picture, of which nothing is known.
static inline double bd_qp_new(const BdSpend *s) { return bd_within(28 - 4 * log2(s->rate * s->period * 80 / s->area), 22, 40); }

static inline void bd_spend_rate(BdSpend *s, uint32_t kbps, uint32_t fps) { s->rate = (kbps ? kbps : 1) / 8000.0, s->period = 1000000.0 / (fps ? fps : 30); }

static inline void bd_spend_start(BdSpend *s, uint32_t kbps, uint32_t fps, uint32_t w, uint32_t h) {
    *s = (BdSpend){.area = (double)w * h, .changed = 1, .before = 1};
    bd_spend_rate(s, kbps, fps);
    s->qp = bd_qp_new(s);
}

// Which one the next picture gets.
static inline uint32_t bd_spend_qp(BdSpend *s, int key) {
    // Someone who types changes little. Another window is a new picture, and so is the first one of a film, even after
    // text that scrolled. What the others take is known by then.
    int is_new = key || (s->changed > 0.125 && s->changed > 2 * s->before) || (s->changed > 0.85 && s->before <= 0.85);
    double least = is_new ? bd_qp_new(s) : s->changed > 0.002 ? BD_QP_MOVING : BD_QP_STILL;
    s->qp = bd_within(s->qp, least, BD_QP_MOST);
    return (uint32_t)(s->qp + 0.5);
}

// It took that many bytes, `passed` microseconds after the one before.
static inline void bd_spend_took(BdSpend *s, uint32_t bytes, int key, uint32_t passed) {
    // A processor that has to rest makes fewer pictures, and each may have more.
    double due = s->rate * bd_within(passed, s->period, 100000);
    s->ahead = fmax(s->ahead + bytes - s->rate * fmax(passed, s->period), -2 * due);
    s->before = s->changed;
    if (key) return; // which says nothing about the next one
    double aim = fmax(due - s->ahead / 10, due / 4), off = 6 * log2(fmax(bytes, 100) / aim);
    // Quickly coarser, slowly finer, unless nothing moves.
    s->qp = bd_within(s->qp + bd_within(off * (off > 0 ? 0.7 : 0.4), s->changed > 0.002 ? -1 : -3, 6), BD_QP_STILL, BD_QP_MOST);
}

static inline uint32_t bd_looks(uint32_t w, uint32_t h) { return ((w + BD_LOOK_EVERY - 1) / BD_LOOK_EVERY) * ((h + BD_LOOK_EVERY - 1) / BD_LOOK_EVERY); }

// Compares the brightness of a picture with that of the last one, of which `last` has kept bd_looks() pixels.
static inline double bd_changed(uint8_t *last, const uint8_t *luma, uint32_t w, uint32_t h, uint32_t stride) {
    uint32_t n = 0, other = 0;
    for (uint32_t y = 0; y < h; y += BD_LOOK_EVERY)
        for (uint32_t x = 0; x < w; x += BD_LOOK_EVERY, n++) {
            uint8_t v = luma[(size_t)y * stride + x];
            int d = v - last[n];
            other += d > 6 || d < -6;
            last[n] = v;
        }
    return n ? (double)other / n : 1;
}
