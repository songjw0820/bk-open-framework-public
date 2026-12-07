/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Adapted from 78/esp-ml307 (Apache License 2.0) for bk-open-framework (BK7259 & POSIX sim).
 */
#ifndef BK_MODEM_UART_TYPES_H
#define BK_MODEM_UART_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "bk_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BK_MODEM_AT_MAX_ARGS        16
#define BK_MODEM_AT_MAX_CMD_LEN     64
#define BK_MODEM_AT_MAX_ARG_LEN     128
#define BK_MODEM_AT_MAX_RESP_LEN    512
#define BK_MODEM_AT_RX_BUF_SIZE     2048
#define BK_MODEM_AT_MAX_URC_CBS     8

/* Default BK7259 Robot V2 UART1 4G pins (NT26-KCN-B) */
#define BK_MODEM_UART_DEFAULT_PORT      1
#define BK_MODEM_UART_DEFAULT_BAUD      115200
#define BK_MODEM_UART_NIC_BAUD_5M2      5200000
#define BK_MODEM_UART_NIC_BAUD_2M       2000000
#define BK_MODEM_UART_PIN_NONE          (-1)

#define BK_UART_NIC_FRAME_DATA          0U
#define BK_UART_NIC_FRAME_AT            1U
#define BK_UART_NIC_MAX_PAYLOAD         4095U

typedef enum {
    BK_AT_ERRC_OK = 0,
    BK_AT_ERRC_TIMEOUT,
    BK_AT_ERRC_COMMAND_ERROR,
    BK_AT_ERRC_CME_ERROR,
    BK_AT_ERRC_TRANSMIT_FAILED,
    BK_AT_ERRC_NOT_INITIALIZED,
    BK_AT_ERRC_INVALID_ARG,
} bk_at_errc_t;

typedef struct {
    bk_at_errc_t code;
    int cme_code;
    bk_err_t hal_err;
} bk_at_error_t;

typedef enum {
    BK_AT_ARG_STRING = 0,
    BK_AT_ARG_INT,
    BK_AT_ARG_DOUBLE,
} bk_at_arg_type_t;

typedef struct {
    bk_at_arg_type_t type;
    char string_value[BK_MODEM_AT_MAX_ARG_LEN];
    int32_t int_value;
    double double_value;
} bk_at_arg_t;

typedef void (*bk_at_urc_cb_t)(const char *command,
                               const bk_at_arg_t *args,
                               size_t arg_count,
                               void *user_ctx);

typedef void (*bk_uart_nic_rx_cb_t)(const uint8_t *data,
                                    size_t len,
                                    void *user_ctx);

/**
 * @brief Platform / mock UART transport callbacks.
 *
 * On Host posix_sim, callers provide tx_fn (and optionally rx_fn, set_baud_fn,
 * set_dtr_fn) or push bytes via bk_at_uart_feed_rx().
 * On Armino BK7259 (BEKEN_PLATFORM), if ops.tx_fn is NULL, built-in bk_uart_*
 * and bk_gpio_* drivers are used.
 */
typedef struct {
    int (*tx_fn)(const uint8_t *data, size_t len, void *user_ctx);
    int (*rx_fn)(uint8_t *buf, size_t max_len, uint32_t timeout_ms, void *user_ctx);
    bk_err_t (*set_baud_fn)(uint32_t baud_rate, void *user_ctx);
    void (*set_dtr_fn)(bool high, void *user_ctx);
    void (*set_power_fn)(bool on, void *user_ctx);
    void *user_ctx;
} bk_at_uart_ops_t;

typedef struct {
    int uart_port;
    uint32_t baud_rate;
    int tx_pin;
    int rx_pin;
    int dtr_pin;
    int ri_pin;
    int power_pin;
    bool debug;
    bool uart_nic_mode;
    bk_at_uart_ops_t ops;
} bk_at_uart_config_t;

typedef enum {
    BK_MODEM_MODEL_UNKNOWN = 0,
    BK_MODEM_MODEL_ML307,
    BK_MODEM_MODEL_EC800,   /* EC800 / EC801E */
    BK_MODEM_MODEL_AIR780,  /* Air780E / Air780EP */
    BK_MODEM_MODEL_NT26K,   /* NT26-KCN-B (BK7259 Robot) */
} bk_modem_model_t;

typedef enum {
    BK_MODEM_STATE_UNINIT = 0,
    BK_MODEM_STATE_DETECTING,
    BK_MODEM_STATE_HANDSHAKE,
    BK_MODEM_STATE_SIM_CHECK,
    BK_MODEM_STATE_REGISTERING,
    BK_MODEM_STATE_READY,
    BK_MODEM_STATE_ERROR,
} bk_modem_state_t;

typedef enum {
    BK_MODEM_NET_ERR_INSERT_PIN = -1,
    BK_MODEM_NET_ERR_REG_DENIED = -2,
    BK_MODEM_NET_ERR_TIMEOUT    = -3,
    BK_MODEM_NET_READY          = 0,
    BK_MODEM_NET_ERROR          = 1,
} bk_modem_net_status_t;

typedef struct {
    int stat;       /* 0: not searching, 1: home, 2: searching, 3: denied, 5: roaming */
    char tac[16];
    char ci[24];
    int act;        /* -1 if absent, 7: E-UTRAN */
} bk_modem_cereg_state_t;

typedef void (*bk_modem_net_state_cb_t)(bool network_ready, void *user_ctx);

#ifdef __cplusplus
}
#endif

#endif /* BK_MODEM_UART_TYPES_H */
