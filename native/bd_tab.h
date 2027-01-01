// The tab outside the band: how it looks, and how it moves. Flat it is the tab in front as src/face.blood draws it under the mouse.
// Lifted it has a line and a shadow around it, because anything can be under it out there. It hangs from the mouse,
// but takes a moment to get there, and to get back to its place. The same picture shows where a window would become a
// tab again, with a red line around it. All sizes are in points, times in seconds, and y
// grows downwards.
#pragma once
#include "bd_ink.h"

#define BD_TAB_H 32.0
#define BD_TAB_ROUND 9.0
#define BD_TAB_AIR 20.0   // room for the shadow
#define BD_TAB_MIN 140.0  // out there is room for the name, however narrow it was
#define BD_TAB_ICON 16.0
#define BD_TAB_ICON_X 11.0
#define BD_TAB_TEXT_X 33.0
#define BD_TAB_TEXT_END 30.0 // from the end of the name to the right edge
#define BD_TAB_CROSS 14.0    // and from the middle of the cross
#define BD_TAB_BARE_END 11.0 // from the end of the name where there is no cross
#define BD_TAB_SIZE 13.0
#define BD_TAB_TIME_SIZE 12.0
#define BD_TAB_TIME_GAP 6.0  // between the name and the time
#define BD_TAB_LINE 1.3      // how thick the icon and the cross are

#define BD_TAB_BACK 0x252021
#define BD_TAB_EDGE 0x3E3738
#define BD_TAB_INK 0xEAE5E4
#define BD_TAB_QUIET 0x867E7D
#define BD_TAB_LIVE 0x81C672
#define BD_TAB_TIME 0xE5232B

// The strip for terminals, as src/face.blood draws it: a line, and something to pull it by.
#define BD_STRIP_BACK 0x161213
#define BD_STRIP_EDGE 0x2F292A
#define BD_STRIP_BAR 0x867E7D

#define BD_TAB_LATE 0.5   // from when the button came up until nobody can have missed it
#define BD_TAB_CATCH 0.28 // to catch up with where it belongs,
#define BD_TAB_BOUNCE 0.15 // and how much it swings there: 0 to 1
#define BD_TAB_LIFT 0.14  // to rise, or to lie flat again
#define BD_TAB_OUT 0.2    // to make way for the real one

// The name is a picture as high as the tab: how white it is says how much of a pixel it covers. For how long the
// visit has been connected is at its right end.
typedef struct {
    double wide;
    double lift; // 0: flat, 1: above everything
    int live;
    int shell;   // it is a terminal, and not a visit
    int hint;    // it only shows a place, so there is nothing to close
    int minutes; // -1: it is not connected
    const uint32_t *name;
    int name_w, name_h;
    int time_x; // the column in there from which on it is the time
} BdTab;

static inline double bd_tab_wide(double band) { return fmax(band, BD_TAB_MIN); }

// The room for the name and the time.
static inline double bd_tab_room(const BdTab *t) { return fmax(1, t->wide - BD_TAB_TEXT_X - (t->hint ? BD_TAB_BARE_END : BD_TAB_TEXT_END)); }

// Which place among so many tabs is `x` points from the left, or the one behind them.
static inline int32_t bd_tab_place(double x, double first, double step, uint32_t tabs) { return step > 0 ? (int32_t)fmax(0, fmin(floor((x - first) / step), tabs)) : 0; }

// How far a place on the grid of 16 is from the lines of the icon: a screen on its foot.
static inline double bd_tab_screen(double x, double y) {
    const double half = BD_TAB_LINE / 2;
    double frame = fabs(from_box(x - 8, y - 7, 12.6, 8.6, 2)) - half;
    return fmin(frame, fmin(from_drop(x, y, 8, 11.4, half, 8, 13.7, half), from_drop(x, y, 5.4, 13.7, half, 10.6, 13.7, half)));
}

// The same for a terminal: a sign to type at, in a frame. `Prompt` in src/face.blood is the same one.
static inline double bd_tab_prompt(double x, double y) {
    const double half = BD_TAB_LINE / 2;
    double frame = fabs(from_box(x - 8, y - 8, 12.6, 11.2, 1.8)) - half;
    double sign = fmin(from_drop(x, y, 4.6, 5.8, half, 6.9, 8, half), from_drop(x, y, 6.9, 8, half, 4.6, 10.2, half));
    return fmin(frame, fmin(sign, from_drop(x, y, 8.4, 10.4, half, 11.4, 10.4, half)));
}

// `k`: pixels in a point. The picture has the air around the tab in it.
static inline void bd_tab_paint(uint32_t *bits, int w, int h, double k, const BdTab *t) {
    const double middle = BD_TAB_H / 2, half = BD_TAB_LINE / 2;
    int name_x = (int)lround((BD_TAB_AIR + BD_TAB_TEXT_X) * k), name_y = (int)lround(BD_TAB_AIR * k);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            double x = (i + 0.5) / k - BD_TAB_AIR, y = (j + 0.5) / k - BD_TAB_AIR, rgba[4] = {0};
            double edge = from_box(x - t->wide / 2, y - middle, t->wide, BD_TAB_H, BD_TAB_ROUND), on = clamp(0.5 - edge * k);
            double dark = clamp(1 - from_box(x - t->wide / 2, y - middle - 4 * t->lift, t->wide, BD_TAB_H, BD_TAB_ROUND) / (BD_TAB_AIR - 4));
            lay(rgba, 0, 0.4 * dark * dark * t->lift);
            lay(rgba, mix(t->hint ? BD_TAB_TIME : BD_TAB_EDGE, BD_TAB_BACK, fmax(1 - t->lift, clamp(0.5 - (edge + 1) * k))), on);
            double ix = x - BD_TAB_ICON_X, iy = y - (BD_TAB_H - BD_TAB_ICON) / 2;
            if (ix > -1 && ix < BD_TAB_ICON + 1) {
                lay(rgba, BD_TAB_INK, clamp(0.5 - (t->shell ? bd_tab_prompt(ix, iy) : bd_tab_screen(ix, iy)) * k));
                if (t->live) {
                    lay(rgba, BD_TAB_BACK, clamp(0.5 - (hypot(ix - 11.75, iy - 4.25) - 4.25) * k));
                    lay(rgba, BD_TAB_LIVE, clamp(0.5 - (hypot(ix - 12, iy - 4) - 3) * k));
                }
            }
            double cx = x - t->wide + BD_TAB_CROSS, cy = y - middle;
            if (!t->hint && fabs(cx) < 6 && fabs(cy) < 6) lay(rgba, BD_TAB_QUIET, clamp(0.5 - fmin(from_drop(cx, cy, -3.5, -3.5, half, 3.5, 3.5, half), from_drop(cx, cy, 3.5, -3.5, half, -3.5, 3.5, half)) * k));
            int nx = i - name_x, ny = j - name_y;
            if (t->name && nx >= 0 && ny >= 0 && nx < t->name_w && ny < t->name_h) lay(rgba, nx < t->time_x ? BD_TAB_INK : BD_TAB_TIME, (t->name[ny * t->name_w + nx] >> 8 & 255) / 255.0);
            bits[j * w + i] = join(rgba);
        }
}

// A strip with nothing on it.
static inline void bd_strip_paint(uint32_t *bits, int w, int h, double k) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            double x = (i + 0.5) / k, y = (j + 0.5) / k, rgba[4] = {0};
            lay(rgba, y < 1 ? BD_STRIP_EDGE : BD_STRIP_BACK, 1);
            lay(rgba, BD_STRIP_BAR, clamp(0.5 - from_box(x - w / k / 2, y - 5.5, 32, 3, 1.5) * k));
            bits[j * w + i] = join(rgba);
        }
}

// ---------------------------------------------------------------- how it moves

typedef struct {
    double x, y, vx, vy; // how far it is from where it belongs, and how fast that changes
    double lift, seen;   // both from 0 to 1
    double at;           // when that was
} BdTabMove;

// It belongs somewhere else from now on, and is that far from there. Its speed stays, so that it turns in a curve.
static inline void bd_tab_turn(BdTabMove *m, double x, double y) { m->x = x, m->y = y; }

static inline double bd_tab_toward(double from, double to, double most) { return from + fmax(-most, fmin(most, to - from)); }

// How visible it is. On its way it is all there at first, so that the eye can follow it.
static inline double bd_tab_seen(const BdTabMove *m) { return fmin(1, 1.5 * m->seen); }

// Moves it on. `up`: it is lifted. `goes`: it fades away. `calm`: the system asks for less motion, so it only fades.
static inline void bd_tab_step(BdTabMove *m, double now, int up, int goes, int calm) {
    const double most = 1 / 480.0, w = 6.28318530717958648 / BD_TAB_CATCH, z = 1 - BD_TAB_BOUNCE;
    // After a pause the time since then counts for nothing.
    double gone = fmax(0, fmin(now - m->at, 0.05));
    for (double rest = gone; rest > 0; rest -= most) {
        double dt = fmin(rest, most);
        m->vx -= (w * w * m->x + 2 * z * w * m->vx) * dt;
        m->vy -= (w * w * m->y + 2 * z * w * m->vy) * dt;
        m->x += m->vx * dt, m->y += m->vy * dt;
    }
    m->lift = calm ? up : bd_tab_toward(m->lift, up, gone / BD_TAB_LIFT);
    m->seen = goes ? bd_tab_toward(m->seen, 0, gone / BD_TAB_OUT) : 1;
    m->at = now;
    if (calm || (hypot(m->x, m->y) < 0.1 && hypot(m->vx, m->vy) < 1)) m->x = m->y = m->vx = m->vy = 0;
}

// The same for one that shows a place. That one is always lifted, and comes as softly as it goes.
static inline void bd_tab_step_hint(BdTabMove *m, double now, int goes, int calm) {
    double seen = bd_tab_toward(m->seen, !goes, fmax(0, now - m->at) / BD_TAB_LIFT);
    bd_tab_step(m, now, 1, goes, calm);
    m->seen = seen;
}
