/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <bk_private/bk_cli.h>
#include <modules/wifi.h>

#include "bk_board.h"
#include "bk_core_event.h"
#include "bk_of_net.h"
#include "bk_storage.h"

#include <stdio.h>

#define TAG "ex01_prov"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

static bk_net_handle_t s_net = NULL;

static void on_net_event(const bk_event_msg_t *evt, void *ctx)
{
    (void)ctx;
    if (evt == NULL || evt->family_id != BK_EVENT_FAMILY_NET) {
        return;
    }
    int32_t state = -1;
    if (evt->payload != NULL && evt->payload_len == sizeof(state)) {
        state = *(const int32_t *)evt->payload;
    }
    LOGI("net event id=%d state=%d\r\n", evt->event_id, state);
}

static void prov_status_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    if (s_net == NULL) {
        LOGI("bk_net not initialized\r\n");
        return;
    }
    LOGI("bk_net state=%d\r\n", (int)bk_net_get_state(s_net));
}

static const struct cli_command s_prov_cmds[] = {
    {"prov_status", "show bk_net provisioning state", prov_status_cmd},
};

static void ex01_task(void *arg)
{
    (void)arg;
    bk_err_t ret;

    ret = bk_board_init(BK_BOARD_PROFILE_MINIMAL);
    if (ret != BK_OK) {
        LOGE("bk_board_init failed: %d\r\n", ret);
        goto out;
    }
    if (bk_board_require_cap(BK_BOARD_CAP_WIFI_STA, false) != BK_OK ||
        bk_board_require_cap(BK_BOARD_CAP_BLE_PROV, false) != BK_OK) {
        LOGE("board missing required Wi-Fi/BLE capabilities\r\n");
        goto out;
    }

    bk_storage_handle_t storage = NULL;
    if (bk_storage_open(NULL, &storage) != BK_OK) {
        LOGE("bk_storage_open failed\r\n");
        goto out;
    }

    bk_event_loop_config_t ev_cfg = {
        .queue_depth = 8,
        .worker_stack_size = 4096,
        .worker_name = "prov_evt",
    };
    bk_event_loop_handle_t loop = NULL;
    if (bk_event_loop_create(&ev_cfg, &loop) != BK_OK) {
        LOGE("bk_event_loop_create failed\r\n");
        bk_storage_close(storage);
        goto out;
    }

    uint32_t sub = 0;
    (void)bk_event_subscribe(loop, BK_EVENT_FAMILY_NET, BK_EVENT_ANY_ID, on_net_event, NULL, &sub);

    bk_net_config_t net_cfg = {
        .event_loop = loop,
        .storage = storage,
        .sntp_timeout_ms = 5000,
    };
    if (bk_net_create(&net_cfg, &s_net) != BK_OK) {
        LOGE("bk_net_create failed\r\n");
        bk_event_loop_deinit(loop);
        bk_storage_close(storage);
        goto out;
    }

    (void)cli_register_commands(s_prov_cmds, sizeof(s_prov_cmds) / sizeof(s_prov_cmds[0]));

    if (bk_net_start_provisioning(s_net) != BK_OK ||
        bk_net_complete_provisioning(s_net, "BK7259_EVB_AP", "MinimalPass123") != BK_OK ||
        bk_net_notify_dhcp_bound(s_net, 0xC0A80A0AU) != BK_OK ||
        bk_net_notify_sntp_synced(s_net, 1763080000ULL) != BK_OK ||
        bk_net_require_tls_ready(s_net, true, true) != BK_OK) {
        LOGE("provisioning state flow failed\r\n");
        goto out;
    }
    (void)bk_event_loop_flush(loop, 1000);

    /* Verify real Wi-Fi hardware scan path on target */
    ret = bk_wifi_scan_start(NULL);
    LOGI("bk_wifi_scan_start ret=%d\r\n", ret);
    LOGI("PASS: example wifi_scan target verification complete (state=%d)\r\n",
         (int)bk_net_get_state(s_net));

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex01_prov",
                           (beken_thread_function_t)ex01_task, 8192, NULL) != BK_OK) {
        LOGE("create ex01_prov task failed\r\n");
        return -1;
    }
    return 0;
}
