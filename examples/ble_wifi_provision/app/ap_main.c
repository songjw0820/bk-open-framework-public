/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <bk_private/bk_cli.h>
#include <modules/wifi.h>
#include "bk_network_provisioning.h"

#include "bk_board.h"
#include "bk_core_event.h"
#include "bk_of_net.h"
#include "bk_storage.h"

#define TAG "ex_ble_prov"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#if CONFIG_BK_NETWORK_PROVISIONING_BLE_EXAMPLE
extern void demo_network_provisioning_status_cb(bk_network_provisioning_status_t status, void *user_data);
extern void ble_msg_handle_demo_cb(ble_prov_msg_t *msg);
extern int cli_network_provisioning_init(void);
#endif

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
    LOGI("bk_net event id=%d state=%d\r\n", evt->event_id, state);
}

static void on_prov_status(bk_network_provisioning_status_t status, void *user_data)
{
#if CONFIG_BK_NETWORK_PROVISIONING_BLE_EXAMPLE
    demo_network_provisioning_status_cb(status, user_data);
#else
    (void)user_data;
#endif
    LOGI("bk_network_provisioning status=%d\r\n", (int)status);
    if (s_net == NULL) {
        return;
    }
    if (status == BK_NETWORK_PROVISIONING_STATUS_RUNNING) {
        (void)bk_net_start_provisioning(s_net);
    } else if (status == BK_NETWORK_PROVISIONING_STATUS_SUCCEED ||
               status == BK_NETWORK_PROVISIONING_STATUS_RECONNECT_SUCCEED) {
        (void)bk_net_notify_dhcp_bound(s_net, 0x0A000001U);
    } else if (status == BK_NETWORK_PROVISIONING_STATUS_FAILED ||
               status == BK_NETWORK_PROVISIONING_STATUS_RECONNECT_FAILED) {
        (void)bk_net_notify_link_lost(s_net, false);
    }
}

static void prov_status_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    LOGI("bk_net state=%d prov_type=%d\r\n",
         s_net ? (int)bk_net_get_state(s_net) : -1,
         (int)bk_network_provisioning_get_type());
}

static const struct cli_command s_ble_prov_cmds[] = {
    {"prov_status", "show bk_net and bk_network_provisioning state", prov_status_cmd},
};

static void ex_ble_prov_task(void *arg)
{
    (void)arg;
    if (bk_board_init(BK_BOARD_PROFILE_MINIMAL) != BK_OK ||
        bk_board_require_cap(BK_BOARD_CAP_WIFI_STA, false) != BK_OK ||
        bk_board_require_cap(BK_BOARD_CAP_BLE_PROV, false) != BK_OK) {
        LOGE("board init/cap check failed\r\n");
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
        .worker_name = "ble_prov_evt",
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

    bk_register_network_provisioning_status_cb(on_prov_status);
#if CONFIG_BK_NETWORK_PROVISIONING_BLE_EXAMPLE
    bk_ble_provisioning_set_msg_handle_cb(ble_msg_handle_demo_cb);
    (void)bk_network_provisioning_init(BK_NETWORK_PROVISIONING_TYPE_BLE);
    (void)cli_network_provisioning_init();
#else
    (void)bk_network_provisioning_init(BK_NETWORK_PROVISIONING_TYPE_BLE);
#endif
    (void)cli_register_commands(s_ble_prov_cmds, sizeof(s_ble_prov_cmds) / sizeof(s_ble_prov_cmds[0]));

    LOGI("PASS: example ble_wifi_provision (BLE provisioning + bk_net FSM ready)\r\n");

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex_ble_prov",
                           (beken_thread_function_t)ex_ble_prov_task, 8192, NULL) != BK_OK) {
        LOGE("create ex_ble_prov task failed\r\n");
        return -1;
    }
    return 0;
}
