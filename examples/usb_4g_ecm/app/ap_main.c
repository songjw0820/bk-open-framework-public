/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <components/usb.h>
#include <components/usb_types.h>
#include <driver/gpio.h>
#include "bk_modem_ecm.h"
#include "bk_net_diag.h"

#define TAG "usb4g"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define USB_HOST_INIT_TASK_PRIORITY    BEKEN_DEFAULT_WORKER_PRIORITY
#define USB_HOST_INIT_TASK_STACK_SIZE  (1024 * 8)
#define USB_HOST_INIT_TASK_NAME        "usb4g_init"

extern void net_ipv4stack_init(void);
extern void usb4g_cli_init(void);
extern void net_check_start(void);

static beken_thread_t s_usb_init_thread = NULL;

#if defined(CONFIG_SOC_BK7259) || defined(CONFIG_SOC_BK7259_AP)
static void board_vbus_set(uint8_t gpio_id, bool high, void *ctx)
{
    (void)ctx;
    if (high) {
        bk_gpio_set_output_high((gpio_id_t)gpio_id);
    } else {
        bk_gpio_set_output_low((gpio_id_t)gpio_id);
    }
}
#endif

static void modem_cfg_task(void *arg)
{
    bool needs_reset = false;
    (void)arg;
    (void)modem_ecm_cfg_apply(modem_profile_get_default_lierda(), &needs_reset);
    rtos_delete_thread(NULL);
}

static void on_modem_event(modem_event_t evt, void *ctx)
{
    (void)ctx;
    LOGI("modem event=%d\r\n", (int)evt);
    if (evt == MODEM_EVENT_AT_READY) {
        beken_thread_t cfg_thread = NULL;
        if (rtos_create_thread(&cfg_thread, BEKEN_DEFAULT_WORKER_PRIORITY, "modem_cfg",
                               (beken_thread_function_t)modem_cfg_task, 8192, NULL) != BK_OK) {
            LOGE("create modem_cfg task failed\r\n");
        }
    }
}

static void usb_host_init_task(void *arg)
{
    (void)arg;
    const modem_profile_t *profile = modem_profile_get_default_lierda();

    net_ipv4stack_init();
    LOGI("tcpip stack ready\r\n");

    if (modem_ecm_init(profile) != BK_OK) {
        LOGE("modem_ecm_init failed\r\n");
        goto out;
    }

    modem_ecm_hooks_t hooks = {
        .event_loop = NULL,
        .net_mgr = NULL,
        .event_cb = on_modem_event,
        .event_ctx = NULL,
#if defined(CONFIG_SOC_BK7259) || defined(CONFIG_SOC_BK7259_AP)
        .vbus_set_fn = board_vbus_set,
#else
        .vbus_set_fn = NULL,
#endif
        .vbus_ctx = NULL,
    };
    (void)modem_ecm_configure_hooks(&hooks);

    if (modem_ecm_start() != BK_OK) {
        LOGE("modem_ecm_start failed\r\n");
        goto out;
    }
    usb4g_cli_init();
    (void)bk_net_diag_cli_init();
    net_check_start();
    rtos_delay_milliseconds(profile->cold_boot_wait_ms);

#if defined(CONFIG_SOC_BK7258) || defined(CONFIG_SOC_BK7258_AP)
    extern void modem_at_usb_register_v311(void);
    modem_at_usb_register_v311();
#endif

    bk_err_t ret = bk_usb_open(USB_HOST_MODE);
    if (ret != BK_OK) {
        LOGE("bk_usb_open(HOST) failed ret=%d\r\n", ret);
    } else {
        LOGI("USB HOST mode active; waiting for device enumeration\r\n");
    }

out:
    s_usb_init_thread = NULL;
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    bk_err_t cret = rtos_create_thread(&s_usb_init_thread,
                                       USB_HOST_INIT_TASK_PRIORITY,
                                       USB_HOST_INIT_TASK_NAME,
                                       (beken_thread_function_t)usb_host_init_task,
                                       USB_HOST_INIT_TASK_STACK_SIZE,
                                       NULL);
    if (cret != BK_OK) {
        LOGE("create %s task FAILED ret=%d\r\n", USB_HOST_INIT_TASK_NAME, cret);
        return -1;
    }
    return 0;
}
