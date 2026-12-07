/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * BK7259 Hardware Video Pipeline for CarPlay:
 *   H.264 Annex-B AU -> VPU H.264 HW Decoder (bk_h264_decode_frame) -> RGB565
 *   -> VG-Lite 2.5D GPU (90 deg CW rotate + scale) -> DPU (bk_display_flush)
 */
#ifndef BK_CARPLAY_VIDEO_HW_H
#define BK_CARPLAY_VIDEO_HW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bk_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t src_w;       /* Decoded H.264 width (16-aligned, e.g. 1280) */
    uint16_t src_h;       /* Decoded H.264 height (16-aligned, e.g. 720) */
    uint16_t dst_w;       /* Panel width (e.g. 1080) */
    uint16_t dst_h;       /* Panel height (e.g. 1920) */
    uint16_t rotate_deg;  /* 0, 90, 180, 270 (90 = CW portrait fit) */
    void *dpu_handle;     /* bk_display_ctlr_handle_t */
} bk_cp_video_hw_cfg_t;

typedef struct {
    uint32_t frames_decoded;
    uint32_t frames_rendered;
    uint32_t b_frames;          /* Decoded H.264 B-frames observed (Flexa eligibility check) */
    uint32_t decode_errors;
    uint32_t gpu_errors;
    uint32_t last_decode_ms;
    uint32_t last_gpu_ms;       /* strip path under GPU lock (blit+dma wait+final sync) */
    uint32_t last_fb_wait_ms;   /* compressed FB pool acquire wait (before GPU) */
    uint32_t last_blit_ms;      /* sum vg_lite_blit+finish across strips */
    uint32_t last_dma_ms;       /* HPDMA sem waits in strip loop + final sync */
    uint32_t last_flush_ms;     /* bk_display_flush return latency */
    bool initialized;
} bk_cp_video_hw_stats_t;

bk_err_t bk_cp_video_hw_init(const bk_cp_video_hw_cfg_t *cfg);
bk_err_t bk_cp_video_hw_decode_and_render(const uint8_t *annexb, size_t len);
bk_err_t bk_cp_video_hw_decode_and_render_with_prefix(const uint8_t *prefix,
                                                      size_t prefix_len,
                                                      const uint8_t *annexb,
                                                      size_t len);
void bk_cp_video_hw_get_stats(bk_cp_video_hw_stats_t *out);
void bk_cp_video_hw_deinit(void);

/* Runs a real-hardware VPU H.264 decode + VG-Lite 90 deg rotate/scale + DPU flush self-test. */
bk_err_t bk_cp_video_hw_run_selftest(void *dpu_handle, uint16_t dst_w, uint16_t dst_h);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_VIDEO_HW_H */
