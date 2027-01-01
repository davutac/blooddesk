// Sound on its way between two computers. The one that plays it cuts it into blocks. They reach the other
// one in bursts and by another clock, so it keeps a little in reserve, and plays a trace faster or slower
// to keep as much of that as it takes.
#pragma once
#include <stdint.h>
#include <string.h>

#define BD_BLOCK 240 // frames of 48 kHz stereo in a block: 5 ms

// ---------------------------------------------------------------- cutting

#define BD_STILL 40 // blocks of silence that still go out. A short rest is part of the music

typedef struct {
    int16_t at[BD_BLOCK * 2];
    uint32_t n, still;
    int heard, awake, echo;
} BdCutter;

enum { BD_CUT_MORE = 0, BD_CUT_BLOCK = 1, BD_CUT_END = 2 }; // END: nothing but silence from here on

static inline int bd_cut(BdCutter *c, int16_t l, int16_t r) {
    c->at[c->n++] = l, c->at[c->n++] = r;
    if (l || r) c->heard = 1;
    if (c->n < BD_BLOCK * 2) return BD_CUT_MORE;
    c->n = 0;
    c->still = c->heard ? 0 : c->still + 1;
    if (c->heard) c->awake = 1;
    c->heard = 0;
    if (!c->awake) return BD_CUT_MORE;
    if (c->still < BD_STILL) return BD_CUT_BLOCK;
    c->awake = 0;
    return BD_CUT_END;
}

// Sound from a computer visited from here is not ours to pass on: two that visit each other would hear an
// echo without end. The window that plays it may be another process than the one that listens.
void bd_echo_mark(void); // something audible from a remote computer is about to be played
int bd_echo(void);       // and may be what is heard now

// What to send for one more frame, if anything. Goes for the only thread that listens.
static inline int bd_hear(BdCutter *c, int16_t l, int16_t r) {
    int cut = bd_cut(c, l, r);
    if (cut != BD_CUT_BLOCK || !bd_echo()) {
        if (cut == BD_CUT_BLOCK) c->echo = 0;
        return cut;
    }
    cut = c->echo ? BD_CUT_MORE : BD_CUT_END;
    c->echo = 1;
    return cut;
}

// ---------------------------------------------------------------- playing

#define BD_RING 32768         // frames, two thirds of a second. A power of two, because the counters wrap
#define BD_SPARE 480          // what should be left at the worst moment: 10 ms, and more once that was not enough
#define BD_SPARE_MORE 240
#define BD_SPARE_MAX 3840
#define BD_AHEAD 1440         // on top of that before it starts, for bursts
#define BD_FAR 4800           // on top of that is too late to catch up with by playing faster
#define BD_LOOK 24000         // how long to look for the worst moment
#define BD_BRIDGE 120         // frames over which a jump is evened out
#define BD_LOST_MAX 4         // blocks to make up for ones that never came

typedef struct {
    int16_t ring[BD_RING * 2];
    // Frames, counted up forever. `end`: the other side fell silent there. `skip`: nothing before it counts.
    uint32_t in, out, end, skip;
    // Only for whoever plays.
    int playing;
    float at, faster;     // between two frames, and how much more than one to go on by
    int settling;         // back to whole frames at the next one
    uint32_t spare, least, looked, calm;
    float last[2], jump[2];
    uint32_t bridging;
    int jumped;
    uint32_t gaps, held;  // for the statistics
    uint32_t volume;      // in percent, from whoever chooses it
    float level;          // how much of it is played by now
    // Only for whoever adds to it: what unpacks, and where that left off.
    void *decoder;
    uint32_t unpacked;
} BdSound;

#define bd_sound_get(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define bd_sound_set(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)

// Adds what came, after `lost` blocks that did not. Nothing at all means that silence follows. Answers
// whether anyone will hear something of it. One thread at a time.
static inline int bd_sound_put(BdSound *s, const uint8_t *data, uint32_t frames, uint32_t lost) {
    uint32_t in = s->in, room = BD_RING - 8 - (in - bd_sound_get(&s->out));
    if (lost > BD_LOST_MAX) lost = BD_LOST_MAX;
    if (room > BD_RING || frames + lost * BD_BLOCK > room) return 0;
    int heard = 0;
    // The last block backwards goes on where it ended.
    uint32_t made = lost * BD_BLOCK, from = in;
    for (uint32_t i = 0; i < made; i++, in++) {
        uint32_t turn = i / BD_BLOCK, k = i % BD_BLOCK, back = turn % 2 ? BD_BLOCK - 1 - k : k;
        float less = 1.f - (float)i / (float)made;
        for (int c = 0; c < 2; c++) s->ring[in % BD_RING * 2 + c] = (int16_t)(s->ring[(from - 1 - back + BD_RING) % BD_RING * 2 + c] * less);
    }
    for (uint32_t i = 0; i < frames; i++, in++)
        for (int c = 0; c < 2; c++) {
            const uint8_t *p = data + i * 4 + c * 2;
            // It comes back from the silence that was made up.
            float more = made && i < BD_BRIDGE ? (float)i / BD_BRIDGE : 1.f;
            s->ring[in % BD_RING * 2 + c] = (int16_t)((int16_t)(p[0] | p[1] << 8) * more);
            heard |= p[0] | p[1];
        }
    if (!frames) bd_sound_set(&s->end, in);
    bd_sound_set(&s->in, in);
    return heard && bd_sound_get(&s->volume);
}

// The same for a block that `bd_sound_pack` made.
#define BD_PACKED_MAX 1000
#define BD_PACKED_LATE 120 // frames by which it comes later than what went in
int bd_sound_unpack(BdSound *s, const uint8_t *data, size_t len, uint32_t lost);

// Forgets what has not been played. Same thread as `bd_sound_put`.
static inline void bd_sound_drop(BdSound *s) { bd_sound_set(&s->skip, s->in); }

// How many frames wait to be played, or 0 while nothing plays. After a drop the speaker may have stopped, and never say
// so itself. Any thread.
static inline uint32_t bd_sound_held(const BdSound *s) {
    return (int32_t)(bd_sound_get(&s->skip) - bd_sound_get(&s->out)) > 0 ? 0 : bd_sound_get(&s->held);
}

static inline void bd_sound_say(BdSound *s, int16_t *to, float l, float r) {
    float v[2] = {l, r};
    if (s->jumped) {
        s->jumped = 0, s->bridging = BD_BRIDGE;
        for (int c = 0; c < 2; c++) s->jump[c] = s->last[c] - v[c];
    }
    float part = (float)s->bridging / BD_BRIDGE;
    if (s->bridging) s->bridging--;
    for (int c = 0; c < 2; c++) {
        float x = v[c] + s->jump[c] * part;
        s->last[c] = x = x > 32767.f ? 32767.f : x < -32768.f ? -32768.f : x;
        to[c] = (int16_t)(x < 0 ? x - .5f : x + .5f);
    }
}

// Between b and c, on a curve through all four.
static inline float bd_sound_between(float a, float b, float c, float d, float t) {
    return b + .5f * t * (c - a + t * (2.f * a - 5.f * b + 4.f * c - d + t * (3.f * (b - c) + d - a)));
}

// The next `n` frames to play. Never waits.
static inline void bd_sound_play(BdSound *s, int16_t *to, uint32_t n) {
    uint32_t in = bd_sound_get(&s->in), out = s->out, skip = bd_sound_get(&s->skip);
    int over = bd_sound_get(&s->end) == in;
    if (!s->spare) s->spare = BD_SPARE;
    if ((int32_t)(skip - out) > 0) {
        out = skip;
        if (s->playing) s->jumped = 1;
        s->playing = 0;
    }
    uint32_t have = in - out, start = s->spare + BD_AHEAD;
    if (have > start + BD_FAR) out = in - start, have = start, s->jumped = 1, s->at = 0, s->looked = 0, s->least = UINT32_MAX;
    if (!s->playing && have && (over || have >= start)) {
        // A speaker takes a moment to open. What came meanwhile would only make everything later.
        if (!over && have > start + BD_AHEAD) out = in - start, have = start;
        s->playing = s->jumped = 1;
        s->at = s->faster = 0, s->settling = 0, s->looked = 0, s->least = UINT32_MAX;
    }
    uint32_t i = 0;
    for (; s->playing && i < n; i++) {
        const int16_t *r = s->ring;
        // The curve needs the two frames after this one.
        if (have < (s->at || s->faster ? 3 : 1)) break;
        uint32_t a = (out + BD_RING - 1) % BD_RING * 2, b = out % BD_RING * 2, c = (out + 1) % BD_RING * 2, d = (out + 2) % BD_RING * 2;
        float l = r[b], g = r[b + 1];
        if (s->at) l = bd_sound_between(r[a], r[b], r[c], r[d], s->at), g = bd_sound_between(r[a + 1], r[b + 1], r[c + 1], r[d + 1], s->at);
        bd_sound_say(s, to + i * 2, l, g);
        float next = s->at + 1.f + s->faster;
        uint32_t step = (uint32_t)next;
        s->at = next - (float)step;
        if (s->settling && step != 1) s->at = s->faster = 0, s->settling = 0, step = step ? step : 1;
        out += step, have -= step;
    }
    if (s->playing && i < n) {
        // Ran dry. At the end of a sound that is as it should be.
        s->playing = 0, s->jumped = 1;
        if (over) out = in, have = 0;
        else {
            bd_sound_set(&s->gaps, s->gaps + 1);
            s->calm = 0;
            if (s->spare < BD_SPARE_MAX) s->spare += BD_SPARE_MORE;
        }
    }
    for (; i < n; i++) bd_sound_say(s, to + i * 2, 0, 0);
    if (s->playing) {
        if (have < s->least) s->least = have;
        s->looked += n, s->calm += n;
        if (s->looked >= BD_LOOK && !over) {
            // At most 0.4 %, which nobody hears. Close enough is left alone, at the next whole frame.
            float off = (float)((int32_t)s->least - (int32_t)s->spare), by = off / 48000.f;
            if (off < -96.f || off > 96.f) s->faster = by > .004f ? .004f : by < -.004f ? -.004f : by, s->settling = 0;
            else s->settling = s->faster != 0;
            s->looked = 0, s->least = UINT32_MAX;
        }
        // One bad moment is not held against it forever.
        if (s->calm >= 48000 * 60) {
            s->calm = 0;
            if (s->spare > BD_SPARE) s->spare -= 48;
        }
    }
    bd_sound_set(&s->held, s->playing ? have : 0);
    bd_sound_set(&s->out, out);
}

// Makes `n` frames as loud as they should be. The way to another volume is a slope: a step would crackle. Squared,
// because half of the amplitude does not sound like half.
static inline void bd_sound_level(BdSound *s, int16_t *to, uint32_t n) {
    float v = (float)bd_sound_get(&s->volume) / 100.f, from = s->level, by = (v * v - from) / (float)n;
    for (uint32_t i = 0; i < n; i++)
        for (int c = 0; c < 2; c++) {
            float x = (float)to[i * 2 + c] * (from + by * (float)(i + 1));
            to[i * 2 + c] = (int16_t)(x < 0 ? x - .5f : x + .5f);
        }
    s->level = v * v;
}

// The next `n` frames of several at once. Together they may be too loud, and are cut off there.
static inline void bd_sound_mix(BdSound *all, uint32_t count, int16_t *to, uint32_t n) {
    int16_t one[BD_BLOCK * 2];
    for (uint32_t k; n; to += k * 2, n -= k) {
        int any = 0;
        k = n < BD_BLOCK ? n : BD_BLOCK;
        for (uint32_t i = 0; i < count; i++) {
            // Nothing ever came for this one.
            if (!bd_sound_get(&all[i].in)) continue;
            bd_sound_play(&all[i], any ? one : to, k);
            bd_sound_level(&all[i], any ? one : to, k);
            for (uint32_t j = 0; any && j < k * 2; j++) {
                int32_t x = to[j] + one[j];
                to[j] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
            }
            any = 1;
        }
        if (!any) memset(to, 0, k * 4);
    }
}
