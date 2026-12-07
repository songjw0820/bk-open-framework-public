/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 16-bit LPCM jitter ring buffer and navigation/music ducking mixer.
 */
#ifndef BK_CARPLAY_PCM_H
#define BK_CARPLAY_PCM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *buf;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t used;
    uint32_t underruns;
    uint32_t overflows;
} bk_cp_pcm_ring_t;

bool bk_cp_pcm_ring_init(bk_cp_pcm_ring_t *ring, uint8_t *storage, size_t capacity);
void bk_cp_pcm_ring_reset(bk_cp_pcm_ring_t *ring);
size_t bk_cp_pcm_ring_write(bk_cp_pcm_ring_t *ring, const uint8_t *src, size_t len);
/* Reads len bytes; pads remainder with zero (silence) on underrun. Returns real bytes read. */
size_t bk_cp_pcm_ring_read_or_silence(bk_cp_pcm_ring_t *ring, uint8_t *dst, size_t len);
size_t bk_cp_pcm_ring_available(const bk_cp_pcm_ring_t *ring);

/*
 * Mixes 16-bit signed LPCM music + navigation prompt with saturating clamp.
 * music_gain_q8: 256 = 1.0x, 64 = 0.25x (ducked during navigation/Siri).
 */
void bk_cp_pcm_mix_s16(int16_t *out,
                       const int16_t *music,
                       const int16_t *nav,
                       size_t sample_count,
                       uint16_t music_gain_q8);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_PCM_H */
