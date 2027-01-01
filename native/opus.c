// Sound on its way between two computers, as Opus: an eighth of what it is without. native/opus is libopus itself, as a
// submodule.
#include "bd.h"
#include "bd_sound.h"
#include <opus.h>

#define RATE 48000

// Every block takes as many bytes. Sizes that follow the sound would tell whoever watches the network about it, also
// through the encryption.
#define BITS_A_SECOND 192000
#define BLOCK_BYTES (BITS_A_SECOND / 8 / (RATE / BD_BLOCK))

static OpusEncoder *start(void) {
    int error;
    // Without what only helps speech at a low rate, sound comes 2.5 ms later and not 6.5.
    OpusEncoder *e = opus_encoder_create(RATE, 2, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &error);
    if (error) return NULL;
    opus_encoder_ctl(e, OPUS_SET_BITRATE(BITS_A_SECOND));
    opus_encoder_ctl(e, OPUS_SET_VBR(0));
    // No block needs the ones before it. They may be lost, or from before someone began to listen: what is quiet would
    // be many times too loud then, for a moment.
    opus_encoder_ctl(e, OPUS_SET_PREDICTION_DISABLED(1));
    return e;
}

uint32_t bd_sound_pack(const uint8_t *pcm, size_t len, uint8_t *out, size_t out_len) {
    static OpusEncoder *e;
    if (!e && !(e = start())) return 0;
    int16_t block[BD_BLOCK * 2];
    if (len != sizeof block) {
        opus_encoder_ctl(e, OPUS_RESET_STATE);
        return 0;
    }
    memcpy(block, pcm, sizeof block);
    int n = out_len < BLOCK_BYTES ? 0 : opus_encode(e, block, BD_BLOCK, out, BLOCK_BYTES);
    return n > 0 ? (uint32_t)n : 0;
}

int bd_sound_unpack(BdSound *s, const uint8_t *data, size_t len, uint32_t lost) {
    if (!s->decoder && !(s->decoder = opus_decoder_create(RATE, 2, NULL))) return 0;
    // Another length would change what comes after it, even if nobody hears the block itself.
    if (!len || len > BD_PACKED_MAX || opus_packet_get_nb_samples(data, (opus_int32)len, RATE) != BD_BLOCK) return 0;
    uint32_t in = s->in, room = BD_RING - 8 - (in - bd_sound_get(&s->out)), late = 0;
    int16_t block[BD_BLOCK * 2];
    int heard = 0, fresh = s->skip == in || s->end == in, other = !fresh && s->unpacked != in;
    if (fresh) lost = 0;
    if (fresh || other) {
        // It can only go on from what it made itself. Here came something else, or a silence, or all was dropped. What it
        // makes is that much late, so this much of the first block was there already, or never whole.
        opus_decoder_ctl(s->decoder, OPUS_RESET_STATE);
        late = BD_PACKED_LATE;
    } else {
        // What came goes before what is made up.
        if (lost > BD_LOST_MAX) lost = BD_LOST_MAX;
        while (lost && (lost + 1) * BD_BLOCK > room) lost--;
        for (; lost; lost--)
            if (opus_decode(s->decoder, NULL, 0, block, BD_BLOCK, 0) == BD_BLOCK) heard |= bd_sound_put(s, (const uint8_t *)block, BD_BLOCK, 0);
    }
    if (opus_decode(s->decoder, data, (opus_int32)len, block, BD_BLOCK, 0) == BD_BLOCK) {
        // Opus takes out the very lowest tones, so the two are never quite the same where they meet.
        for (int c = 0; other && !lost && c < 2; c++) {
            float off = (float)(s->ring[(in - 1) % BD_RING * 2 + c] - block[(late - 1) * 2 + c]);
            for (uint32_t i = late; i < BD_BLOCK; i++) {
                float x = (float)block[i * 2 + c] + off * (float)(BD_BLOCK - i) / (float)(BD_BLOCK - late);
                block[i * 2 + c] = (int16_t)(x > 32767.f ? 32767.f : x < -32768.f ? -32768.f : x);
            }
        }
        heard |= bd_sound_put(s, (const uint8_t *)(block + late * 2), BD_BLOCK - late, lost);
    }
    s->unpacked = s->in;
    return heard;
}
