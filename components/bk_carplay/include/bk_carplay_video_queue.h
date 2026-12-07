/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Bounded H.264 Access Unit queue with full-AU drop and IDR resync.
 * Matches BK7259 VPU hardware decoder (bk_h264_decode_frame_zerocopy) semantics.
 */
#ifndef BK_CARPLAY_VIDEO_QUEUE_H
#define BK_CARPLAY_VIDEO_QUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Queue cap and the decode-thread pop buffer. Both come out of the coded
 * PSRAM slab on BK7259. The pop buffer is not part of the queue. */
#define BK_CP_VIDEO_QUEUE_MAX_BYTES    (2U * 1024U * 1024U)
#define BK_CP_VIDEO_POP_CAP_BYTES      (512U * 1024U)
#define BK_CP_VIDEO_STREAM_BUDGET_BYTES \
    (BK_CP_VIDEO_QUEUE_MAX_BYTES + BK_CP_VIDEO_POP_CAP_BYTES)

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *data;
    size_t len;
    uint64_t pts_us;
    bool is_idr;
} bk_cp_video_au_t;

typedef struct {
    uint32_t pushed;
    uint32_t popped;
    uint32_t dropped_overflow;
    uint32_t dropped_wait_idr;
    size_t queued_bytes;
    uint16_t queued_frames;
    bool waiting_idr;
} bk_cp_video_queue_stats_t;

typedef struct bk_cp_video_queue bk_cp_video_queue_t;

bk_cp_video_queue_t *bk_cp_video_queue_create(uint16_t max_frames, size_t max_bytes);
void bk_cp_video_queue_destroy(bk_cp_video_queue_t *q);
void bk_cp_video_queue_reset(bk_cp_video_queue_t *q, bool wait_for_idr);

/* Copies payload into queue; returns false if dropped (caller may request IDR). */
bool bk_cp_video_queue_push(bk_cp_video_queue_t *q,
                            const uint8_t *data,
                            size_t len,
                            uint64_t pts_us,
                            bool is_idr);

/* Pops oldest AU into caller-supplied buffer. Returns false if empty or cap too small. */
bool bk_cp_video_queue_pop(bk_cp_video_queue_t *q,
                           uint8_t *out_buf,
                           size_t out_cap,
                           size_t *out_len,
                           uint64_t *out_pts_us,
                           bool *out_is_idr);

/* Zero-copy pop: transfers ownership of the queued CODED-PSRAM AU buffer to caller.
 * Caller must release *out_buf with bk_cp_video_queue_free_owned(). */
bool bk_cp_video_queue_pop_owned(bk_cp_video_queue_t *q,
                                 uint8_t **out_buf,
                                 size_t *out_len,
                                 uint64_t *out_pts_us,
                                 bool *out_is_idr);
void bk_cp_video_queue_free_owned(uint8_t *buf);

void bk_cp_video_queue_get_stats(const bk_cp_video_queue_t *q, bk_cp_video_queue_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_VIDEO_QUEUE_H */
