/*
 * SPDX-License-Identifier: Apache-2.0
 */
#include "bk_uart_nic_netif.h"

#ifdef BEKEN_PLATFORM

#include <string.h>
#include <components/log.h>
#include <components/system.h>
#include "bk_port_mem.h"
#include "bk_port_os.h"

#include "lwip/def.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"

#define TAG "uart_nic"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define UART_NIC_MAX_ETH_FRAME 1600U

struct bk_uart_nic_netif {
    bk_at_uart_t *uart;
    struct netif netif;
    uint8_t mac[6];
    uint8_t tx_linear_buf[UART_NIC_MAX_ETH_FRAME];
    volatile bool started;
    volatile uint32_t rx_frames;
    volatile uint64_t rx_bytes;
    volatile uint32_t rx_drops;
    volatile uint32_t tx_frames;
    volatile uint64_t tx_bytes;
    volatile uint32_t tx_errors;
};

static err_t uart_nic_linkoutput(struct netif *netif, struct pbuf *p)
{
    bk_uart_nic_netif_t *nic = (bk_uart_nic_netif_t *)netif->state;
    if (nic == NULL || !nic->started || p == NULL || p->tot_len == 0U ||
        p->tot_len > sizeof(nic->tx_linear_buf)) {
        if (nic != NULL) {
            nic->tx_errors++;
        }
        return ERR_IF;
    }

    const uint8_t *payload = NULL;
    if (p->next == NULL) {
        payload = (const uint8_t *)p->payload;
    } else {
        (void)pbuf_copy_partial(p, nic->tx_linear_buf, p->tot_len, 0);
        payload = nic->tx_linear_buf;
    }

    bk_err_t err = bk_at_uart_send_nic_data(nic->uart, payload, p->tot_len);
    if (err != BK_OK) {
        nic->tx_errors++;
        return ERR_IF;
    }

    nic->tx_frames++;
    nic->tx_bytes += p->tot_len;
    return ERR_OK;
}

static err_t uart_nic_netif_init(struct netif *netif)
{
    bk_uart_nic_netif_t *nic = (bk_uart_nic_netif_t *)netif->state;

    netif->name[0] = 'u';
    netif->name[1] = 'n';
    netif->output = etharp_output;
    netif->linkoutput = uart_nic_linkoutput;
    netif->mtu = 1500;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    netif->hwaddr_len = ETHARP_HWADDR_LEN;
    if (nic != NULL) {
        memcpy(netif->hwaddr, nic->mac, ETHARP_HWADDR_LEN);
    }
    return ERR_OK;
}

static void uart_nic_rx_cb(const uint8_t *data, size_t len, void *user_ctx)
{
    bk_uart_nic_netif_t *nic = (bk_uart_nic_netif_t *)user_ctx;
    if (nic == NULL || !nic->started || data == NULL) {
        return;
    }
    if (len <= SIZEOF_ETH_HDR || len > UART_NIC_MAX_ETH_FRAME) {
        nic->rx_drops++;
        return;
    }

    const struct eth_hdr *ethhdr = (const struct eth_hdr *)data;
    if (memcmp(nic->netif.hwaddr, ethhdr->src.addr, ETHARP_HWADDR_LEN) == 0 &&
        lwip_htons(ethhdr->type) != ETHTYPE_ARP) {
        return;
    }

    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (p == NULL) {
        p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_RAM);
    }
    if (p == NULL) {
        nic->rx_drops++;
        return;
    }

    if (pbuf_take(p, data, (u16_t)len) != ERR_OK) {
        pbuf_free(p);
        nic->rx_drops++;
        return;
    }

    if (nic->netif.input(p, &nic->netif) != ERR_OK) {
        pbuf_free(p);
        nic->rx_drops++;
        return;
    }

    nic->rx_frames++;
    nic->rx_bytes += len;
}

static bool is_mac_zero(const uint8_t mac[6])
{
    return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0U;
}

bk_err_t bk_uart_nic_netif_start(bk_at_uart_t *uart,
                                 const bk_uart_nic_netif_config_t *cfg,
                                 bk_uart_nic_netif_t **out_nic)
{
    if (uart == NULL || out_nic == NULL) {
        return BK_ERR_INVALID_ARG;
    }

    bk_uart_nic_netif_t *nic = (bk_uart_nic_netif_t *)bk_port_calloc(
        1, sizeof(bk_uart_nic_netif_t), BK_MEM_CAP_DEFAULT, "uart_nic_if");
    if (nic == NULL) {
        return BK_ERR_NO_MEM;
    }

    nic->uart = uart;
    if (cfg != NULL && cfg->use_custom_mac && !is_mac_zero(cfg->mac)) {
        memcpy(nic->mac, cfg->mac, sizeof(nic->mac));
    } else {
        (void)bk_get_mac(nic->mac, MAC_TYPE_STA);
        if (is_mac_zero(nic->mac)) {
            static const uint8_t k_fallback_mac[6] = {0x02, 0x42, 0x4B, 0x34, 0x47, 0x01};
            memcpy(nic->mac, k_fallback_mac, sizeof(nic->mac));
        }
    }

    ip4_addr_t ipaddr;
    ip4_addr_t netmask;
    ip4_addr_t gw;
    ip4_addr_set_zero(&ipaddr);
    ip4_addr_set_zero(&netmask);
    ip4_addr_set_zero(&gw);

    if (netifapi_netif_add(&nic->netif, &ipaddr, &netmask, &gw,
                           nic, uart_nic_netif_init, tcpip_input) != ERR_OK) {
        LOGE("netifapi_netif_add failed\r\n");
        bk_port_free(nic);
        return BK_ERR_IO;
    }

    nic->started = true;
    (void)bk_at_uart_set_nic_rx_cb(uart, uart_nic_rx_cb, nic);

    bk_err_t err = bk_at_uart_start_rx_thread(uart);
    if (err != BK_OK) {
        LOGE("bk_at_uart_start_rx_thread failed (%d)\r\n", (int)err);
        nic->started = false;
        (void)bk_at_uart_set_nic_rx_cb(uart, NULL, NULL);
        (void)netifapi_netif_remove(&nic->netif);
        bk_port_free(nic);
        return err;
    }

    if (cfg == NULL || cfg->set_default) {
        (void)netifapi_netif_set_default(&nic->netif);
    }
    (void)netifapi_netif_set_up(&nic->netif);
    (void)netifapi_netif_set_link_up(&nic->netif);

    if (netifapi_dhcp_start(&nic->netif) != ERR_OK) {
        LOGW("netifapi_dhcp_start failed\r\n");
    } else {
        LOGI("UART NIC netif up (mac=%02x:%02x:%02x:%02x:%02x:%02x), DHCP started\r\n",
             nic->mac[0], nic->mac[1], nic->mac[2], nic->mac[3], nic->mac[4], nic->mac[5]);
    }

    *out_nic = nic;
    return BK_OK;
}

void bk_uart_nic_netif_stop(bk_uart_nic_netif_t *nic)
{
    if (nic == NULL) {
        return;
    }
    nic->started = false;
    (void)bk_at_uart_set_nic_rx_cb(nic->uart, NULL, NULL);
    (void)netifapi_dhcp_stop(&nic->netif);
    (void)netifapi_netif_set_link_down(&nic->netif);
    (void)netifapi_netif_set_down(&nic->netif);
    (void)netifapi_netif_remove(&nic->netif);
    bk_port_free(nic);
}

bk_err_t bk_uart_nic_netif_wait_ip(const bk_uart_nic_netif_t *nic, uint32_t timeout_ms)
{
    if (nic == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    uint64_t deadline = bk_port_get_time_ms() + timeout_ms;
    while (nic->started) {
        if (!ip4_addr_isany_val(*netif_ip4_addr(&nic->netif))) {
            return BK_OK;
        }
        if (bk_port_get_time_ms() >= deadline) {
            return BK_ERR_TIMEOUT;
        }
        bk_port_sleep_ms(200);
    }
    return BK_ERR_INVALID_STATE;
}

bk_err_t bk_uart_nic_netif_get_stats(const bk_uart_nic_netif_t *nic,
                                     bk_uart_nic_netif_stats_t *out_stats)
{
    if (nic == NULL || out_stats == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    memset(out_stats, 0, sizeof(*out_stats));
    out_stats->link_up = nic->started && netif_is_link_up(&nic->netif);
    out_stats->ipv4_addr = ip4_addr_get_u32(netif_ip4_addr(&nic->netif));
    out_stats->netmask = ip4_addr_get_u32(netif_ip4_netmask(&nic->netif));
    out_stats->gateway = ip4_addr_get_u32(netif_ip4_gw(&nic->netif));
    out_stats->has_ip = (out_stats->ipv4_addr != 0U);
    out_stats->rx_frames = nic->rx_frames;
    out_stats->rx_bytes = nic->rx_bytes;
    out_stats->rx_drops = nic->rx_drops;
    out_stats->tx_frames = nic->tx_frames;
    out_stats->tx_bytes = nic->tx_bytes;
    out_stats->tx_errors = nic->tx_errors;
    return BK_OK;
}

#endif /* BEKEN_PLATFORM */
