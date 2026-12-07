/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_MODEM_AT_H
#define BK_OPEN_FRAMEWORK_MODEM_AT_H

#include <stdbool.h>
#include <stdint.h>
#include "bk_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODEM_AT_LINE_MAX      256U
#define MODEM_AT_TX_MAX        256U
#define MODEM_AT_RESP_MAX      1280U
#define MODEM_AT_QUEUE_DEPTH   16U

typedef void (*modem_at_urc_cb_t)(const char *line, void *user_ctx);
typedef void (*modem_at_link_cb_t)(bool online, void *user_ctx);

typedef int (*modem_at_transport_write_fn_t)(const uint8_t *data,
                                             uint32_t len,
                                             uint32_t timeout_ms,
                                             void *ctx);
typedef bool (*modem_at_transport_is_online_fn_t)(void *ctx);

typedef struct {
    modem_at_transport_write_fn_t write;
    modem_at_transport_is_online_fn_t is_online;
    void *ctx;
} modem_at_transport_ops_t;

bk_err_t modem_at_init(modem_at_urc_cb_t urc_cb, void *urc_ctx);
void modem_at_deinit(void);
void modem_at_set_link_hook(modem_at_link_cb_t hook, void *ctx);
bool modem_at_is_online(void);

/* Test/portability hook: override underlying USB bulk transport */
void modem_at_set_transport_ops(const modem_at_transport_ops_t *ops);
void modem_at_feed_rx_bytes(const uint8_t *data, uint32_t len);
void modem_at_notify_link(bool online);

/*
 * Serialized AT request API (routed through internal single-worker queue).
 * Returns:
 *   0  on OK
 *  -1  on module error (ERROR, +CME ERROR, +CMS ERROR)
 *  -2  on timeout
 *  -3  when offline or disconnected mid-wait
 *  -4  on USB write failure
 *  -5  when request queue is full or invalid arguments
 */
int modem_at_request(const char *cmd,
                     char *resp,
                     uint32_t resp_size,
                     uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* BK_OPEN_FRAMEWORK_MODEM_AT_H */
