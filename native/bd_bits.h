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

// Exp-Golomb, as HEVC counts.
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

// `sps` is a whole unit with its two byte header. Returns 0 for one that makes no sense.
static inline int bd_hevc_header(const uint8_t *sps, size_t len, BdHeader *out) {
    uint8_t raw[128];
    size_t n = 0;
    // Undo the escaping: 00 00 03 stands for 00 00.
    for (size_t i = 2, zeros = 0; i < len && n < sizeof raw; i++) {
        if (zeros >= 2 && sps[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = sps[i] ? 0 : zeros + 1;
        raw[n++] = sps[i];
    }
    BdBits b = {raw, n * 8, 0};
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
