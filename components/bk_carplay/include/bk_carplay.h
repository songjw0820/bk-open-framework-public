/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BK_CARPLAY_H
#define BK_CARPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bk_err.h"
#include "bk_carplay_display.h"
#include "bk_carplay_ncm.h"
#include "bk_carplay_pcm.h"
#include "bk_carplay_video_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BK_CARPLAY_APPLE_VID 0x05ACU

typedef enum {
    BK_CP_STATE_DETACHED = 0,
    BK_CP_STATE_ENUMERATED,
    BK_CP_STATE_USBMUX,
    BK_CP_STATE_TRUST_PENDING,
    BK_CP_STATE_LOCKDOWN,
    BK_CP_STATE_IAP2_AUTH,
    BK_CP_STATE_NCM_READY,
    BK_CP_STATE_SESSION,
    BK_CP_STATE_STREAMING,
    BK_CP_STATE_FAULT,
} bk_cp_state_t;

typedef enum {
    BK_CP_AUTH_MISSING = 0,
    BK_CP_AUTH_READY,
    BK_CP_AUTH_REJECTED,
    BK_CP_AUTH_ACCEPTED,
} bk_cp_auth_status_t;

/*
 * iAP2 / CarPlay authentication provider interface.
 * The software auth backend ships a built-in MFi certificate and P-256
 * private key in bk_carplay_auth_sw_data.h (k_mfi_identity_pk8,
 * k_mfi_certificate_p7b, and k_mfi_certificate_der). bk_carplay_auth_sw.c
 * loads k_mfi_identity_pk8 and returns k_mfi_certificate_p7b through
 * bk_carplay_auth_sw_get() when CONFIG_USBH_APPLE_CARPLAY is enabled.
 * Integrators can supply their own bk_cp_auth_provider_t via
 * bk_carplay_set_auth_provider(), bk_carplay_lockdown_set_iap2_cfg(), and
 * bk_cp_airplay_set_auth_provider().
 */
typedef struct {
    const char *name;
    void *ctx;
    bk_cp_auth_status_t (*get_status)(void *ctx);
    bk_err_t (*get_certificate)(void *ctx, uint8_t *out, size_t capacity, size_t *out_len);
    bk_err_t (*sign_challenge)(void *ctx,
                               const uint8_t *challenge,
                               size_t challenge_len,
                               uint8_t *sig_out,
                               size_t sig_capacity,
                               size_t *sig_len);
} bk_cp_auth_provider_t;

typedef void (*bk_cp_state_cb_t)(bk_cp_state_t prev,
                                 bk_cp_state_t next,
                                 uint32_t generation,
                                 void *user_ctx);

typedef struct {
    bk_cp_display_cfg_t display;
    uint32_t usb_vbus_gpio;
    uint8_t max_mode_switch_retries;
    bk_cp_state_cb_t on_state_change;
    void *user_ctx;
} bk_cp_config_t;

typedef struct {
    bk_cp_state_t state;
    bk_cp_auth_status_t auth_status;
    uint32_t generation;
    uint32_t attach_count;
    uint32_t detach_count;
    uint32_t mode_switch_attempts;
    uint32_t stale_events_ignored;
    bk_cp_usb_endpoints_t usb_eps;
    bool usb_eps_valid;
} bk_cp_status_t;

typedef struct bk_carplay_ctx bk_carplay_t;

void bk_carplay_config_default_hx8399c(bk_cp_config_t *cfg);
bk_err_t bk_carplay_create(const bk_cp_config_t *cfg, bk_carplay_t **out_handle);
void bk_carplay_destroy(bk_carplay_t *cp);

bk_err_t bk_carplay_set_auth_provider(bk_carplay_t *cp, const bk_cp_auth_provider_t *provider);
bk_cp_auth_status_t bk_carplay_get_auth_status(const bk_carplay_t *cp);

/* USB lifecycle & protocol progression hooks */
bk_err_t bk_carplay_on_usb_attach(bk_carplay_t *cp,
                                  uint16_t vid,
                                  uint16_t pid,
                                  const uint8_t *raw_config_desc,
                                  size_t raw_config_len,
                                  uint32_t *out_generation);
bk_err_t bk_carplay_on_usb_detach(bk_carplay_t *cp);
bk_err_t bk_carplay_advance_state(bk_carplay_t *cp,
                                  uint32_t generation,
                                  bk_cp_state_t target_state);
bk_err_t bk_carplay_report_auth_result(bk_carplay_t *cp,
                                       uint32_t generation,
                                       bool accepted);
bk_err_t bk_carplay_report_fault(bk_carplay_t *cp, uint32_t generation);

bk_err_t bk_carplay_get_status(const bk_carplay_t *cp, bk_cp_status_t *out_status);
const char *bk_carplay_state_name(bk_cp_state_t state);
const char *bk_carplay_auth_status_name(bk_cp_auth_status_t status);

/* Target USB host hook bridge (compiled on BK7259 when CONFIG_USBH_APPLE_CARPLAY=y) */
typedef void (*bk_cp_usb_attach_cb_t)(uint16_t vid,
                                      uint16_t pid,
                                      const uint8_t *raw_config_desc,
                                      size_t raw_config_len,
                                      void *ctx);
void bk_carplay_usb_set_attach_cb(bk_cp_usb_attach_cb_t cb, void *ctx);
void bk_carplay_usb_reset_mode_retry(void);

/* Software P-256 MFi authentication provider (BK7259 target) */
void bk_carplay_auth_sw_init(void);
const bk_cp_auth_provider_t *bk_carplay_auth_sw_get(void);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_H */
