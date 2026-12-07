/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Wait for CDC-ECM DHCP IPv4, notify bk_modem_ecm, then run one HTTP connectivity
 * probe via the shared bk_net_diag component.
 */
#include <os/os.h>
#include <components/log.h>
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "bk_modem_ecm.h"
#include "bk_net_diag.h"
#include "net_check.h"

#define TAG "net_check"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define NET_CHECK_WAIT_S 60

extern struct netif g_cdc_ecm_netif;

static void net_check_task(void *arg)
{
    uint32_t gen = modem_ecm_get_generation();
    int i;

    (void)arg;
    for (i = 0; i < NET_CHECK_WAIT_S; i++) {
        if (!ip4_addr_isany_val(*netif_ip4_addr(&g_cdc_ecm_netif))) {
            break;
        }
        rtos_delay_milliseconds(1000);
    }
    if (ip4_addr_isany_val(*netif_ip4_addr(&g_cdc_ecm_netif))) {
        LOGE("no IPv4 after %d s\r\n", NET_CHECK_WAIT_S);
        goto out;
    }
    modem_ecm_notify_dhcp_bound_gen(ip4_addr_get_u32(netif_ip4_addr(&g_cdc_ecm_netif)), gen);

    bk_net_diag_check_cfg_t cfg = {
        .host = BK_NET_DIAG_DEFAULT_CHECK_HOST,
        .port = BK_NET_DIAG_DEFAULT_CHECK_PORT,
        .path = BK_NET_DIAG_DEFAULT_CHECK_PATH,
        .timeout_ms = 10000U,
    };
    bk_net_diag_check_result_t res;
    bk_err_t err = bk_net_diag_http_check(&cfg, &res);
    if (err != BK_OK) {
        LOGE("http check %s failed err=%d ip=%s\r\n",
             cfg.host, (int)err, res.resolved_ip[0] ? res.resolved_ip : "N/A");
    } else {
        LOGI("tcp %s (%s:%u) status=%d dns=%ums conn=%ums [%s]\r\n",
             cfg.host, res.resolved_ip, (unsigned)cfg.port,
             res.http_status, (unsigned)res.dns_ms, (unsigned)res.connect_ms,
             res.status_line);
    }

out:
    rtos_delete_thread(NULL);
}

void net_check_start(void)
{
    beken_thread_t thread = NULL;

    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "net_check",
                           (beken_thread_function_t)net_check_task, 8192, NULL) != BK_OK) {
        LOGE("create net_check failed\r\n");
    }
}
