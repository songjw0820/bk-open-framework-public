/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Wired Apple CarPlay AirPlay IPv6 RTSP Server + HID Touch Descriptor/Report
 * + BK7259 I2C Touch Probe (GPIO_0/1/6).
 * Adapted from CarPlay-Tab5 (airplay_hid_descriptor.c, hid_report.h, airplay_rtsp_server.c).
 */
#ifndef BK_CARPLAY_AIRPLAY_H
#define BK_CARPLAY_AIRPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bk_err.h"
#include "bk_carplay_display.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BK_CP_AIRPLAY_DEFAULT_PORT        7000U
#define BK_CP_HID_TOUCH_DESCRIPTOR_BYTES  109U
#define BK_CP_HID_TOUCH_REPORT_BYTES      12U

typedef struct {
    char method[16];
    char uri[96];
    uint32_t cseq;
    size_t content_length;
    size_t header_len;
    size_t total_len;
} bk_cp_rtsp_req_t;

typedef struct {
    bool running;
    uint16_t bound_port;
    uint32_t connections;
    uint32_t requests;
    char ipv6_addr[64];
} bk_cp_airplay_status_t;

typedef struct {
    bool detected;
    uint8_t i2c_addr;
    char chip_name[16];
    bool touching;
    uint16_t raw_x;
    uint16_t raw_y;
    uint16_t cp_x;
    uint16_t cp_y;
    uint8_t hid_report[BK_CP_HID_TOUCH_REPORT_BYTES];
} bk_cp_touch_probe_t;

/* Pure C11 CarPlay HID Touch Descriptor & Report + RTSP Codec (host-testable) */
bool bk_cp_hid_build_touch_descriptor(uint16_t x_max,
                                      uint16_t y_max,
                                      uint8_t *out,
                                      size_t cap,
                                      size_t *out_len);

void bk_cp_hid_build_touch_report(bool active,
                                  uint16_t x,
                                  uint16_t y,
                                  uint8_t out[BK_CP_HID_TOUCH_REPORT_BYTES]);

bool bk_cp_hid_from_panel_touch(const bk_cp_display_cfg_t *disp_cfg,
                                bool active,
                                uint16_t panel_x,
                                uint16_t panel_y,
                                uint16_t *out_cp_x,
                                uint16_t *out_cp_y,
                                uint8_t out_report[BK_CP_HID_TOUCH_REPORT_BYTES]);

/* Returns 1 if complete request parsed, 0 if incomplete, -1 if malformed. */
int bk_cp_rtsp_parse_request(const uint8_t *buf, size_t len, bk_cp_rtsp_req_t *out);

size_t bk_cp_rtsp_format_response(char *out,
                                  size_t cap,
                                  int status_code,
                                  const char *reason,
                                  uint32_t cseq,
                                  const char *content_type,
                                  size_t body_len);

/* Diagnostic single-connection RTSP server. The carplay example does not
 * start it; the session uses the full AirPlay server. One client, idle timeout. */
bk_err_t bk_cp_airplay_start(uint16_t port);
bool bk_cp_diag_rtsp_idle(uint64_t last_activity_ms, uint64_t now_ms, uint32_t limit_ms);
void bk_cp_airplay_stop(void);
void bk_cp_airplay_get_status(bk_cp_airplay_status_t *out);
bk_err_t bk_cp_touch_probe_i2c(const bk_cp_display_cfg_t *disp_cfg, bk_cp_touch_probe_t *out);

/* Poll GT911/FT/CST on I2C1 and forward HID reports while AirPlay event session is up. */
bk_err_t bk_cp_touch_service_start(const bk_cp_display_cfg_t *disp_cfg);
void bk_cp_touch_service_stop(void);
/* Inject a synthetic touch event (physical panel coordinates) over AirPlay HID. */
bk_err_t bk_cp_touch_inject(const bk_cp_display_cfg_t *disp_cfg,
                            bool active,
                            uint16_t panel_x,
                            uint16_t panel_y,
                            uint16_t *out_cp_x,
                            uint16_t *out_cp_y);

/* Full vendored AirPlay RTSP/Pairing/Screen stack bridge (BK7259 target) */
void bk_cp_airplay_set_display(void *dpu_handle, uint16_t panel_w, uint16_t panel_h);
void bk_cp_airplay_set_auth_provider(const void *auth_provider);
bool bk_cp_airplay_full_is_running(uint16_t *out_port);
/* Pre-bind RTSP listen socket before USB/TLS (avoids lwip_socket hang). */
bk_err_t bk_cp_airplay_full_prebind(void);
/* Rebind listen socket to NCM link-local (after NCM up, before TLS). */
bk_err_t bk_cp_airplay_full_prebind_ncm(void);
/* Kick RTSP bind off the iAP2 control thread (idempotent).
 * Optional ready_cb runs after NCM-LL prebind + RTSP listen are ready (before TLS). */
typedef void (*bk_cp_airplay_boot_ready_cb_t)(void *ctx);
void bk_cp_airplay_full_set_boot_ready_cb(bk_cp_airplay_boot_ready_cb_t cb, void *ctx);
/* First successful H.264 decode. The callback must use a generation saved
 * when the session started, not a fresh bk_carplay_get_status(). */
void bk_cp_airplay_set_first_frame_cb(bk_cp_airplay_boot_ready_cb_t cb, void *ctx);
void bk_cp_airplay_full_request_start(void);
/* One-shot claim for cp_ap_boot. stop is allowed only after release. */
bool bk_cp_boot_claim(uint32_t *running);
void bk_cp_boot_release(uint32_t *running);
bool bk_cp_boot_stop_allowed(uint32_t running);
bk_err_t bk_cp_airplay_full_start(char *out_dev_id, size_t dev_cap,
                                  char *out_pubkey, size_t pk_cap,
                                  char *out_srcver, size_t sv_cap,
                                  uint16_t *out_port);
/* Begin RTSP accept after 0x4301 (post-TLS). */
bk_err_t bk_cp_airplay_full_start_accept(void);
/* BK_ERR_TIMEOUT if the boot thread is still running; the server is left up. */
bk_err_t bk_cp_airplay_full_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_AIRPLAY_H */
