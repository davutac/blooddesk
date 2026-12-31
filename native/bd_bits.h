// The few facts a decoder must know before the first frame, read from the stream's own headers.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Reads zeros past the end, so a cut-off header gives nonsense but never touches foreign memory.
typedef struct {
    const uint8_t *p;
    size_t bits, at;
} BdBits;

static inline uint32_t bd_bits(BdBits *b, int n) {
    uint32_t v = 0;
    while (n--) {
        v = v << 1 | (b->at < b->bits ? b->p[b->at / 8] >> (7 - b->at % 8) & 1u : 0u);
        b->at++;
    }
    return v;
}

// Exp-Golomb, as HEVC and H.264 count.
static inline uint32_t bd_golomb(BdBits *b) {
    int zeros = 0;
    while (zeros < 31 && b->at < b->bits && !bd_bits(b, 1)) zeros++;
    return (1u << zeros) - 1 + bd_bits(b, zeros);
}

typedef struct {
    uint32_t w, h; // the visible picture
    uint32_t profile, level, tier;
    // AV1 only: the largest picture the stream may have, and how to read the size of a frame.
    uint32_t most_w, most_h;
    uint32_t brief, w_bits, h_bits, id_bits, order_bits, tools, motion;
} BdHeader;

// Undoes the escaping in a unit from `from` on: 00 00 03 stands for 00 00. Returns how much of `raw` that fills.
static inline size_t bd_unescape(const uint8_t *unit, size_t from, size_t len, uint8_t *raw, size_t room) {
    size_t n = 0;
    for (size_t i = from, zeros = 0; i < len && n < room; i++) {
        if (zeros >= 2 && unit[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = unit[i] ? 0 : zeros + 1;
        raw[n++] = unit[i];
    }
    return n;
}

// `sps` is a whole unit with its two byte header. Returns 0 for one that makes no sense.
static inline int bd_hevc_header(const uint8_t *sps, size_t len, BdHeader *out) {
    uint8_t raw[128];
    BdBits b = {raw, bd_unescape(sps, 2, len, raw, sizeof raw) * 8, 0};
    bd_bits(&b, 4);
    uint32_t subs = bd_bits(&b, 3);
    bd_bits(&b, 1);
    bd_bits(&b, 2);
    out->tier = bd_bits(&b, 1);
    out->profile = bd_bits(&b, 5);
    b.at += 80;
    out->level = bd_bits(&b, 8);
    uint32_t has_profile = 0, has_level = 0;
    for (uint32_t i = 0; i < subs; i++) has_profile |= bd_bits(&b, 1) << i, has_level |= bd_bits(&b, 1) << i;
    if (subs) b.at += 2 * (8 - subs);
    for (uint32_t i = 0; i < subs; i++) b.at += (has_profile >> i & 1 ? 88 : 0) + (has_level >> i & 1 ? 8 : 0);
    bd_golomb(&b);
    uint32_t chroma = bd_golomb(&b);
    if (chroma == 3) bd_bits(&b, 1);
    uint32_t w = bd_golomb(&b), h = bd_golomb(&b);
    if (bd_bits(&b, 1)) {
        uint32_t ux = chroma == 1 || chroma == 2 ? 2 : 1, uy = chroma == 1 ? 2 : 1;
        uint32_t x = (bd_golomb(&b) + bd_golomb(&b)) * ux, y = (bd_golomb(&b) + bd_golomb(&b)) * uy;
        if (x >= w || y >= h) return 0;
        w -= x, h -= y;
    }
    out->w = w, out->h = h;
    return b.at <= b.bits && w >= 16 && h >= 16 && w <= 16384 && h <= 16384;
}

// The type of a unit in HEVC, or in H.264, whose header is only one byte.
enum { BD_HEVC_SPS = 33, BD_HEVC_AUD = 35, BD_H264_SPS = 7, BD_H264_PPS = 8, BD_H264_AUD = 9 };
static inline int bd_unit_type(uint8_t head, int h264) { return h264 ? head & 0x1F : head >> 1 & 0x3F; }

// `sps` is a whole unit with its one byte header. Returns 0 for one that makes no sense.
static inline int bd_h264_header(const uint8_t *sps, size_t len, BdHeader *out) {
    uint8_t raw[256];
    BdBits b = {raw, bd_unescape(sps, 1, len, raw, sizeof raw) * 8, 0};
    *out = (BdHeader){.profile = bd_bits(&b, 8)};
    bd_bits(&b, 8);
    out->level = bd_bits(&b, 8);
    bd_golomb(&b);
    uint32_t chroma = 1;
    // Baseline, Main and Extended do not say how they store colours, because there is only one way.
    if (out->profile != 66 && out->profile != 77 && out->profile != 88) {
        chroma = bd_golomb(&b);
        if (chroma > 3) return 0;
        if (chroma == 3) bd_bits(&b, 1);
        bd_golomb(&b), bd_golomb(&b);
        bd_bits(&b, 1);
        uint32_t lists = bd_bits(&b, 1) ? chroma == 3 ? 12 : 8 : 0;
        for (uint32_t i = 0; i < lists; i++) {
            if (!bd_bits(&b, 1)) continue;
            for (int32_t k = 0, last = 8, next = 8; k < (i < 6 ? 16 : 64); k++) {
                if (next) {
                    uint32_t v = bd_golomb(&b);
                    next = (last + (int32_t)(v & 1 ? (v & 511) / 2 + 1 : 256 - (v & 511) / 2)) & 255;
                }
                if (next) last = next;
            }
        }
    }
    bd_golomb(&b);
    uint32_t order = bd_golomb(&b);
    if (order == 0) bd_golomb(&b);
    else if (order == 1) {
        bd_bits(&b, 1);
        bd_golomb(&b), bd_golomb(&b);
        uint32_t n = bd_golomb(&b);
        if (n > 255) return 0;
        while (n--) bd_golomb(&b);
    }
    bd_golomb(&b);
    bd_bits(&b, 1);
    // In blocks of 16. Interlaced pictures count their lines in pairs.
    uint32_t w = bd_golomb(&b), h = bd_golomb(&b), pairs = 2 - bd_bits(&b, 1);
    if (w >= 1024 || h >= 1024) return 0;
    w = (w + 1) * 16, h = (h + 1) * 16 * pairs;
    if (pairs == 2) bd_bits(&b, 1);
    bd_bits(&b, 1);
    if (bd_bits(&b, 1)) {
        uint32_t cut[4];
        for (int i = 0; i < 4; i++)
            if ((cut[i] = bd_golomb(&b)) > 16384) return 0;
        uint32_t x = (cut[0] + cut[1]) * (chroma == 1 || chroma == 2 ? 2 : 1), y = (cut[2] + cut[3]) * (chroma == 1 ? 2 : 1) * pairs;
        if (x >= w || y >= h) return 0;
        w -= x, h -= y;
    }
    out->w = w, out->h = h;
    return b.at <= b.bits && w >= 16 && h >= 16 && w <= 16384 && h <= 16384;
}

// `body` is a sequence header without its own header and size.
static inline int bd_av1_header(const uint8_t *body, size_t len, BdHeader *out) {
    BdBits b = {body, len * 8, 0};
    *out = (BdHeader){.profile = bd_bits(&b, 3), .tools = 2, .motion = 2};
    bd_bits(&b, 1);
    out->brief = bd_bits(&b, 1);
    if (out->brief) out->level = bd_bits(&b, 5);
    else {
        if (bd_bits(&b, 1)) return 0; // timing info: no encoder we talk to sends it
        uint32_t delay = bd_bits(&b, 1), points = bd_bits(&b, 5) + 1;
        for (uint32_t i = 0; i < points; i++) {
            bd_bits(&b, 12);
            uint32_t l = bd_bits(&b, 5), t = l > 7 ? bd_bits(&b, 1) : 0;
            if (delay && bd_bits(&b, 1)) bd_bits(&b, 4);
            if (!i) out->level = l, out->tier = t;
        }
    }
    out->w_bits = bd_bits(&b, 4) + 1, out->h_bits = bd_bits(&b, 4) + 1;
    out->w = out->most_w = bd_bits(&b, (int)out->w_bits) + 1, out->h = out->most_h = bd_bits(&b, (int)out->h_bits) + 1;
    if (!out->brief && bd_bits(&b, 1)) out->id_bits = bd_bits(&b, 4) + 3, out->id_bits += bd_bits(&b, 3);
    bd_bits(&b, 3);
    if (!out->brief) {
        bd_bits(&b, 4);
        uint32_t ordered = bd_bits(&b, 1);
        if (ordered) bd_bits(&b, 2);
        if (!bd_bits(&b, 1)) out->tools = bd_bits(&b, 1);
        if (out->tools && !bd_bits(&b, 1)) out->motion = bd_bits(&b, 1);
        if (ordered) out->order_bits = bd_bits(&b, 3) + 1;
    }
    return b.at <= b.bits && out->w >= 16 && out->h >= 16 && out->w <= 16384 && out->h <= 16384;
}

// The size of a key frame. Some encoders announce a larger one in the sequence header, and say only
// here what they really use. `body` is a frame, or its header alone.
static inline void bd_av1_size(const uint8_t *body, size_t len, BdHeader *h) {
    BdBits b = {body, len * 8, 0};
    if (h->brief || bd_bits(&b, 1) || bd_bits(&b, 2)) return; // the size is as announced, or this is no key frame
    uint32_t shown = bd_bits(&b, 1);
    if (!shown) bd_bits(&b, 2);
    bd_bits(&b, 1);
    uint32_t tools = h->tools == 2 ? bd_bits(&b, 1) : h->tools;
    if (tools && h->motion == 2) bd_bits(&b, 1);
    bd_bits(&b, (int)h->id_bits);
    uint32_t own = bd_bits(&b, 1);
    bd_bits(&b, (int)h->order_bits);
    if (!shown && bd_bits(&b, 8) != 0xFF) return;
    if (!own) return;
    uint32_t w = bd_bits(&b, (int)h->w_bits) + 1, hh = bd_bits(&b, (int)h->h_bits) + 1;
    if (b.at <= b.bits && w >= 16 && hh >= 16 && w <= h->most_w && hh <= h->most_h) h->w = w, h->h = hh;
}

// Steps over one AV1 unit at `*at`. Returns its type, or -1 at the end or at something broken.
static inline int bd_av1_next(const uint8_t *data, size_t len, size_t *at, const uint8_t **body, size_t *body_len) {
    size_t i = *at;
    if (i >= len) return -1;
    int type = data[i] >> 3 & 15;
    i += 1 + (size_t)(data[i] >> 2 & 1);
    size_t size = 0;
    for (int shift = 0; i < len && shift < 35; shift += 7) {
        uint8_t v = data[i++];
        size |= (size_t)(v & 127) << shift;
        if (!(v & 128)) break;
    }
    if (i > len || size > len - i) return -1;
    *body = data + i, *body_len = size;
    *at = i + size;
    return type;
}

// Finds the next unit of a stream with start codes, from `*at` on. Returns 0 when there is none.
static inline int bd_annexb_next(const uint8_t *data, size_t len, size_t *at, const uint8_t **unit, size_t *unit_len) {
    size_t i = *at;
    while (i + 3 <= len && !(data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)) i++;
    if (i + 3 > len) return 0;
    size_t from = i + 3, end = from;
    while (end + 3 <= len && !(data[end] == 0 && data[end + 1] == 0 && data[end + 2] <= 1)) end += data[end + 2] > 1 ? 3 : 1;
    if (end + 3 > len) {
        end = len;
        while (end > from && !data[end - 1]) end--;
    }
    *unit = data + from, *unit_len = end - from;
    *at = end;
    return 1;
}
