/* SPDX-License-Identifier: Apache-2.0 */
#include <sdkconfig.h>

#if defined(CONFIG_SOC_BK7258) || defined(CONFIG_SOC_BK7258_AP)

#include <stdbool.h>
#include <string.h>
#include <components/log.h>
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "lwip/tcpip.h"
#include "usbh_core.h"
#include "usbh_cdc_ecm.h"

#define TAG "ecm_lwip"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

struct netif g_cdc_ecm_netif;
static bool s_netif_added = false;
static bool s_link_up = false;

void usbh_cdc_ecm_notify_link(struct netif *netif, bool up)
{
    if (!s_netif_added || netif == NULL) {
        return;
    }
    if (up && !s_link_up) {
        s_link_up = true;
        (void)netifapi_netif_set_link_up(netif);
        if (netifapi_dhcp_start(netif) != ERR_OK) {
            LOGW("netifapi_dhcp_start failed\r\n");
        } else {
            LOGI("CDC-ECM link up & DHCP started\r\n");
        }
    } else if (!up && s_link_up) {
        s_link_up = false;
        (void)netifapi_dhcp_stop(netif);
        (void)netifapi_netif_set_link_down(netif);
        LOGI("CDC-ECM link down\r\n");
    }
}

static err_t ecm_netif_init(struct netif *netif)
{
    struct usbh_cdc_ecm *cdc_ecm_class = (struct usbh_cdc_ecm *)netif->state;

    netif->name[0] = 'e';
    netif->name[1] = 'c';
    netif->output = etharp_output;
    netif->linkoutput = usbh_cdc_ecm_linkoutput;
    netif->mtu = 1500;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    netif->hwaddr_len = ETHARP_HWADDR_LEN;
    if (cdc_ecm_class != NULL) {
        memcpy(netif->hwaddr, cdc_ecm_class->mac, ETHARP_HWADDR_LEN);
    }
    return ERR_OK;
}

void usbh_cdc_ecm_run(struct usbh_cdc_ecm *cdc_ecm_class)
{
    ip4_addr_t ipaddr;
    ip4_addr_t netmask;
    ip4_addr_t gw;

    if (s_netif_added) {
        (void)netifapi_dhcp_stop(&g_cdc_ecm_netif);
        (void)netifapi_netif_set_link_down(&g_cdc_ecm_netif);
        (void)netifapi_netif_set_down(&g_cdc_ecm_netif);
        (void)netifapi_netif_remove(&g_cdc_ecm_netif);
        s_netif_added = false;
        s_link_up = false;
    }

    memset(&g_cdc_ecm_netif, 0, sizeof(g_cdc_ecm_netif));
    ip4_addr_set_zero(&ipaddr);
    ip4_addr_set_zero(&netmask);
    ip4_addr_set_zero(&gw);

    if (netifapi_netif_add(&g_cdc_ecm_netif, &ipaddr, &netmask, &gw,
                           cdc_ecm_class, ecm_netif_init, tcpip_input) != ERR_OK) {
        LOGE("netifapi_netif_add failed\r\n");
        return;
    }
    s_netif_added = true;
    s_link_up = false;

    (void)netifapi_netif_set_default(&g_cdc_ecm_netif);
    (void)netifapi_netif_set_up(&g_cdc_ecm_netif);

    if (usb_osal_thread_create("ecm_rx", 2048, CONFIG_USBHOST_PSC_PRIO + 1,
                               usbh_cdc_ecm_rx_thread, &g_cdc_ecm_netif) == NULL) {
        LOGE("create ecm_rx thread failed\r\n");
    } else {
        LOGI("CDC-ECM netif added, waiting for link\r\n");
    }
}

void usbh_cdc_ecm_stop(struct usbh_cdc_ecm *cdc_ecm_class)
{
    (void)cdc_ecm_class;
    if (!s_netif_added) {
        return;
    }
    (void)netifapi_dhcp_stop(&g_cdc_ecm_netif);
    (void)netifapi_netif_set_link_down(&g_cdc_ecm_netif);
    (void)netifapi_netif_set_down(&g_cdc_ecm_netif);
    (void)netifapi_netif_remove(&g_cdc_ecm_netif);
    s_netif_added = false;
    s_link_up = false;
    LOGI("CDC-ECM netif stopped\r\n");
}

#endif /* CONFIG_SOC_BK7258 || CONFIG_SOC_BK7258_AP */
