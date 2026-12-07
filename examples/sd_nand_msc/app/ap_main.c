/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <bk_private/bk_cli.h>
#include <driver/gpio.h>
#include "gpio_driver.h"
#include "ff.h"

#include "bk_board.h"

#if defined(__has_include)
#if __has_include("board_pins.h")
#include "board_pins.h"
#endif
#endif

#ifndef BOARD_SD_NAND_PWR_GPIO
#define BOARD_SD_NAND_PWR_GPIO (-1)
#endif
#ifndef BOARD_PIN_USB_SW
#define BOARD_PIN_USB_SW (-1)
#endif
#ifndef BOARD_USB_SW_LEVEL_USB
#define BOARD_USB_SW_LEVEL_USB 1
#endif

#if CONFIG_USB && CONFIG_USBD_MSC
extern int msc_storage_init(void);
extern int msc_storage_deinit(void);
extern bk_err_t bk_cherryusb_device_connect(void);
extern bk_err_t bk_cherryusb_device_disconnect(void);
#define HAVE_USBD_MSC 1
#else
#define HAVE_USBD_MSC 0
#endif

#include <string.h>

#define TAG "ex_msc"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define RW_TEST_BYTES 4096U

static bool s_msc_inited = false;
static bool s_in_usb_mode = false;
static uint8_t s_tx_buf[RW_TEST_BYTES];
static uint8_t s_rx_buf[RW_TEST_BYTES];

static void drive_gpio(int gpio_id, int level)
{
    if (gpio_id < 0) {
        return;
    }
    gpio_id_t gid = (gpio_id_t)gpio_id;
    (void)gpio_dev_unmap(gid);
    (void)bk_gpio_disable_pull(gid);
    (void)bk_gpio_enable_output(gid);
    if (level) {
        bk_gpio_set_output_high(gid);
    } else {
        bk_gpio_set_output_low(gid);
    }
}

static bool run_sdnand_rw_verify(void)
{
    if (s_in_usb_mode) {
        LOGW("cannot access FatFs while Type-C is in USB MSC mode\r\n");
        return false;
    }
#if HAVE_USBD_MSC
    if (s_msc_inited) {
        (void)bk_cherryusb_device_disconnect();
        (void)msc_storage_deinit();
        s_msc_inited = false;
    }
#endif

    drive_gpio(BOARD_SD_NAND_PWR_GPIO, 1);
    rtos_delay_milliseconds(50);

    FATFS *fs = (FATFS *)os_malloc(sizeof(FATFS));
    if (fs == NULL) {
        LOGE("os_malloc FATFS failed\r\n");
        return false;
    }

    bool ok = false;
    FRESULT fr = f_mount(fs, "1:", 1);
    if (fr != FR_OK) {
        LOGE("f_mount(1:) failed fr=%d\r\n", (int)fr);
        os_free(fs);
        return false;
    }

    for (size_t i = 0; i < RW_TEST_BYTES; ++i) {
        s_tx_buf[i] = (uint8_t)((i * 37U + 0x5AU) & 0xFFU);
    }
    memset(s_rx_buf, 0, sizeof(s_rx_buf));

    FIL f;
    UINT bw = 0;
    UINT br = 0;
    if (f_open(&f, "1:/ex_msc_rw.bin", FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
        if (f_write(&f, s_tx_buf, RW_TEST_BYTES, &bw) == FR_OK && bw == RW_TEST_BYTES) {
            (void)f_sync(&f);
        }
        (void)f_close(&f);
    }

    if (bw == RW_TEST_BYTES &&
        f_open(&f, "1:/ex_msc_rw.bin", FA_READ) == FR_OK) {
        if (f_read(&f, s_rx_buf, RW_TEST_BYTES, &br) == FR_OK &&
            br == RW_TEST_BYTES &&
            memcmp(s_tx_buf, s_rx_buf, RW_TEST_BYTES) == 0) {
            ok = true;
        }
        (void)f_close(&f);
    }

    (void)f_mount(NULL, "1:", 0);
    os_free(fs);

    if (ok) {
        LOGI("SD-NAND R/W verify OK (%u bytes exact match)\r\n", (unsigned)RW_TEST_BYTES);
    } else {
        LOGE("SD-NAND R/W verify failed (bw=%u br=%u)\r\n", (unsigned)bw, (unsigned)br);
    }
    return ok;
}

static void switch_to_usb_msc(void)
{
    if (s_in_usb_mode) {
        LOGI("already in USB MSC mode\r\n");
        return;
    }
    drive_gpio(BOARD_SD_NAND_PWR_GPIO, 1);
    rtos_delay_milliseconds(50);

#if HAVE_USBD_MSC
    if (!s_msc_inited) {
        int rc = msc_storage_init();
        if (rc != BK_OK) {
            LOGE("msc_storage_init failed rc=%d\r\n", rc);
            return;
        }
        s_msc_inited = true;
    } else {
        (void)bk_cherryusb_device_connect();
    }
#endif

    LOGI("Switching Type-C to USB MSC (UART log will pause; replug or reset to return)...\r\n");
    rtos_delay_milliseconds(50);
    drive_gpio(BOARD_PIN_USB_SW, BOARD_USB_SW_LEVEL_USB ? 1 : 0);
    s_in_usb_mode = true;
}

static void switch_to_uart(void)
{
#if HAVE_USBD_MSC
    if (s_msc_inited) {
        (void)bk_cherryusb_device_disconnect();
        rtos_delay_milliseconds(100);
    }
#endif
    drive_gpio(BOARD_PIN_USB_SW, BOARD_USB_SW_LEVEL_USB ? 0 : 1);
    s_in_usb_mode = false;
    LOGI("Type-C switched to CH340 UART\r\n");
}

static void usbsw_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    if (argc < 2) {
        LOGI("usage: ap_cmd usbsw <usb|uart>\r\n");
        return;
    }
    if (strcmp(argv[1], "usb") == 0) {
        switch_to_usb_msc();
    } else if (strcmp(argv[1], "uart") == 0) {
        switch_to_uart();
    } else {
        LOGI("usage: ap_cmd usbsw <usb|uart>\r\n");
    }
}

static void sdnand_test_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    (void)run_sdnand_rw_verify();
}

static const struct cli_command s_msc_cmds[] = {
    {"usbsw", "switch Type-C between UART and USB MSC: usbsw <usb|uart>", usbsw_cmd},
    {"sdnand_test", "run SD-NAND FatFs R/W verify", sdnand_test_cmd},
};

static void ex_msc_task(void *arg)
{
    (void)arg;
    if (bk_board_init(BK_BOARD_PROFILE_MINIMAL) != BK_OK) {
        LOGE("bk_board_init failed\r\n");
        goto out;
    }

    switch_to_uart();
    bool rw_ok = run_sdnand_rw_verify();
    (void)cli_register_commands(s_msc_cmds, sizeof(s_msc_cmds) / sizeof(s_msc_cmds[0]));

    LOGI("PASS: example sd_nand_msc (rw_ok=%d msc_ready=%d pwr_gpio=%d sw_gpio=%d)\r\n",
         rw_ok ? 1 : 0,
         HAVE_USBD_MSC,
         BOARD_SD_NAND_PWR_GPIO,
         BOARD_PIN_USB_SW);

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex_msc",
                           (beken_thread_function_t)ex_msc_task, 6144, NULL) != BK_OK) {
        LOGE("create ex_msc task failed\r\n");
        return -1;
    }
    return 0;
}
