/*
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef BK_UART_NIC_NETIF_H
#define BK_UART_NIC_NETIF_H

#include "bk_at_uart.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bk_uart_nic_netif bk_uart_nic_netif_t;

typedef struct {
    bool set_default;
    bool use_custom_mac;
    uint8_t mac[6];
} bk_uart_nic_netif_config_t;

typedef struct {
    bool link_up;
    bool has_ip;
    uint32_t ipv4_addr;
    uint32_t netmask;
    uint32_t gateway;
    uint32_t rx_frames;
    uint64_t rx_bytes;
    uint32_t rx_drops;
    uint32_t tx_frames;
    uint64_t tx_bytes;
    uint32_t tx_errors;
} bk_uart_nic_netif_stats_t;

/**
 * @brief Attach a lwIP Ethernet netif onto an active UART NIC link and start DHCP.
 *
 * Precondition: bk_at_modem_start_uart_nic_datapath() has already succeeded and
 * net_ipv4stack_init() has been called.
 */
bk_err_t bk_uart_nic_netif_start(bk_at_uart_t *uart,
                                 const bk_uart_nic_netif_config_t *cfg,
                                 bk_uart_nic_netif_t **out_nic);

/**
 * @brief Stop DHCP, remove the lwIP netif, detach NIC RX callback, and free resources.
 */
void bk_uart_nic_netif_stop(bk_uart_nic_netif_t *nic);

/**
 * @brief Wait until DHCP assigns a non-zero IPv4 address or timeout expires.
 */
bk_err_t bk_uart_nic_netif_wait_ip(const bk_uart_nic_netif_t *nic, uint32_t timeout_ms);

/**
 * @brief Snapshot IPv4 configuration and TX/RX packet counters.
 */
bk_err_t bk_uart_nic_netif_get_stats(const bk_uart_nic_netif_t *nic,
                                     bk_uart_nic_netif_stats_t *out_stats);

#ifdef __cplusplus
}
#endif

#endif /* BK_UART_NIC_NETIF_H */
