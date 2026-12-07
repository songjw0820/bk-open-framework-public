/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Pure C11 iAP2 Link Layer + Control Session Message (CSM) codec & client.
 * Adapted from CarPlay-Tab5 (main/vendor/iap2_core.c, main/iap2_client.cpp).
 *
 * Security boundary: authentication credentials are NEVER embedded here;
 * callers supply an external bk_cp_auth_provider_t (hardware MFi or external).
 */
#ifndef BK_CARPLAY_IAP2_H
#define BK_CARPLAY_IAP2_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bk_carplay.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bk_cp_iap2_core bk_cp_iap2_core_t;

typedef enum {
    BK_CP_IAP2_IDLE = 0,
    BK_CP_IAP2_WAIT_MARKER,
    BK_CP_IAP2_NEGOTIATING,
    BK_CP_IAP2_READY,
    BK_CP_IAP2_DEAD,
} bk_cp_iap2_state_t;

typedef bool (*bk_cp_iap2_tx_cb_t)(const uint8_t *bytes, size_t len, void *ctx);
typedef void (*bk_cp_iap2_msg_cb_t)(uint16_t msg_id, const uint8_t *body, size_t len, void *ctx);
typedef void (*bk_cp_iap2_state_cb_t)(bk_cp_iap2_state_t state, const char *reason, void *ctx);
typedef void (*bk_cp_iap2_acked_cb_t)(uint16_t msg_id, void *ctx);

bk_cp_iap2_core_t *bk_cp_iap2_core_create(bk_cp_iap2_tx_cb_t tx_cb,
                                          bk_cp_iap2_msg_cb_t msg_cb,
                                          bk_cp_iap2_state_cb_t state_cb,
                                          void *ctx);
void bk_cp_iap2_core_destroy(bk_cp_iap2_core_t *core);
bool bk_cp_iap2_core_start(bk_cp_iap2_core_t *core, uint64_t now_ms);
void bk_cp_iap2_core_feed(bk_cp_iap2_core_t *core, const uint8_t *bytes, size_t len, uint64_t now_ms);
void bk_cp_iap2_core_advance_time(bk_cp_iap2_core_t *core, uint64_t now_ms);
bool bk_cp_iap2_core_send_csm(bk_cp_iap2_core_t *core,
                              uint16_t msg_id,
                              const uint8_t *body,
                              size_t body_len,
                              bk_cp_iap2_acked_cb_t acked_cb,
                              void *acked_ctx,
                              uint64_t now_ms);
bk_cp_iap2_state_t bk_cp_iap2_core_state(const bk_cp_iap2_core_t *core);
uint32_t bk_cp_iap2_core_rx_frames(const bk_cp_iap2_core_t *core);
uint32_t bk_cp_iap2_core_bad_frames(const bk_cp_iap2_core_t *core);

/* iAP2 TLV parameter builder & parser */
typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool ok;
} bk_cp_iap2_body_t;

typedef struct {
    uint16_t id;
    const uint8_t *data;
    size_t len;
} bk_cp_iap2_param_t;

void bk_cp_iap2_body_init(bk_cp_iap2_body_t *b, uint8_t *buf, size_t cap);
bool bk_cp_iap2_body_add(bk_cp_iap2_body_t *b, uint16_t id, const void *data, size_t len);
bool bk_cp_iap2_body_text(bk_cp_iap2_body_t *b, uint16_t id, const char *s);
bool bk_cp_iap2_body_u8(bk_cp_iap2_body_t *b, uint16_t id, uint8_t v);
bool bk_cp_iap2_body_u16(bk_cp_iap2_body_t *b, uint16_t id, uint16_t v);
bool bk_cp_iap2_body_u32(bk_cp_iap2_body_t *b, uint16_t id, uint32_t v);
bool bk_cp_iap2_body_u16_list(bk_cp_iap2_body_t *b, uint16_t id, const uint16_t *vals, size_t count);
bool bk_cp_iap2_find_param_zero(const uint8_t *body, size_t len, bk_cp_iap2_param_t *out);

/* High-level iAP2 Control Client */
typedef enum {
    BK_CP_IAP2_EVT_LINK_READY = 0,
    BK_CP_IAP2_EVT_IDENTIFIED,
    BK_CP_IAP2_EVT_AUTH_MISSING,
    BK_CP_IAP2_EVT_AUTH_REJECTED,
    BK_CP_IAP2_EVT_AUTHENTICATED,
    BK_CP_IAP2_EVT_CARPLAY_AVAILABLE,
    BK_CP_IAP2_EVT_SESSION_STARTED,
    BK_CP_IAP2_EVT_STOPPED,
} bk_cp_iap2_evt_t;

typedef struct {
    void *ctx;
    bool (*write)(void *ctx, const uint8_t *data, size_t len);
    int (*read)(void *ctx, uint8_t *out, size_t cap, uint32_t timeout_ms);
    bool (*is_alive)(void *ctx);
} bk_cp_iap2_transport_t;

typedef struct {
    int ncm_interface;
    const char *serial_number;
    const bk_cp_auth_provider_t *auth_provider; /* Optional; NULL -> AUTH_MISSING on 0xaa00 */
    uint32_t generation; /* Session generation that owns this client. */
    void (*on_event)(bk_cp_iap2_evt_t evt, uint32_t generation, const char *detail, void *ctx);
    void *event_ctx;
} bk_cp_iap2_client_cfg_t;

void bk_cp_iap2_client_run(const bk_cp_iap2_transport_t *transport,
                           const bk_cp_iap2_client_cfg_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_IAP2_H */
