// The cards that say how files are on their way, or ask whether they or a visitor may come: where on the screen they are, where
// everything in them is, how they look and how they move. They belong to the pills of bd_notice.h, which make room for
// them where both are in the middle at the bottom. While files arrive the whole card is the progress: blood runs into it from the left, behind the words. A heart
// beats in it, cells drift along, and its front sways, but nothing leaves the card. While a visitor waits to be let in, it is
// the time that is left, and runs out again. Several of them are a stack, the newest
// in front, that opens under the mouse. It grows away from the edge of the screen that it is at. All sizes are in points, times in seconds, and y grows downwards.
#pragma once
#include "bd.h"
#include "bd_notice.h"

#define BD_CARD_W 360.0
#define BD_CARD_ROUND 20.0
#define BD_CARD_PAD 16.0      // from the edges to what is inside
#define BD_CARD_TOP 14.0      // the same above and below
#define BD_CARD_TEXT_X 46.0   // from the left edge to the words
#define BD_CARD_TITLE_H 20.0
#define BD_CARD_LINE_H 18.0
#define BD_CARD_TITLE_SIZE 14.0
#define BD_CARD_LINE_SIZE 12.5 // also of what is on the buttons
#define BD_CARD_BUTTON_H 28.0
#define BD_CARD_BUTTON_PAD 13.0
#define BD_CARD_CROSS 24.0
#define BD_CARD_KNOCKS_W 408.0 // there is more on that one
#define BD_CARD_CLOCK 40.0     // how much room its time has
#define BD_CARD_ROUND_BUTTON 34.0 // the cross and the check mark of someone who wants to come in
#define BD_CARD_PERCENT 48.0  // how much room it has, and how large it is
#define BD_CARD_PERCENT_SIZE 15.0
#define BD_CARD_HIGH 108.0    // the highest one
#define BD_CARD_AIR 28.0      // room for the shadow, and for going a little too far
#define BD_CARD_BELOW 36.0
#define BD_CARD_GAP 10.0      // from one to the next in the list
#define BD_CARD_PEEK 10.0     // so much of one can be seen behind the one in front of it in the stack
#define BD_CARD_SHRINK 0.05   // and it is that much smaller
#define BD_CARD_SEEN 3        // so many of the stack can be seen
#define BD_CARD_EDGE 24.0     // from the edges of the screen
#define BD_CARD_AROUND 10.0   // so far from the open stack the mouse may be

// What it fills with, from the left edge to where it has got, and the second line of words where that is behind them.
#define BD_CARD_FULL 0x5E0B16
#define BD_CARD_FRONT 0xB01220
#define BD_CARD_ON_FULL 0xF0D9DC
#define BD_CARD_CELL 0xF0444B
#define BD_CARD_WAVE 5.0       // so far from its middle its front may be
#define BD_CARD_BEAT 1.5       // from one beat of the heart to the next
#define BD_CARD_CELLS 7
#define BD_CARD_FRAME (1 / 31.0) // while only the blood moves. Whoever looks at this screen from elsewhere gets all of it as video

#define BD_CARD_OUT 0.22
#define BD_CARD_BUTTONS 3
#define BD_CARD_LINES 5       // of the text: what it is, how it goes, and the buttons. For KNOCKS the last one is the time that is left

typedef struct {
    double x, y, w, h; // from the top left corner of the card
} BdCardBox;

// Where everything is once the card has come to rest.
typedef struct {
    double w, h;
    BdCardBox title, line, percent, buttons[BD_CARD_BUTTONS]; // the percentage, or the time that is left, ends at the right edge of its box
    int count; // of the buttons. The only one of a card that shows how it goes is a cross, and its words are for those who cannot see it
} BdCardPlan;

// Someone waits for an answer: about files, or whether they may come in.
static inline int bd_card_is_question(uint32_t what) { return what == BD_CARD_ASKS || what == BD_CARD_KNOCKS; }

// Blood flows in it all the time.
static inline int bd_card_is_alive(uint32_t what) { return what == BD_CARD_ARRIVES || what == BD_CARD_KNOCKS; }

// `wide`: how much room the words of each button take.
static inline BdCardPlan bd_card_plan(uint32_t what, const double *wide, int count) {
    BdCardPlan p = {.w = BD_CARD_W, .h = 2 * BD_CARD_TOP + BD_CARD_TITLE_H + BD_CARD_LINE_H};
    double right = BD_CARD_PAD;
    if (what == BD_CARD_ASKS) {
        double all = 2 * BD_CARD_PAD - 8;
        p.count = count < BD_CARD_BUTTONS ? count : BD_CARD_BUTTONS;
        for (int i = 0; i < p.count; i++) all += ceil(wide[i]) + 2 * BD_CARD_BUTTON_PAD + 8;
        p.w = fmax(p.w, all);
        double low = p.h;
        p.h = low + BD_CARD_BUTTON_H + BD_CARD_TOP;
        double x = p.w - BD_CARD_PAD;
        for (int i = p.count - 1; i >= 0; i--) {
            double w = ceil(wide[i]) + 2 * BD_CARD_BUTTON_PAD;
            p.buttons[i] = (BdCardBox){x - w, low, w, BD_CARD_BUTTON_H};
            x -= w + 8;
        }
    }
    if (what == BD_CARD_KNOCKS) {
        p.w = BD_CARD_KNOCKS_W, p.count = 2;
        for (int i = 0; i < 2; i++) p.buttons[i] = (BdCardBox){p.w - BD_CARD_PAD - (2 - i) * BD_CARD_ROUND_BUTTON - (1 - i) * 8, (p.h - BD_CARD_ROUND_BUTTON) / 2, BD_CARD_ROUND_BUTTON, BD_CARD_ROUND_BUTTON};
        p.percent = (BdCardBox){p.buttons[0].x - 12 - BD_CARD_CLOCK, BD_CARD_TOP, BD_CARD_CLOCK, BD_CARD_TITLE_H + BD_CARD_LINE_H};
        right = p.w - p.percent.x + 8;
    }
    if (what == BD_CARD_ARRIVES || what == BD_CARD_PAUSED) {
        p.count = 1;
        p.buttons[0] = (BdCardBox){p.w - BD_CARD_PAD - BD_CARD_CROSS, BD_CARD_TOP + (BD_CARD_TITLE_H + BD_CARD_LINE_H - BD_CARD_CROSS) / 2, BD_CARD_CROSS, BD_CARD_CROSS};
        p.percent = (BdCardBox){p.buttons[0].x - 12 - BD_CARD_PERCENT, BD_CARD_TOP, BD_CARD_PERCENT, BD_CARD_TITLE_H + BD_CARD_LINE_H};
        right = p.w - p.percent.x + 6;
    }
    p.title = (BdCardBox){BD_CARD_TEXT_X, BD_CARD_TOP, p.w - BD_CARD_TEXT_X - right, BD_CARD_TITLE_H};
    p.line = (BdCardBox){BD_CARD_TEXT_X, BD_CARD_TOP + BD_CARD_TITLE_H, p.title.w, BD_CARD_LINE_H};
    return p;
}

// Which button is at that place of the card, or -1. One that only says how it ended goes away wherever one clicks on it.
static inline int bd_card_hit(uint32_t what, const BdCardPlan *p, double x, double y) {
    if (x < 0 || y < 0 || x >= p->w || y >= p->h) return -1;
    if (!p->count) return 0;
    double more = p->count == 1 ? 8 : 0; // the cross is small
    for (int i = 0; i < p->count; i++) {
        const BdCardBox *b = &p->buttons[i];
        // Nobody comes in because of a click next to the check mark.
        if (what == BD_CARD_KNOCKS && hypot(x - b->x - b->w / 2, y - b->y - b->h / 2) > b->w / 2) continue;
        if (x >= b->x - more && y >= b->y - more && x < b->x + b->w + more && y < b->y + b->h + more) return i;
    }
    return -1;
}

// ---------------------------------------------------------------- motion

typedef struct {
    double at, speed;
} BdCardSpring;

// Moves it on without going too far. 1: it is there.
static inline int bd_card_pull(BdCardSpring *s, double to, double quick, double passed, double near) {
    const double most = 1 / 480.0;
    for (double rest = passed; rest > 0; rest -= most) {
        double dt = fmin(rest, most);
        s->speed += (quick * quick * (to - s->at) - 2 * quick * s->speed) * dt;
        s->at += s->speed * dt;
    }
    if (fabs(to - s->at) >= near || fabs(s->speed) >= 20 * near) return 0;
    *s = (BdCardSpring){to, 0};
    return 1;
}

typedef struct {
    double came, turned, left; // when, and when it became what it is now. `left` 0: it stays
    BdCardSpring up, w, h, share, over[BD_CARD_BUTTONS];
    double now;                // when that was
    double flow;               // for how long blood has been flowing in it
    double painted;            // when its picture was last right
    BdCardSpring deep;         // how many are in front of it in the stack
    BdCardSpring reach;        // as in BdCardGoal
    BdCardSpring slide[2];     // how far it still is from there, to the right and down, after all of them went somewhere else
    int hangs;                 // it is at the upper edge of the screen, so that is where it comes from
    int pinned;                // and its own upper edge stays where it is in its picture, not the lower one. It keeps that wherever it goes
    int rests;                 // nothing of it was moving, so whatever it does next starts then, and not when it was last looked at
} BdCardTime;

static inline BdCardTime bd_card_begin(const BdCardPlan *p, double now, double up, double share) { return (BdCardTime){.came = now, .turned = now, .now = now, .up = {up, 0}, .w = {p->w, 0}, .h = {p->h, 0}, .share = {share, 0}, .reach = {p->w, 0}}; }

typedef struct {
    double up, share;  // where it belongs, and how much is there, from 0 to 1
    int over, pressed; // the button under the mouse, or -1, and whether it is held down
    int calm;          // the system asks for less motion, so it only fades
    double deep, w, h; // how many are in front of it, and how large it is there. 0: as it is on its own
    double reach;      // how wide the one is that it shares its middle with. In a corner, that one is at the edge. 0: it is on its own
} BdCardGoal;

// What of its picture is not right any more.
enum { BD_CARD_SAME = 0, BD_CARD_BLOOD = 1, BD_CARD_ALL = 2 };

// Moves it on. 0: it is gone. 1: it rests. 2: it moves. `stale`: BD_CARD_ALL and so on.
static inline int bd_card_step(BdCardTime *t, uint32_t what, const BdCardPlan *p, const BdCardGoal *g, double now, int *stale) {
    // After a pause the time since then counts for nothing.
    double passed = g->calm || t->rests ? 0 : fmin(fmax(now - t->now, 0), 0.05);
    double w = g->w > 0 ? g->w : p->w, h = g->h > 0 ? g->h : p->h, reach = g->reach > 0 ? g->reach : w;
    // Whatever it was still doing ends with that, too, and it is painted once more if it looks different now.
    int jumps = g->calm && (t->w.at != w || t->h.at != h || t->deep.at != g->deep);
    if (g->calm) t->up = (BdCardSpring){g->up, 0}, t->w = (BdCardSpring){w, 0}, t->h = (BdCardSpring){h, 0}, t->share = (BdCardSpring){g->share, 0}, t->deep = (BdCardSpring){g->deep, 0}, t->reach = (BdCardSpring){reach, 0}, t->slide[0] = t->slide[1] = (BdCardSpring){0};
    BdCardSpring was = t->share;
    int still = bd_card_pull(&t->w, w, 22, passed, 0.1) & bd_card_pull(&t->h, h, 22, passed, 0.1) & bd_card_pull(&t->deep, g->deep, 17, passed, 0.002);
    for (int i = 0; i < BD_CARD_BUTTONS; i++) {
        double to = i != g->over ? 0 : g->pressed ? 1 : 0.6;
        if (g->calm) jumps |= t->over[i].at != to, t->over[i] = (BdCardSpring){to, 0};
        still &= bd_card_pull(&t->over[i], to, 40, passed, 0.02);
    }
    still &= !jumps && now >= t->turned + 0.5 && now >= t->came + 1 && !t->left;
    // What is there is there, so that never goes back. Time does nothing else.
    int full = bd_card_pull(&t->share, what == BD_CARD_KNOCKS ? g->share : fmax(g->share, t->share.at), 9, passed, 0.0005), there = bd_card_pull(&t->up, g->up, 17, passed, 0.1) & bd_card_pull(&t->reach, reach, 22, passed, 0.1);
    there &= bd_card_pull(&t->slide[0], 0, 13, passed, 0.1) & bd_card_pull(&t->slide[1], 0, 13, passed, 0.1);
    t->now = now;
    int flows = bd_card_is_alive(what) && !g->calm;
    if (flows) t->flow += passed;
    *stale = !still ? BD_CARD_ALL : t->share.at != was.at || (flows && t->share.at > 0) ? BD_CARD_BLOOD : BD_CARD_SAME;
    if (*stale == BD_CARD_BLOOD && now < t->painted + BD_CARD_FRAME) *stale = BD_CARD_SAME;
    if (*stale) t->painted = now;
    if (t->left && now >= t->left + BD_CARD_OUT) return 0;
    t->rests = still && full && there && !flows;
    return t->rests ? 1 : 2;
}

typedef struct {
    double seen, size, low; // as in BdNoticeLook
    double words;           // how visible they are, and everything else that depends on what it says
    double sign;            // how far the sign in the drop is drawn
    double full;            // how visible what it fills with is
} BdCardLook;

// What the ones in front of it do to that. Nobody could read its words there.
static inline BdCardLook bd_card_behind(BdCardLook l, double deep) {
    l.size *= 1 - BD_CARD_SHRINK * deep;
    l.words *= 1 - clamp(deep);
    l.seen *= clamp(BD_CARD_SEEN - deep);
    return l;
}

static inline BdCardLook bd_card_look(const BdCardTime *t, uint32_t what, int calm) {
    double age = t->now - t->came, turned = t->now - t->turned, gone = t->left ? t->now - t->left : -1;
    // Nothing came of it, so it runs out again. Or it has stopped flowing, and is darker for that.
    BdCardLook l = {1, 1, 0, 1, 1, what == BD_CARD_FAILED ? 1 - bd_part(turned, 0, 0.4) : what == BD_CARD_PAUSED ? 1 - 0.45 * bd_part(turned, 0, 0.4) : 1};
    if (calm) {
        l.seen = gone < 0 ? bd_ease_out(bd_part(age, 0, 0.2)) : 1 - bd_part(gone, 0, 0.2);
        return bd_card_behind(l, t->deep.at);
    }
    double puff = bd_puff(age, 0.42, 0.22), out = gone < 0 ? 0 : bd_ease_both(bd_part(gone, 0, BD_CARD_OUT));
    l.seen = bd_part(age, 0, 0.12) * (1 - out);
    l.size = (0.88 + 0.12 * puff) * (1 - 0.05 * out);
    l.low = 22 * (1 - puff) + 12 * out;
    l.words = bd_ease_out(bd_part(turned, 0.08, 0.2));
    l.sign = bd_ease_out(bd_part(turned, 0.12, 0.3));
    return bd_card_behind(l, t->deep.at);
}

// ---------------------------------------------------------------- where they are

// One of the places of BD_CARDS_TOP_LEFT and so on.
typedef struct {
    int side;   // -1: at the left edge of the screen, 0: in the middle, 1: at the right edge
    int hangs;  // at the upper edge
    double off; // how far from there the first one is
} BdCardSpot;

static inline BdCardSpot bd_card_spot(uint32_t where) {
    if (where > BD_CARDS_BOTTOM_RIGHT) where = BD_CARDS_BOTTOM;
    return (BdCardSpot){(int)(where % 3) - 1, where < BD_CARDS_BOTTOM_LEFT, where == BD_CARDS_BOTTOM ? BD_NOTICE_LOW : BD_CARD_EDGE};
}

// How much of the room they take is that of the pills.
static inline double bd_card_pushes(BdCardSpot s, double room) { return s.side || s.hangs ? 0 : room; }

// Where the middle of those is that reach that far. `room`: what the screen leaves for windows.
static inline double bd_card_middle(BdCardSpot s, const BdCardBox *room, double reach) {
    double in = BD_CARD_EDGE + reach / 2;
    return s.side < 0 ? room->x + in : s.side > 0 ? room->x + room->w - in : room->x + room->w / 2;
}

// Where one of that size is on the screen, `up` from the first one. Those behind others are smaller around their middle.
static inline BdCardBox bd_card_on_screen(BdCardSpot s, const BdCardBox *room, double up, double reach, double w, double h, double deep) {
    double less = BD_CARD_SHRINK * deep, y = s.hangs ? room->y + s.off + up : room->y + room->h - s.off - up - h;
    return (BdCardBox){bd_card_middle(s, room, reach) - w * (1 - less) / 2, y + h * less / 2, w * (1 - less), h * (1 - less)};
}

// All of them belong somewhere else from now on, and this one slides there from where it is. If it was still on its way, it goes on
// from there, as fast as it was.
static inline void bd_card_go(BdCardTime *t, BdCardSpot from, BdCardSpot to, const BdCardBox *room) {
    BdCardBox was = bd_card_on_screen(from, room, t->up.at, t->reach.at, t->w.at, t->h.at, t->deep.at), is = bd_card_on_screen(to, room, t->up.at, t->reach.at, t->w.at, t->h.at, t->deep.at);
    // Blood may be flowing in it, but its way starts now.
    if (!t->slide[0].at && !t->slide[1].at) t->rests = 1;
    t->slide[0].at += was.x - is.x, t->slide[1].at += was.y - is.y;
}

static inline int bd_card_slides(const BdCardTime *t) { return t->slide[0].at != 0 || t->slide[1].at != 0; }
static inline BdCardBox bd_card_slid(const BdCardTime *t, BdCardBox b) { return (BdCardBox){b.x + t->slide[0].at, b.y + t->slide[1].at, b.w, b.h}; }

// Whether a place on the screen is over them, or between two of them, when they go that far up and are that wide.
static inline int bd_card_near(BdCardSpot s, const BdCardBox *room, double wide, double high, double x, double y) {
    double from = s.hangs ? y - room->y - s.off : room->y + room->h - s.off - y;
    return high > 0 && fabs(x - bd_card_middle(s, room, wide)) <= wide / 2 + BD_CARD_AROUND && from >= -BD_CARD_AROUND && from <= high + BD_CARD_AROUND;
}

// How far from the first place the next one goes, after one of that height at `up`.
static inline double bd_card_above(double up, const BdCardPlan *p) { return up + p->h + BD_CARD_GAP; }

// Where each of them belongs. `open`: the mouse is over them, so they are a list. In front is the newest, but nothing is in front
// of one that asks something, as someone waits for the answer. `what` and `plans` are those of all that stay, the oldest first.
// `to` gets the places in the same order, and `order` who that is from the front to the back. Answers how much room they take.
static inline double bd_card_stack(const uint32_t *what, const BdCardPlan *const *plans, int count, int open, BdCardGoal *to, int *order) {
    double up = 0;
    int n = 0;
    for (int asks = 1; asks >= 0; asks--)
        for (int i = count - 1; i >= 0; i--)
            if (bd_card_is_question(what[i]) == asks) order[n++] = i;
    for (int i = 0; i < count; i++) {
        const BdCardPlan *p = plans[order[i]], *front = plans[order[0]];
        BdCardGoal *g = &to[order[i]];
        if (open) {
            g->up = up, g->deep = 0, g->w = g->reach = p->w, g->h = p->h;
            up = bd_card_above(up, p);
            continue;
        }
        // It is smaller around its middle, and what counts is the edge that looks out. Those that cannot be seen are right behind the last one that can.
        g->deep = fmin(i, BD_CARD_SEEN), g->w = fmin(p->w, front->w), g->h = front->h, g->reach = front->w;
        double out = BD_CARD_PEEK * fmin(i, BD_CARD_SEEN - 1);
        g->up = out + BD_CARD_SHRINK * g->deep * g->h / 2;
        up = front->h + out + BD_CARD_GAP;
    }
    return up;
}

// ---------------------------------------------------------------- the picture

// How large it is, for a card that wide.
static inline double bd_card_wide(double w) { return 2 * ceil(w / 2 + BD_CARD_AIR); }
static inline double bd_card_high(void) { return BD_CARD_AIR + BD_CARD_HIGH + BD_CARD_BELOW; }

// The words are a picture as large as the card at rest: how white it is says how much of a pixel they cover.
typedef struct {
    const uint32_t *bits;
    int w, h;
} BdCardWords;

// Where the card is in its picture. One of its edges always has the same place, so that it does not tremble when it gets lower.
static inline BdCardBox bd_card_place(const BdCardTime *t, double wide) { return (BdCardBox){wide / 2 - t->w.at / 2, t->pinned ? BD_CARD_AIR : bd_card_high() - BD_CARD_BELOW - t->h.at, t->w.at, t->h.at}; }

// And where its picture is on the screen.
static inline BdCardBox bd_card_frame(BdCardSpot s, const BdCardBox *room, const BdCardTime *t, double wide) {
    BdCardBox card = bd_card_slid(t, bd_card_on_screen(s, room, t->up.at, t->reach.at, t->w.at, t->h.at, 0)), in = bd_card_place(t, wide);
    return (BdCardBox){card.x - in.x, card.y - in.y, wide, bd_card_high()};
}

static inline double bd_card_stroke(double x, double y, const double (*at)[2], int count, double drawn) {
    double all = 0, d = 1e9;
    for (int i = 1; i < count; i++) all += hypot(at[i][0] - at[i - 1][0], at[i][1] - at[i - 1][1]);
    for (int i = 1; i < count && drawn > 0; i++) {
        double len = hypot(at[i][0] - at[i - 1][0], at[i][1] - at[i - 1][1]), part = clamp(drawn * all / len);
        d = fmin(d, from_drop(x, y, at[i - 1][0], at[i - 1][1], 0.95, at[i - 1][0] + (at[i][0] - at[i - 1][0]) * part, at[i - 1][1] + (at[i][1] - at[i - 1][1]) * part, 0.95));
        drawn -= len / all;
    }
    return d;
}

// How far it has got in a row of the card. `ahead`: the darker part that sways a little before it.
static inline double bd_card_front(double cy, double w, double share, double flow, int ahead) {
    if (share <= 0) return -1e9;
    if (share >= 1) return 1e9;
    double even = clamp(share * 14) * clamp((1 - share) * 14), t = ahead ? -flow * 0.8 + 2 : flow;
    return w * share + even * (2.4 * sin(cy * 0.10 + t * 3.1) + 1.3 * sin(cy * 0.23 - t * 4.3 + 1) + (ahead ? 1.2 : -1.2));
}

// How strong the beat of the heart is, that far along from where it comes from: a strong one, and a weak one after it.
static inline double bd_card_beat(double along, double flow) {
    double at = fmod(flow / BD_CARD_BEAT, 1) * 1.5 - 0.15, a = (along - at) / 0.09, b = (along - at + 0.2) / 0.07;
    return exp(-a * a) + 0.55 * exp(-b * b);
}

typedef struct {
    double x, y, r;
} BdCardCell;

static inline BdCardCell bd_card_cell(int i, double w, double h, double flow) {
    double u = i * 0.618034 - floor(i * 0.618034), v = i * 0.381966 + 0.2 - floor(i * 0.381966 + 0.2);
    return (BdCardCell){-10 + fmod(u * (w + 20) + flow * (26 + 22 * v), w + 20), h * (0.16 + 0.68 * v) + 2.5 * sin(flow * 1.3 + i * 2.1), 3.4 + 2.4 * u};
}

// Draws all of it but how visible it is, or only where the blood is. `k`: pixels in a point.
static inline void bd_card_paint(uint32_t *bits, int w, int h, double k, uint32_t what, const BdCardPlan *p, const BdCardWords *words, const BdCardTime *t, BdCardLook l, int stale) {
    static const double TICK[][2] = {{21.6, 38.2}, {24.1, 40.7}, {28.6, 35.4}}, CROSS_A[][2] = {{22.4, 35.6}, {27.6, 40.8}}, CROSS_B[][2] = {{27.6, 35.6}, {22.4, 40.8}}, YES[][2] = {{-5.6, 0.6}, {-1.7, 4.5}, {5.8, -4.3}};
    uint32_t tone[4096]; // the colour of the blood in each column
    if (w > (int)(sizeof tone / sizeof *tone)) return;
    BdCardBox at = bd_card_place(t, w / k);
    double middle_x = w / 2.0 / k, middle_y = at.y + at.h / 2 + (t->hangs ? -l.low : l.low), share = clamp(t->share.at), one = l.size * k;
    int left = (int)lround((middle_x - at.w / 2) * k), top = (int)lround((middle_y - at.h / 2) * k), from = 0, to = w;
    if (stale == BD_CARD_BLOOD) {
        from = left - 1, to = (int)ceil((middle_x + (share - 0.5) * at.w * l.size + BD_CARD_WAVE + 2) * k) + 1;
        if (from < 0) from = 0;
        // Where it runs out, there was more of it a moment ago.
        if (to > w || what == BD_CARD_KNOCKS) to = w;
    }
    double long_ = fmax(at.w * share, 1);
    int beats = bd_card_is_alive(what) && t->flow > 0;
    for (int i = from; i < to; i++) {
        double cx = ((i + 0.5) / k - middle_x) / l.size + at.w / 2, along = clamp(cx / long_);
        tone[i] = mix(BD_CARD_FULL, BD_CARD_FRONT, along * along * 0.55 + along * 0.45);
        if (beats) tone[i] = mix(tone[i], BD_NOTICE_RED, clamp(0.5 * bd_card_beat(along, t->flow)));
    }
    for (int j = 0; j < h; j++) {
        double y = ((j + 0.5) / k - middle_y) / l.size, cy = y + at.h / 2;
        double front = bd_card_front(cy, at.w, share, t->flow, 0), ahead = bd_card_front(cy, at.w, share, t->flow, 1);
        BdCardCell cells[BD_CARD_CELLS];
        int swims = 0;
        for (int c = 0; bd_card_is_alive(what) && c < BD_CARD_CELLS; c++) {
            BdCardCell one_ = bd_card_cell(c, at.w, at.h, t->flow);
            if (fabs(one_.y - cy) < one_.r + 1) cells[swims++] = one_;
        }
        for (int i = from; i < to; i++) {
            double x = ((i + 0.5) / k - middle_x) / l.size, cx = x + at.w / 2, rgba[4] = {0}, in = 1;
            uint32_t *out = &bits[j * w + i];
            if (fabs(x) < at.w / 2 - BD_CARD_ROUND && fabs(y) < at.h / 2 - 8) {
                // All of the shadow is under it here.
                lay(rgba, 0, 0.32);
                lay(rgba, BD_NOTICE_BACK, BD_NOTICE_COVER);
            } else {
                double edge = from_box(x, y, at.w, at.h, BD_CARD_ROUND) * l.size, dark = clamp(1 - from_box(x, y - 6, at.w, at.h, BD_CARD_ROUND) / 26), on = clamp(0.5 - edge * k);
                if (on <= 0 && dark <= 0) {
                    *out = 0;
                    continue;
                }
                lay(rgba, 0, 0.32 * dark * dark);
                in = clamp(0.5 - (edge + 1) * k);
                lay(rgba, mix(BD_NOTICE_EDGE, BD_NOTICE_BACK, in), on * BD_NOTICE_COVER);
                if (in <= 0) {
                    *out = join(rgba);
                    continue;
                }
            }
            double full = l.full * clamp(0.5 + (front - cx) * one);
            if (cx < ahead + 1 && full < 1) lay(rgba, BD_CARD_FULL, in * l.full * 0.75 * clamp(0.5 + (ahead - cx) * one));
            if (full > 0) {
                lay(rgba, tone[i], in * full);
                for (int c = 0; c < swims; c++) {
                    double dx = fabs(cx - cells[c].x), r = cells[c].r;
                    if (dx > r + 1) continue;
                    // Red cells have a dent in their middle.
                    double d = hypot(dx, cy - cells[c].y), dent = d / r;
                    lay(rgba, BD_CARD_CELL, in * full * 0.34 * clamp((r - d) * 0.8) * (0.35 + 0.65 * clamp(dent * dent * 1.6)));
                }
            }
            if (cx < 40 && cy > 18 && cy < 52) {
                // The drop. It has dried up when nothing comes of it.
                double drop = from_drop(cx, cy, 25, 37.6, 8, 25, 23.4, 0.6) * l.size;
                uint32_t blood = mix(BD_NOTICE_RED, BD_NOTICE_DEEP, clamp((cy - 32) / 15));
                lay(rgba, what == BD_CARD_FAILED ? mix(blood, BD_NOTICE_DRY, l.sign) : blood, in * clamp(0.5 - drop * k));
                if (what == BD_CARD_DONE) lay(rgba, 0xFFFFFF, in * clamp(0.5 - bd_card_stroke(cx, cy, TICK, 3, l.sign) * one));
                else if (what == BD_CARD_FAILED) lay(rgba, 0xFFFFFF, in * l.sign * clamp(0.5 - fmin(bd_card_stroke(cx, cy, CROSS_A, 2, 1), bd_card_stroke(cx, cy, CROSS_B, 2, 1)) * one));
                else if (what == BD_CARD_PAUSED) lay(rgba, 0xFFFFFF, in * l.sign * clamp(0.5 - fmin(from_drop(cx, cy, 22.9, 35.4, 1, 22.9, 40.6, 1), from_drop(cx, cy, 27.1, 35.4, 1, 27.1, 40.6, 1)) * one));
                else lay(rgba, 0xFFFFFF, in * 0.5 * clamp(0.5 - from_drop(cx, cy, 21, 37, 1.3, 22.6, 31.6, 0.8) * one));
            }
            for (int b = 0; b < p->count; b++) {
                const BdCardBox *box = &p->buttons[b];
                double bx = cx - box->x - box->w / 2, by = cy - box->y - box->h / 2;
                if (fabs(bx) > box->w / 2 + 1 || fabs(by) > box->h / 2 + 1) continue;
                double edge = from_box(bx, by, box->w, box->h, box->h / 2) * l.size, on = in * l.words * clamp(0.5 - edge * k), over = clamp(t->over[b].at);
                if (what == BD_CARD_KNOCKS && b == 1) {
                    lay(rgba, mix(0xFFFFFF, 0xFFC9CB, over), on);
                    lay(rgba, BD_NOTICE_DEEP, on * clamp(0.5 - (bd_card_stroke(bx, by, YES, 3, 1) - 0.35) * one));
                    continue;
                }
                if (what == BD_CARD_KNOCKS) {
                    lay(rgba, 0xFFFFFF, on * (0.16 + 0.18 * over));
                    lay(rgba, 0xFFFFFF, on * clamp(0.5 - fmin(from_drop(bx, by, -4.4, -4.4, 1.1, 4.4, 4.4, 1.1), from_drop(bx, by, 4.4, -4.4, 1.1, -4.4, 4.4, 1.1)) * one));
                    continue;
                }
                if (what == BD_CARD_ASKS && b == p->count - 1) lay(rgba, mix(BD_NOTICE_RED, BD_NOTICE_DEEP, over * 0.7), on);
                else if (what == BD_CARD_ASKS) lay(rgba, mix(BD_NOTICE_EDGE, mix(BD_NOTICE_BACK, BD_NOTICE_EDGE, over), clamp(0.5 - (edge + 1) * k)), on);
                else lay(rgba, 0xFFFFFF, on * (0.14 + 0.16 * over)), lay(rgba, 0xFFFFFF, on * clamp(0.5 - fmin(from_drop(bx, by, -3.6, -3.6, 0.7, 3.6, 3.6, 0.7), from_drop(bx, by, 3.6, -3.6, 0.7, -3.6, 3.6, 0.7)) * one));
            }
            int tx = i - left, ty = j - top;
            if (l.words > 0 && tx >= 0 && ty >= 0 && tx < words->w && ty < words->h) {
                uint32_t much = words->bits[ty * words->w + tx] >> 8 & 255;
                int second = much && ty >= p->line.y * k && ty < (p->line.y + p->line.h) * k && tx < (p->line.x + p->line.w) * k;
                if (much) lay(rgba, second ? mix(BD_NOTICE_WORDS, BD_CARD_ON_FULL, full) : BD_NOTICE_NAME, in * l.words * much / 255);
            }
            *out = join(rgba);
        }
    }
}

// ---------------------------------------------------------------- what it says

typedef struct {
    uint32_t parcel, what;
    double share;
    char lines[BD_CARD_LINES][256]; // UTF-8
    int count;
} BdCardNews;

static inline BdCardNews bd_card_news(uint32_t parcel, uint32_t what, uint32_t share, const uint8_t *text, size_t len) {
    BdCardNews n = {.parcel = parcel, .what = what, .share = clamp(share / 1000.0)};
    for (size_t at = 0; at < len && n.count < BD_CARD_LINES;) {
        size_t end = at;
        while (end < len && text[end] != '\n') end++;
        bd_news_text(n.lines[n.count++], sizeof n.lines[0], text + at, end - at);
        at = end + 1;
    }
    return n;
}

// What is in the box of the percentage. `text` has room for 8.
static inline void bd_card_percent(char *text, double share) {
    int n = (int)(clamp(share) * 100), i = 0;
    if (n >= 100) text[i++] = '1';
    if (n >= 10) text[i++] = (char)('0' + n / 10 % 10);
    text[i++] = (char)('0' + n % 10), text[i++] = ' ', text[i++] = '%', text[i] = 0;
}

// What a click on a button means, as BD_PARCEL_*. 0: someone wants to choose a folder.
static inline uint32_t bd_card_means(uint32_t what, int button) {
    if (what == BD_CARD_KNOCKS) return button == 1 ? BD_PARCEL_ACCEPTED : BD_PARCEL_DECLINED;
    if (what != BD_CARD_ASKS) return BD_PARCEL_CANCELLED;
    return button == 0 ? BD_PARCEL_DECLINED : button == 1 ? 0 : BD_PARCEL_ACCEPTED;
}
