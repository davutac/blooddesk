// The pills at the bottom of the screen that say who came or left: how they look, how they move, and what waits
// for its turn. A new one comes in at the bottom and pushes the others up. Each is a bead of blood that wells up and spreads out to make room for the words. Its red runs
// together in the small drop before them, and one drop falls off its edge. It leaves as a bead that drips
// away. All sizes are in points, times in seconds, and y grows downwards.
#pragma once
#include "bd_ink.h"
#include <string.h>

#define BD_NOTICE_H 40.0
#define BD_NOTICE_LOW 48.0     // from the edge of what the Dock or the taskbar leaves
#define BD_NOTICE_AIR 28.0     // room for the shadow, and for going a little too far
#define BD_NOTICE_BELOW 48.0   // and for what drips
#define BD_NOTICE_TEXT_X 34.0  // from the left edge to the words
#define BD_NOTICE_PAD 18.0     // and from them to the right one
#define BD_NOTICE_SIZE 14.0
#define BD_NOTICE_NAME_MAX 260.0 // a longer name is cut short. What happened is always there in full

// The colours of the icon.
#define BD_NOTICE_BACK 0x120F18
#define BD_NOTICE_COVER 0.95
#define BD_NOTICE_EDGE 0x3D3742
#define BD_NOTICE_NAME 0xFFFFFF
#define BD_NOTICE_WORDS 0xB9B5BE
#define BD_NOTICE_RED 0xE5232B
#define BD_NOTICE_DEEP 0xA80F1C  // where it is in the shade
#define BD_NOTICE_LIGHT 0xFF6A66 // its edge
#define BD_NOTICE_DRY 0x7A5A60   // the small drop of someone who left

#define BD_NOTICE_IN 1.3       // until it has come to rest
#define BD_NOTICE_DRIP 0.42    // when a drop begins to form at its edge
#define BD_NOTICE_STAY 4.0     // with the way in
#define BD_NOTICE_BRIEF 1.8    // for the oldest, when there is no room for the next one
#define BD_NOTICE_OUT 0.42

#define BD_NOTICE_MAX 5        // at once
#define BD_NOTICE_STEP 50.0    // from one to the next
#define BD_NOTICE_ROOM 360.0   // they go up no further than this for the cards of bd_card.h, which are below them
#define BD_NOTICE_APART 0.22   // so long after one the next may come

typedef struct {
    double seen;  // all of it, from 0 to 1
    double size;  // 1: as large as it gets
    double wide;  // 0: round, 1: as wide as its words need
    double words; // how visible they are
    double low;   // how far below its place it is
    double red;   // how much of it still is blood
    double drip;  // how long ago a drop began to form. Less than 0: there is none
} BdNoticeLook;

static inline double bd_part(double t, double from, double takes) { return fmax(0, fmin(1, (t - from) / takes)); }

// From 0 to 1 and a little beyond. `takes` is about how long that looks, `bounce` how much it swings: 0 to 1.
static inline double bd_puff(double t, double takes, double bounce) {
    if (t <= 0) return 0;
    double w = 6.28318530717958648 / takes, z = 1 - bounce, s = w * sqrt(1 - z * z);
    return 1 - exp(-z * w * t) * (cos(s * t) + z * w / s * sin(s * t));
}

static inline double bd_ease_out(double x) { return 1 - pow(1 - x, 3); }
static inline double bd_ease_both(double x) { return x < 0.5 ? 4 * x * x * x : 1 - pow(2 - 2 * x, 3) / 2; }

// How it looks `age` after it came, and `gone` after it began to leave, or less than 0. `calm`: the system
// asks for less motion, so it only fades.
static inline BdNoticeLook bd_notice_look(double age, double gone, int calm) {
    BdNoticeLook l = {1, 1, 1, 1, 0, 0, -1};
    if (calm) {
        l.seen = gone < 0 ? bd_ease_out(bd_part(age, 0, 0.2)) : 1 - bd_part(gone, 0, 0.2);
        return l;
    }
    if (gone < 0) {
        double puff = bd_puff(age, 0.42, 0.3);
        l.seen = bd_part(age, 0, 0.1);
        l.size = 0.5 + 0.5 * puff;
        l.low = 20 * (1 - puff);
        l.wide = bd_puff(age - 0.12, 0.45, 0.2);
        l.words = bd_ease_out(bd_part(age, 0.28, 0.2));
        l.red = 1 - bd_ease_both(bd_part(age, 0.14, 0.34));
        l.drip = age - BD_NOTICE_DRIP;
        return l;
    }
    double fall = bd_part(gone, 0.2, 0.22);
    l.words = 1 - bd_part(gone, 0, 0.09);
    l.wide = 1 - bd_ease_both(bd_part(gone, 0.02, 0.2));
    l.red = bd_ease_both(bd_part(gone, 0.02, 0.17));
    l.size = 1 - 0.55 * bd_ease_out(bd_part(gone, 0.16, 0.2));
    l.low = 34 * fall * fall; // it falls, so it gets faster
    l.seen = 1 - bd_part(gone, 0.3, 0.12);
    return l;
}

// ---------------------------------------------------------------- the stack

// The oldest is the first one, and the first one to leave. So the others never have to come down again.
typedef struct {
    double came, left; // when. `left` 0: it stays for now
    double up, speed;  // how far above the lowest place it is
    double at;         // when that was
} BdNoticeTime;

static inline int bd_notice_may_come(int count, double newest_came, double now) { return !count || (count < BD_NOTICE_MAX && now >= newest_came + BD_NOTICE_APART); }

// When it leaves. `crowded`: another one is waiting for its room.
static inline double bd_notice_end(const BdNoticeTime *t, int crowded) { return t->came + (crowded ? BD_NOTICE_BRIEF : BD_NOTICE_STAY); }

// Its picture no longer changes.
static inline int bd_notice_rests(const BdNoticeTime *t, double now) { return !t->left && now >= t->came + BD_NOTICE_IN; }

// Moves it on, with that many `newer` ones below it, and `room` for cards below those. 0: it is gone. 1: it is where it
// belongs, and rests.
static inline int bd_notice_step(BdNoticeTime *t, double now, int newer, double room, int crowded, int calm) {
    const double most = 1 / 480.0, quick = 17, to = room + newer * BD_NOTICE_STEP;
    if (!t->left && now >= bd_notice_end(t, crowded)) t->left = now;
    // After a pause the time since then counts for nothing.
    for (double rest = fmin(now - t->at, 0.05); rest > 0; rest -= most) {
        double dt = fmin(rest, most);
        t->speed += (quick * quick * (to - t->up) - 2 * quick * t->speed) * dt;
        t->up += t->speed * dt;
    }
    t->at = now;
    if (calm || (fabs(to - t->up) < 0.1 && fabs(t->speed) < 1)) t->up = to, t->speed = 0;
    if (t->left && now >= t->left + BD_NOTICE_OUT) return 0;
    return bd_notice_rests(t, now) && t->up == to ? 1 : 2;
}

static inline BdNoticeLook bd_notice_now(const BdNoticeTime *t, double now, int calm) {
    return bd_notice_look(bd_notice_rests(t, now) || t->left ? 60 : now - t->came, t->left ? now - t->left : -1, calm);
}

// ---------------------------------------------------------------- the picture

// The words are a picture as high as the pill: how white it is says how much of a pixel they cover.
typedef struct {
    const uint32_t *bits;
    int w, h;
    int name_w;   // so much of it is the name
    double width; // of the pill, once it has room for them
    int came;
} BdNoticeText;

static inline double bd_notice_wide(const BdNoticeText *t) { return t->width + 2 * BD_NOTICE_AIR; }
static inline double bd_notice_high(void) { return BD_NOTICE_AIR + BD_NOTICE_H + BD_NOTICE_BELOW; }

// How far a place is from the drop at the lower edge, whose middle is at 0. `*seen`: how visible that is.
// First it hangs on a thread, then it falls.
static inline double bd_notice_drip(double age, double x, double y, double *seen) {
    double edge = BD_NOTICE_H / 2, hangs = 0.4, q = age / hangs;
    *seen = 1;
    if (q < 1) {
        double r = 1 + 2.4 * bd_ease_out(q), at = edge - 5 + 17 * q * q;
        return from_drop(x, y, 0, at, r, 0, edge - 5, fmax(2.6 * (1 - q), 0.2));
    }
    double t = age - hangs, at = edge + 12 + 85 * t + 60 * t * t;
    *seen = 1 - bd_part(t, 0.16, 0.18);
    return from_drop(x, y, 0, at, 3.4, 0, at - 7 + 10 * t, 0.4);
}

// Draws all of it but how visible it is. `k`: pixels in a point.
static inline void bd_notice_paint(uint32_t *bits, int w, int h, double k, const BdNoticeText *t, BdNoticeLook l) {
    double wide = BD_NOTICE_H + (t->width - BD_NOTICE_H) * l.wide, half = w / 2.0 / k, middle = BD_NOTICE_AIR + BD_NOTICE_H / 2 + l.low, low = BD_NOTICE_H / 2;
    int text_x = (int)lround((half + (BD_NOTICE_TEXT_X - wide / 2) * l.size) * k), text_y = (int)lround((middle - low) * k);
    int drips = l.drip > 0 && l.drip < 0.8;
    // A bead has a tail when it falls.
    double tail = 16 * bd_part(l.low * l.red, 2, 16) * clamp(1 - l.wide), drip_x = wide / 2 - 54;
    // Where its straight sides leave the round part, so that there is no kink.
    double lean = (low - 1) / (low + tail), side = sqrt(1 - lean * lean);
    // Between the small drop and the round right end, a row is the same all along but for the words.
    double same_from = fmax(-wide / 2 + 46, tail > 0 ? low : -wide), same_to = wide / 2 - low - 4;
    for (int j = 0; j < h; j++) {
        uint32_t row = 0;
        int has_row = 0;
        for (int i = 0; i < w; i++) {
            double x = ((i + 0.5) / k - half) / l.size;
            int same = x > same_from && x < same_to && !(drips && fabs(x - drip_x) < 16), tx = i - text_x, ty = j - text_y;
            int wordy = l.words > 0 && tx >= 0 && ty >= 0 && tx < t->w && ty < t->h && (t->bits[ty * t->w + tx] >> 8 & 255);
            if (same && has_row && !wordy) {
                bits[j * w + i] = row;
                continue;
            }
            double y = ((j + 0.5) / k - middle) / l.size, rgba[4] = {0};
            double edge = from_box(x, y, wide, BD_NOTICE_H, low), dark = clamp(1 - from_box(x, y - 4, wide, BD_NOTICE_H, low) / 20), red = l.red, shown = 1;
            if (tail > 0) edge = fmin(edge, from_drop(x, y, 0, -low * lean, low * side, 0, -low - tail, 0.8));
            if (drips && fabs(x - drip_x) < 16 && y > 0) {
                double seen, drip = bd_notice_drip(l.drip, x - drip_x, y, &seen), all = l.drip < 0.4 ? merge(edge, drip, 7) : fmin(edge, drip);
                // What hangs down is blood again. Once it is gone, so is its trace at the edge.
                int off = edge * l.size * k > 0.5;
                red = fmax(red, off ? 1 : bd_part(y, low - 3, 5) * bd_part(8 - fabs(x - drip_x), 0, 5) * bd_part(l.drip, 0, 0.15) * (1 - bd_part(l.drip, 0.36, 0.16)));
                if (off) shown = seen;
                edge = all;
            }
            edge *= l.size;
            double on = clamp(0.5 - edge * k) * shown, in = clamp(0.5 - (edge + 1) * k);
            uint32_t *to = &bits[j * w + i];
            if (on <= 0 && dark <= 0) {
                *to = 0;
                continue;
            }
            uint32_t blood = mix(BD_NOTICE_RED, BD_NOTICE_DEEP, clamp((y + 4) / 26));
            lay(rgba, 0, 0.3 * dark * dark);
            lay(rgba, mix(mix(BD_NOTICE_EDGE, BD_NOTICE_BACK, in), mix(mix(BD_NOTICE_LIGHT, blood, 0.6), blood, in), red), on * (BD_NOTICE_COVER + (1 - BD_NOTICE_COVER) * red));
            // The small drop, and the light on it, and on the whole bead before it has spread.
            double dx = x + wide / 2 - low, drop = from_drop(dx, y, 0, 1.6, 4.4, 0, -6.2, 0.5) * l.size;
            lay(rgba, t->came ? mix(BD_NOTICE_RED, BD_NOTICE_DEEP, clamp((y - 1) / 7)) : BD_NOTICE_DRY, on * (1 - l.red) * clamp(0.5 - drop * k));
            lay(rgba, 0xFFFFFF, on * (1 - l.red) * 0.55 * clamp(0.5 - from_drop(dx, y, -2.1, 1.2, 0.7, -1.2, -1.2, 0.5) * l.size * k));
            lay(rgba, 0xFFFFFF, on * l.red * 0.5 * clamp(0.5 - from_drop(dx, y, -11, -3, 1.9, -5.5, -10.5, 1.3) * l.size * k));
            if (same && !wordy) row = join(rgba), has_row = 1;
            if (wordy)
                lay(rgba, tx < t->name_w ? BD_NOTICE_NAME : BD_NOTICE_WORDS, on * l.words * (t->bits[ty * t->w + tx] >> 8 & 255) / 255);
            *to = join(rgba);
        }
    }
}

// ---------------------------------------------------------------- the line

#define BD_NEWS_MAX 16

typedef struct {
    uint32_t who, came;
    char name[256], words[64]; // UTF-8
} BdNews;

typedef struct {
    BdNews all[BD_NEWS_MAX]; // the next one first
    int count;
} BdNewsLine;

static inline void bd_news_drop(BdNewsLine *l, int i) {
    memmove(&l->all[i], &l->all[i + 1], (size_t)(--l->count - i) * sizeof *l->all);
}

// Someone who came and left again before anybody could be told is no news.
static inline void bd_news_add(BdNewsLine *l, const BdNews *n) {
    for (int i = 0; !n->came && i < l->count; i++)
        if (l->all[i].who == n->who && l->all[i].came) {
            bd_news_drop(l, i);
            return;
        }
    if (l->count == BD_NEWS_MAX) bd_news_drop(l, 0);
    l->all[l->count++] = *n;
}

static inline int bd_news_next(BdNewsLine *l, BdNews *out) {
    if (!l->count) return 0;
    *out = l->all[0];
    bd_news_drop(l, 0);
    return 1;
}

// Cuts a text that is too long between two characters.
static inline void bd_news_text(char *out, size_t room, const uint8_t *text, size_t len) {
    if (len >= room)
        for (len = room - 1; len && (text[len] & 0xC0) == 0x80;) len--;
    if (len) memcpy(out, text, len);
    out[len] = 0;
}

static inline BdNews bd_news_of(uint32_t who, uint32_t came, const uint8_t *name, size_t name_len, const uint8_t *words, size_t words_len) {
    BdNews n = {.who = who, .came = came};
    bd_news_text(n.name, sizeof n.name, name, name_len);
    bd_news_text(n.words, sizeof n.words, words, words_len);
    return n;
}
