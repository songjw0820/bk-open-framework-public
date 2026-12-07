/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_FACE_WIFI_STREAM_H
#define BK_FACE_WIFI_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t profiles;
    uint32_t unlocks;
    uint32_t denies;
    uint32_t nn_fps_x10;
    uint32_t psram_free_bytes;
} face_wifi_lock_info_t;

typedef void (*face_wifi_info_cb_t)(face_wifi_lock_info_t *out_info);

typedef struct {
    bool ap_started;
    bool encoder_ready;
    bool http_running;
    bool viewer_connected;
    uint32_t sta_count;
    uint32_t stream_frames;
    uint32_t stream_fps_x10;
    uint32_t last_jpeg_bytes;
    char ssid[33];
    char password[65];
    char ip[20];
} face_wifi_stream_status_t;

int face_wifi_stream_start(const char *ssid, const char *password, face_wifi_info_cb_t info_cb);

/*
 * Zero-copy 1280x720 NV12 handoff: when a viewer is ready for the next frame,
 * swaps *io_nv12_buf with the encoder's spare buffer in O(1) (no memcpy) and
 * wakes the hardware JPEG encoder. No-op (~1 cycle) when idle.
 */
void face_wifi_stream_swap_nv12(uint8_t **io_nv12_buf, uint32_t bytes);

bool face_wifi_stream_has_viewer(void);

void face_wifi_stream_get_status(face_wifi_stream_status_t *out_status);

#ifdef __cplusplus
}
#endif

#endif /* BK_FACE_WIFI_STREAM_H */
