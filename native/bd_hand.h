// Whether someone at this computer has a hand on the mouse. Theirs comes before a visitor's.
#pragma once
#include <math.h>
#include <stdint.h>

#define BD_HAND_WAY 6.0       // points
#define BD_HAND_TOGETHER 1000 // ms

typedef struct {
    uint64_t used;  // when it was last used, in ms. 0: never
    uint64_t since; // when the movement below began
    double x, y;    // how far it has gone from there
    uint32_t held;  // buttons that are down
} BdHand;

// A mouse on a shaky desk moves a point to and fro. Only a movement that gets somewhere is a hand.
static inline void bd_hand_moved(BdHand *h, double dx, double dy, uint64_t now) {
    if (now - h->since > BD_HAND_TOGETHER) h->since = now, h->x = h->y = 0;
    h->x += dx, h->y += dy;
    if (fabs(h->x) + fabs(h->y) < BD_HAND_WAY) return;
    h->used = h->since = now, h->x = h->y = 0;
}

static inline void bd_hand_pressed(BdHand *h, uint32_t button, int down, uint64_t now) {
    if (button < 5) h->held = down ? h->held | 1u << button : h->held & ~(1u << button);
    h->used = now;
}

// How long ago it was used, in ms. `down`: the buttons that are down as far as the system knows, because
// letting go of one may go unnoticed, say while a prompt covers the screen.
static inline uint32_t bd_hand_idle(BdHand *h, uint32_t down, uint64_t now) {
    if (now - h->used > 100) h->held &= down;
    if (h->held) return 0;
    if (!h->used || now - h->used >= UINT32_MAX) return UINT32_MAX;
    return (uint32_t)(now - h->used);
}

void bd_hand_watch(int on); // during a visit. What programs do with the pointer does not count
