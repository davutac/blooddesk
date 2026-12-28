// The pointer that shows where a visitor means: how it looks, and how it moves. At rest it looks up and to the
// left like any other. On its way it looks where it goes, gets a little longer, and tows the name behind it.
// All sizes are in points, angles in radians and clockwise, and y grows downwards.
#pragma once
#include <math.h>

#define BD_PI 3.14159265358979323846
#define BD_ROOT_HALF 0.70710678118654752440

#define BD_POINT_MS 5000      // how long it stays once the visitor let go of the button
#define BD_POINT_IN 0.12      // to appear and to go, in seconds
#define BD_POINT_OUT 0.2
#define BD_POINT_NEAR 10.0    // a click this close to it is a click on it
#define BD_POINT_MAX 8        // at once. No more visitors fit

#define BD_POINT_ROUND 0.8    // the corners of the arrow
#define BD_POINT_LINE 1.1     // the white line around it
#define BD_POINT_SIZE 17.0    // from the tip to its far ends
#define BD_POINT_AIR 8.0      // room for the line and the shadow
#define BD_POINT_INK 0xFFFFFF // the letters. The colours behind them are all dark enough

#define BD_NAME_SIZE 12.0
#define BD_NAME_H 21.0
#define BD_NAME_ROUND 10.5    // half the height: a pill
#define BD_NAME_PAD 9.0       // on each side
#define BD_NAME_MAX 220.0     // the longest name, without that

#define BD_NAME_X 12.0        // from the tip to the box at rest
#define BD_NAME_Y 16.0
#define BD_NAME_FAR 22.5      // and when it is straight behind

#define BD_POINT_TURN 110.0   // from about this speed on, in points per second, it looks where it goes
#define BD_POINT_BRISK 600.0  // at this one it does half of the most it can:
#define BD_POINT_LONG 0.22    // gets longer by this much
#define BD_POINT_TOW 0.3      // and the name further away by this much

// With its tip at 0, 0. It looks up and to the left.
static const double BD_ARROW[4][2] = {{0, 0}, {5.8, 16.4}, {8.9, 8.9}, {16.4, 5.8}};

typedef struct {
    double at, speed;
} BdSpring;

typedef struct {
    BdSpring x, y;     // the tip, on the screen
    BdSpring lean;     // how far it has turned around its tip
    BdSpring name;     // how far the name has gone around it
    double to_x, to_y; // where the tip will be
    double aside;      // and the name, because of the edges of the screen
    double name_w;
} BdPointer;

// `quick`: how fast it gets there. It never goes too far.
static inline void bd_spring(BdSpring *s, double to, double quick, double dt) {
    s->speed += (quick * quick * (to - s->at) - 2 * quick * s->speed) * dt;
    s->at += s->speed * dt;
}

// `right` and `below`: how much of the screen there is beyond that place. The name goes where it fits.
static inline void bd_point_aim(BdPointer *p, double x, double y, double right, double below) {
    int left = BD_NAME_X + p->name_w > right, up = BD_NAME_Y + BD_NAME_H > below;
    p->to_x = x, p->to_y = y;
    p->aside = (left && up ? 2 : left ? 1 : up ? -1 : 0) * BD_PI / 2;
}

// Puts it where it is going, without the way there.
static inline void bd_point_land(BdPointer *p) {
    p->x = (BdSpring){p->to_x, 0}, p->y = (BdSpring){p->to_y, 0};
    p->lean = (BdSpring){0}, p->name = (BdSpring){p->aside, 0};
}

// The shortest way from one direction to another.
static inline double bd_turn(double from, double to) { return remainder(to - from, 2 * BD_PI); }

// Moves it on by that much time. 0: it has arrived.
static inline int bd_point_step(BdPointer *p, double seconds) {
    const double most = 1 / 480.0;
    for (seconds = fmin(seconds, 0.1); seconds > 0; seconds -= most) {
        double dt = fmin(seconds, most);
        bd_spring(&p->x, p->to_x, 28, dt);
        bd_spring(&p->y, p->to_y, 28, dt);
        // The slower it is, the more it looks up and to the left.
        double look = atan2(p->y.speed / BD_POINT_TURN - BD_ROOT_HALF, p->x.speed / BD_POINT_TURN - BD_ROOT_HALF) + 0.75 * BD_PI;
        bd_spring(&p->lean, p->lean.at + bd_turn(p->lean.at, look), 15, dt);
        bd_spring(&p->name, p->name.at + bd_turn(p->name.at, p->lean.at + p->aside), 13, dt);
    }
    double far = hypot(p->to_x - p->x.at, p->to_y - p->y.at) + 20 * fabs(bd_turn(p->lean.at, 0)) + 50 * fabs(bd_turn(p->name.at, p->aside));
    double fast = hypot(p->x.speed, p->y.speed) + 20 * fabs(p->lean.speed) + 50 * fabs(p->name.speed);
    if (far > 0.2 || fast > 3) return 1;
    bd_point_land(p);
    return 0;
}

// How fast it is, from 0 to 1.
static inline double bd_point_haste(const BdPointer *p) {
    double fast = hypot(p->x.speed, p->y.speed);
    return fast / (fast + BD_POINT_BRISK);
}

// Where the box with the name starts, from the tip. It goes around the arrow, whichever way that looks, and
// keeps as close to it as it is at rest.
static inline void bd_point_name(const BdPointer *p, double *x, double *y) {
    double far = BD_NAME_FAR * (1 + BD_POINT_TOW * bd_point_haste(p)), at = p->name.at + BD_PI / 4, c = cos(at), s = sin(at);
    // Which part of the box is next to the arrow: from -1, its right or lower edge, to 1, the left or upper one.
    double side = sin(BD_PI / 2 * fmax(-1, fmin(1, 2 * BD_ROOT_HALF * c))), end = sin(BD_PI / 2 * fmax(-1, fmin(1, 2 * BD_ROOT_HALF * s)));
    // At rest c is BD_ROOT_HALF, and this BD_NAME_X.
    *x = far * c * pow(fabs(c), 2 * log2(BD_NAME_FAR / BD_NAME_X) - 1) + (side - 1) * p->name_w / 2;
    *y = far * s * pow(fabs(s), 2 * log2(BD_NAME_FAR / BD_NAME_Y) - 1) + (end - 1) * BD_NAME_H / 2;
}

// Where a place on the arrow at rest is now: x * m[0] + y * m[1], x * m[2] + y * m[3].
static inline void bd_point_bend(const BdPointer *p, double m[4]) {
    double fast = hypot(p->x.speed, p->y.speed), more = BD_POINT_LONG * bd_point_haste(p), s = sin(p->lean.at), c = cos(p->lean.at);
    double x = fast > 0 ? p->x.speed / fast : 1, y = fast > 0 ? p->y.speed / fast : 0;
    // Longer along the way, and half as much thinner across it.
    double xx = 1 + more * (1.5 * x * x - 0.5), yy = 1 + more * (1.5 * y * y - 0.5), xy = more * 1.5 * x * y;
    m[0] = xx * c + xy * s, m[1] = xy * c - xx * s, m[2] = xy * c + yy * s, m[3] = yy * c - xy * s;
}

// How far from the tip the arrow and the whole pointer reach at most, to every side.
static inline double bd_point_arrow(void) { return (1 + BD_POINT_LONG) * BD_POINT_SIZE + BD_POINT_AIR; }
static inline double bd_point_wide(double name_w) { return (1 + BD_POINT_TOW) * BD_NAME_FAR + name_w + BD_POINT_AIR; }
static inline double bd_point_high(void) { return (1 + BD_POINT_TOW) * BD_NAME_FAR + BD_NAME_H + BD_POINT_AIR; }

// Whether a click there is on it.
static inline int bd_point_hit(const BdPointer *p, double x, double y) {
    double nx, ny, near = BD_POINT_NEAR;
    bd_point_name(p, &nx, &ny);
    x -= p->x.at, y -= p->y.at, nx = x - nx, ny = y - ny;
    return hypot(x, y) <= BD_POINT_SIZE + near || (nx >= -near && nx <= p->name_w + near && ny >= -near && ny <= BD_NAME_H + near);
}
