/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * CarPlay display geometry, PSRAM budget, and touch-to-CarPlay mapper.
 * Supports 1080x1920 portrait MIPI-DSI panel (hx8399c) rotated 90 deg for
 * 1280x720 landscape CarPlay stream via BK7259 VPU H.264 decode + VG-Lite GPU
 * 90 deg rotate/scale -> DPU MIPI-DSI output (BK7259 DPU has no HW rotate/scale).
 */
#ifndef BK_CARPLAY_DISPLAY_H
#define BK_CARPLAY_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BK_CP_ROTATE_0 = 0,
    BK_CP_ROTATE_90_CW = 90,
    BK_CP_ROTATE_180 = 180,
    BK_CP_ROTATE_270_CW = 270,
} bk_cp_rotation_t;

typedef struct {
    uint16_t panel_w;       /* Physical panel width, e.g. 1080 */
    uint16_t panel_h;       /* Physical panel height, e.g. 1920 */
    uint16_t stream_w;      /* Negotiated CarPlay H.264 width, e.g. 1280 */
    uint16_t stream_h;      /* Negotiated CarPlay H.264 height, e.g. 720 */
    uint8_t target_fps;     /* Negotiated FPS, e.g. 30 (panel max 36 fps) */
    bk_cp_rotation_t rotation;
} bk_cp_display_cfg_t;

typedef struct {
    /* Active content rectangle in logical (post-rotation) coordinates */
    uint16_t logical_w;
    uint16_t logical_h;
    uint16_t offset_x;
    uint16_t offset_y;
    uint16_t content_w;
    uint16_t content_h;
} bk_cp_viewport_t;

typedef struct {
    size_t display_fb_bytes;      /* Single compressed ARGB8888 DEC_HV FB (16px-aligned W) */
    size_t display_total_bytes;   /* fb_count x display_fb_bytes (video_hw pool uses 3) */
    size_t vpu_dpb_bytes;         /* Estimated H.264 NV12 reference pool (4 frames) */
    size_t stream_queue_bytes;    /* Bounded H.264 bitstream queue */
    size_t total_estimated_bytes; /* Sum of above */
    bool fits_16mb_psram;         /* True if <= 14.5 MiB headroom */
} bk_cp_psram_budget_t;

typedef struct {
    bool active;
    uint16_t x;
    uint16_t y;
} bk_cp_touch_point_t;

bool bk_cp_display_compute_viewport(const bk_cp_display_cfg_t *cfg, bk_cp_viewport_t *out);
void bk_cp_display_estimate_psram(const bk_cp_display_cfg_t *cfg,
                                  uint8_t fb_count,
                                  size_t queue_budget_bytes,
                                  bk_cp_psram_budget_t *out);

/*
 * Map raw panel touch coordinates (panel_x in [0, panel_w), panel_y in [0, panel_h))
 * into CarPlay logical stream coordinates ([0, stream_w), [0, stream_h)).
 *
 * - On new press (pressed=true, was_active=false) inside letterbox black bars:
 *   returns false (ignored).
 * - During active drag (was_active=true): clamps to [0, stream_w-1] x [0, stream_h-1]
 *   and always delivers release events when pressed=false.
 */
bool bk_cp_display_map_touch(const bk_cp_display_cfg_t *cfg,
                             uint16_t panel_x,
                             uint16_t panel_y,
                             bool pressed,
                             bool *in_out_dragging,
                             bk_cp_touch_point_t *out_point);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_DISPLAY_H */
