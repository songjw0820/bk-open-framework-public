/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Adapted from 78/esp-ml307 (Apache License 2.0) for bk-open-framework.
 */
#ifndef BK_AT_UART_H
#define BK_AT_UART_H

#include "bk_modem_uart_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bk_at_uart bk_at_uart_t;

/**
 * @brief Create an AT UART instance with the given configuration.
 */
bk_at_uart_t *bk_at_uart_create(const bk_at_uart_config_t *config);

/**
 * @brief Destroy an AT UART instance and release all resources.
 */
void bk_at_uart_destroy(bk_at_uart_t *uart);

/**
 * @brief Initialize underlying UART hardware or mock transport.
 */
bk_err_t bk_at_uart_init(bk_at_uart_t *uart);

/**
 * @brief Deinitialize underlying UART hardware or mock transport.
 */
bk_err_t bk_at_uart_deinit(bk_at_uart_t *uart);

bool bk_at_uart_is_initialized(const bk_at_uart_t *uart);

/**
 * @brief Change UART baud rate via platform/mock callback or bk_uart_set_baud_rate.
 */
bk_err_t bk_at_uart_set_baud_rate(bk_at_uart_t *uart, uint32_t baud_rate);
uint32_t bk_at_uart_get_baud_rate(const bk_at_uart_t *uart);

/**
 * @brief Feed raw RX bytes into the AT parser (useful for mock/ISR/DMA injection).
 */
bk_err_t bk_at_uart_feed_rx(bk_at_uart_t *uart, const uint8_t *data, size_t len);

/**
 * @brief Poll the underlying RX source (ops.rx_fn or bk_uart_read_bytes) and parse lines.
 */
bk_err_t bk_at_uart_poll_rx(bk_at_uart_t *uart, uint32_t timeout_ms);

/**
 * @brief Send an AT command and wait for OK / ERROR / +CME ERROR / '>' prompt.
 */
bk_err_t bk_at_uart_send_command(bk_at_uart_t *uart,
                                 const char *command,
                                 uint32_t timeout_ms,
                                 bool add_crlf);

/**
 * @brief Send an AT command followed by binary/text payload after '>' prompt.
 */
bk_err_t bk_at_uart_send_command_with_data(bk_at_uart_t *uart,
                                           const char *command,
                                           uint32_t timeout_ms,
                                           bool add_crlf,
                                           const uint8_t *data,
                                           size_t data_len);

/**
 * @brief Copy the last non-URC response line captured before OK.
 */
size_t bk_at_uart_get_response(const bk_at_uart_t *uart, char *out_buf, size_t out_size);

/**
 * @brief Get the last AT error details (including CME error code).
 */
bk_at_error_t bk_at_uart_get_last_error(const bk_at_uart_t *uart);

/**
 * @brief Register a URC callback. Returns slot handle >= 0 on success, < 0 on error.
 */
int bk_at_uart_register_urc(bk_at_uart_t *uart, bk_at_urc_cb_t cb, void *user_ctx);

/**
 * @brief Unregister a previously registered URC callback slot.
 */
void bk_at_uart_unregister_urc(bk_at_uart_t *uart, int handle);

/**
 * @brief Register a callback for UART NIC data-plane frames (frame_type == 0).
 *        Pass cb == NULL to unregister.
 */
bk_err_t bk_at_uart_set_nic_rx_cb(bk_at_uart_t *uart,
                                  bk_uart_nic_rx_cb_t cb,
                                  void *user_ctx);

/**
 * @brief Send one UART NIC data-plane frame (frame_type == 0, e.g. SPIC handshake or Ethernet frame).
 */
bk_err_t bk_at_uart_send_nic_data(bk_at_uart_t *uart,
                                  const uint8_t *data,
                                  size_t len);

/**
 * @brief Start/stop the background RX reader thread (for continuous UART NIC data reception).
 *        While running, bk_at_uart_send_command() waits on the background thread instead of polling RX directly.
 */
bk_err_t bk_at_uart_start_rx_thread(bk_at_uart_t *uart);
bk_err_t bk_at_uart_stop_rx_thread(bk_at_uart_t *uart);
bool bk_at_uart_is_rx_thread_running(const bk_at_uart_t *uart);

void bk_at_uart_set_dtr(bk_at_uart_t *uart, bool high);
bool bk_at_uart_get_dtr(const bk_at_uart_t *uart);
void bk_at_uart_set_power(bk_at_uart_t *uart, bool on);
void bk_at_uart_set_debug(bk_at_uart_t *uart, bool enable);

size_t bk_at_uart_encode_hex(const uint8_t *src, size_t src_len, char *dst, size_t dst_size);
size_t bk_at_uart_decode_hex(const char *src, size_t src_len, uint8_t *dst, size_t dst_size);

#ifdef __cplusplus
}
#endif

#endif /* BK_AT_UART_H */
