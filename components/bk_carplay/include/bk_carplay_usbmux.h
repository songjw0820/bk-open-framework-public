/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Apple USBMUX v2 framing + Lockdown QueryType probe + multi-channel TCP mux
 * (pure C11, host-testable).
 * Adapted from CarPlay-Tab5 (main/usbmux.cpp, main/mux_channels.cpp).
 */
#ifndef BK_CARPLAY_USBMUX_H
#define BK_CARPLAY_USBMUX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BK_CP_USBMUX_LOCKDOWN_PORT 62078U
#define BK_CP_USBMUX_MAGIC         0xFEEDFACEU
#define BK_CP_USBMUX_REPLY_MAGIC   0xFACEFACEU
#define BK_CP_USBMUX_MAX_CHANNELS  4U
#define BK_CP_USBMUX_MAX_TCP_CHUNK 920U

typedef enum {
    BK_CP_USBMUX_TCP_CONNECTED = 0,
    BK_CP_USBMUX_TCP_DATA,
    BK_CP_USBMUX_TCP_CLOSED,
} bk_cp_usbmux_tcp_evt_t;

typedef bool (*bk_cp_usbmux_tx_fn_t)(const uint8_t *data, size_t len, void *ctx);
typedef void (*bk_cp_usbmux_ready_fn_t)(bool lockdown_ok, void *ctx);
typedef void (*bk_cp_usbmux_tcp_cb_t)(uint16_t local_port,
                                      bk_cp_usbmux_tcp_evt_t evt,
                                      const uint8_t *data,
                                      size_t len,
                                      void *ctx);

typedef struct {
    bool in_use;
    bool established;
    bool closed;
    uint16_t local_port;
    uint16_t remote_port;
    uint32_t tcp_seq;
    uint32_t tcp_ack;
} bk_cp_usbmux_chan_t;

typedef struct {
    bool version_ok;
    bool tcp_connected;
    bool query_sent;
    bool query_complete;
    bool lockdown_verified;
    bool failed;
    bool optional_padding;
    uint16_t mux_seq;
    uint16_t mux_ack;
    uint32_t tcp_seq;
    uint32_t tcp_ack;
    uint32_t rx_frames;
    uint32_t tx_frames;

    /* Lockdown 4-byte length-prefixed XML reply reassembly (probe on local_port=1) */
    uint8_t reply_hdr[4];
    size_t reply_hdr_used;
    uint32_t reply_expected;
    size_t reply_body_used;
    char reply_body[1024];

    /* Multi-channel TCP sockets (local_port >= 2) */
    bk_cp_usbmux_chan_t channels[BK_CP_USBMUX_MAX_CHANNELS];
    uint16_t next_local_port;
    bk_cp_usbmux_tcp_cb_t tcp_cb;
    void *tcp_cb_ctx;

    /* Stream reassembly buffer */
    uint8_t *rx_buf;
    size_t rx_cap;
    size_t rx_used;

    bk_cp_usbmux_tx_fn_t tx_fn;
    bk_cp_usbmux_ready_fn_t ready_fn;
    void *user_ctx;
} bk_cp_usbmux_t;

void bk_cp_usbmux_init(bk_cp_usbmux_t *mux,
                       uint8_t *rx_buf,
                       size_t rx_cap,
                       bk_cp_usbmux_tx_fn_t tx_fn,
                       bk_cp_usbmux_ready_fn_t ready_fn,
                       void *user_ctx);

void bk_cp_usbmux_set_tcp_cb(bk_cp_usbmux_t *mux,
                             bk_cp_usbmux_tcp_cb_t cb,
                             void *ctx);

/* Sends USBMUX v2 version probe (20 bytes) to start handshake. */
bool bk_cp_usbmux_start(bk_cp_usbmux_t *mux);

/* Feeds raw USB Bulk IN bytes into USBMUX v2 reassembler & TCP mux FSM. */
bool bk_cp_usbmux_feed(bk_cp_usbmux_t *mux, const uint8_t *data, size_t len);

/* Build a raw USBMUX v2 Version 2 request (20 bytes). */
size_t bk_cp_usbmux_build_version_req(uint8_t out[20]);

/* Multi-channel TCP operations (caller must serialize access to mux). */
bool bk_cp_usbmux_tcp_open(bk_cp_usbmux_t *mux,
                           uint16_t remote_port,
                           uint16_t *out_local_port);
bool bk_cp_usbmux_tcp_send(bk_cp_usbmux_t *mux,
                           uint16_t local_port,
                           const uint8_t *data,
                           size_t len);
void bk_cp_usbmux_tcp_close(bk_cp_usbmux_t *mux, uint16_t local_port);

/* Reuse of the single USB worker slot. A claim while the previous worker is
 * still running leaves both generations unchanged. Release clears *live_gen
 * only when it is still my_gen, so a stale worker cannot drop the new one. */
bool bk_cp_usbmux_worker_claim(uint32_t *slot_gen, uint32_t *live_gen, bool worker_still_running);
bool bk_cp_usbmux_worker_release(uint32_t *live_gen, uint32_t my_gen);

/* Target CherryUSB USBMUX class driver & blocking stream transport (BK7259 target). */
typedef void (*bk_cp_usbmux_event_cb_t)(bool connected, bool lockdown_ok, void *ctx);
void bk_carplay_usbmux_set_event_cb(bk_cp_usbmux_event_cb_t cb, void *ctx);
bool bk_carplay_usbmux_is_connected(void);
bool bk_carplay_usbmux_is_lockdown_ok(void);

uint32_t bk_cp_mux_generation(void);
bool bk_cp_mux_alive(uint32_t gen);
uint32_t bk_cp_mux_stream_open(uint16_t remote_port, uint32_t gen, uint32_t timeout_ms);
int bk_cp_mux_stream_read(uint32_t token, uint8_t *out, size_t len, uint32_t timeout_ms);
bool bk_cp_mux_stream_write(uint32_t token, const uint8_t *data, size_t len);
void bk_cp_mux_stream_close(uint32_t token);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_USBMUX_H */
