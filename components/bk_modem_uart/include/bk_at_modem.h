/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Adapted from 78/esp-ml307 (Apache License 2.0) for bk-open-framework.
 */
#ifndef BK_AT_MODEM_H
#define BK_AT_MODEM_H

#include "bk_at_uart.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bk_at_modem bk_at_modem_t;

/**
 * @brief Create an AT modem state machine bound to an initialized or uninitialized bk_at_uart_t.
 *        Does not take ownership of uart (caller destroys uart after modem).
 */
bk_at_modem_t *bk_at_modem_create(bk_at_uart_t *uart);

/**
 * @brief Destroy an AT modem instance and unregister its URC handler.
 */
void bk_at_modem_destroy(bk_at_modem_t *modem);

/**
 * @brief Perform AT handshake ("AT" + "ATE0").
 */
bk_err_t bk_at_modem_handshake(bk_at_modem_t *modem, uint32_t timeout_ms);

/**
 * @brief Detect modem model via AT+CGMR (ML307 / EC800 / EC801E / Air780 / NT26K)
 *        and apply model-specific initial setup.
 */
bk_err_t bk_at_modem_detect(bk_at_modem_t *modem, uint32_t timeout_ms, bk_modem_model_t *out_model);

/**
 * @brief Check SIM (+CPIN?) and LTE registration (+CEREG=2 / +CEREG?) until ready or timeout.
 */
bk_modem_net_status_t bk_at_modem_wait_network_ready(bk_at_modem_t *modem, uint32_t timeout_ms);

bk_err_t bk_at_modem_get_imei(bk_at_modem_t *modem, char *out_buf, size_t out_size);
bk_err_t bk_at_modem_get_iccid(bk_at_modem_t *modem, char *out_buf, size_t out_size);
bk_err_t bk_at_modem_get_revision(bk_at_modem_t *modem, char *out_buf, size_t out_size);
bk_err_t bk_at_modem_get_carrier(bk_at_modem_t *modem, char *out_buf, size_t out_size);
bk_err_t bk_at_modem_get_csq(bk_at_modem_t *modem, int *out_csq);
bk_err_t bk_at_modem_get_cereg(bk_at_modem_t *modem, bk_modem_cereg_state_t *out_cereg);

bk_err_t bk_at_modem_set_flight_mode(bk_at_modem_t *modem, bool enable);
bk_err_t bk_at_modem_set_sleep_mode(bk_at_modem_t *modem, bool enable, int delay_seconds);
bk_err_t bk_at_modem_reboot(bk_at_modem_t *modem);

/**
 * @brief Ensure EC-family UART NIC NAT mode is enabled (AT+ECNETCFG?).
 *
 * Checks `AT+ECNETCFG?` for `"nat",1,`. If not enabled, sends
 * `AT+ECPCFG="usbCtrl",1`, `AT+ECNETCFG="nat",1,"<nat_ip>"`, and `AT+ECRST`.
 */
bk_err_t bk_at_modem_ensure_uart_nic_nat(bk_at_modem_t *modem, const char *nat_ip, bool *out_rebooted);

/**
 * @brief Configure EC/NT26 UART NIC baud rate to 5.2 Mbps (AT+XJCFG + AT+ECRST)
 *        and switch local UART baud rate to BK_MODEM_UART_NIC_BAUD_5M2.
 */
bk_err_t bk_at_modem_set_uart_nic_baud_5m2(bk_at_modem_t *modem);

/**
 * @brief Open EC/NT26 UART NIC datapath (AT+ECNETDEVCTL=3,1,1) and perform the
 *        12-byte SPIC handshake over NIC_DATA_MODE (frame_type == 0).
 *
 * After this returns BK_OK, Ethernet II frames flow over UART NIC frame_type == 0.
 */
bk_err_t bk_at_modem_start_uart_nic_datapath(bk_at_modem_t *modem, uint32_t timeout_ms);

void bk_at_modem_on_network_state_changed(bk_at_modem_t *modem,
                                          bk_modem_net_state_cb_t cb,
                                          void *user_ctx);

bk_modem_model_t bk_at_modem_get_model(const bk_at_modem_t *modem);
bk_modem_state_t bk_at_modem_get_state(const bk_at_modem_t *modem);
bool bk_at_modem_is_pin_ready(const bk_at_modem_t *modem);
bool bk_at_modem_is_network_ready(const bk_at_modem_t *modem);
const char *bk_at_modem_model_name(bk_modem_model_t model);

#ifdef __cplusplus
}
#endif

#endif /* BK_AT_MODEM_H */
