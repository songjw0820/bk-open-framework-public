/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Wired Apple CarPlay bring-up app for BK7259_QFN128B_EVB_V1 + HX8399C (1080x1920).
 *
 * Phase 1 baseline:
 * - Brings up 4-lane MIPI DSI panel (hx8399c_mipi_1080x1920, 36 fps) via bk_display/DPU.
 * - Brings up USB_HS Host (VBUS GPIO32) with CherryUSB Apple multi-config hook & CDC-NCM.
 * - Runs bk_carplay session FSM with external auth provider slot (unbound -> AUTH_MISSING).
 * - Exposes AP CLI commands: `carplay status`, `carplay reset`, `carplay budget`.
 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <components/usb.h>
#include <components/usb_types.h>
#include <driver/gpio.h>
#include "gpio_driver.h"
#include <modules/pm.h>
#include "cli.h"

#include <components/bk_display.h>
#include <components/bk_display_bus.h>
#include <components/bk_frame_buffer.h>
#include <components/bk_lcd_panel.h>
#include "media_service.h"

#include <stdlib.h>
#include <string.h>

#include "bk_carplay.h"
#include "bk_carplay_airplay.h"
#include "bk_carplay_lockdown.h"
#include "bk_carplay_usbmux.h"
#include "bk_carplay_video_hw.h"
#include "lwip/netif.h"
#include "lwip/stats.h"
#include "lwip/ip6_addr.h"
#if CONFIG_L2_CACHE_ENABLE || CONFIG_DCACHE
#include "cache.h"
#endif

extern struct netif g_cdc_ncm_netif;

#if defined(__has_include)
#if __has_include("board_pins.h")
#include "board_pins.h"
#endif
#endif

#ifndef BOARD_LCD_PIN_RESET
#define BOARD_LCD_PIN_RESET (-1)
#endif
#ifndef BOARD_LCD_PIN_BACKLIGHT
#define BOARD_LCD_PIN_BACKLIGHT (-1)
#endif
#ifndef BOARD_LCD_BACKLIGHT_ACTIVE_LOW
#define BOARD_LCD_BACKLIGHT_ACTIVE_LOW 0
#endif

extern const bk_display_dsi_panel_t lcd_device_hx8399c_mipi_1080x1920;
extern void net_ipv4stack_init(void);

#define TAG "carplay"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

static bk_carplay_t *s_cp = NULL;
static bk_cp_config_t s_cp_cfg;
static bk_display_bus_handle_t s_dsi_bus = NULL;
static bk_avdk_lcd_panel_handle_t s_panel = NULL;
static bk_display_ctlr_handle_t s_dpu = NULL;
static bool s_display_ready = false;
static bool s_usb_ready = false;
static char s_lockdown_detail[48] = "IDLE";
static uint16_t s_carkit_port = 0;
static bool s_carkit_ssl = false;

static void on_carplay_state_change(bk_cp_state_t prev,
                                    bk_cp_state_t next,
                                    uint32_t generation,
                                    void *user_ctx)
{
    (void)user_ctx;
    LOGI("state %s -> %s (gen=%u)\r\n",
         bk_carplay_state_name(prev),
         bk_carplay_state_name(next),
         (unsigned)generation);
}

static void set_gpio_out(int gpio, bool high)
{
    if (gpio < 0) {
        return;
    }
    gpio_dev_unmap((gpio_id_t)gpio);
    bk_gpio_disable_pull((gpio_id_t)gpio);
    bk_gpio_enable_output((gpio_id_t)gpio);
    if (high) {
        bk_gpio_set_output_high((gpio_id_t)gpio);
    } else {
        bk_gpio_set_output_low((gpio_id_t)gpio);
    }
}

static void enable_lcd_power_rails(void)
{
    /* SCH-BK7259_QFN128B_12.3X12.3_EVB_V1.0 Sheet 3/5:
     * FPC1 VDDIO(1.8V) -> VOUT1V8 (AUXLDOS_SEL_1P8V), VCC(2.8V) -> VOUT2V8 (AUXLDOS_SEL_2P8V). */
    pm_auxldo_ctrl_cfg_t ldo_1p8 = {
        .ldo = AUXLDOS_SEL_1P8V,
        .out = PM_AUXLDO_1P8V_OUT_1P8V,
        .user = PM_AUXLDO_USER_DISPLAY,
        .state = PM_AUXLDO_ENABLE,
    };
    if (bk_pm_auxldo_ctrl_vote(&ldo_1p8) != BK_OK) {
        LOGW("AUXLDOS_SEL_1P8V enable failed\r\n");
    }

    pm_auxldo_ctrl_cfg_t ldo_2p8 = {
        .ldo = AUXLDOS_SEL_2P8V,
        .out = PM_AUXLDO_2P8V_OUT_2P8V,
        .user = PM_AUXLDO_USER_DISPLAY,
        .state = PM_AUXLDO_ENABLE,
    };
    if (bk_pm_auxldo_ctrl_vote(&ldo_2p8) != BK_OK) {
        LOGW("AUXLDOS_SEL_2P8V enable failed\r\n");
    }
    rtos_delay_milliseconds(5);
}

static int display_frame_free_cb(void *frame)
{
    if (frame != NULL) {
        bk_frame_buffer_free(frame);
    }
    return 0;
}

/* Standby black in linear RGB565 (matching proven HX8399C DPU path). */
static void flush_standby_black_frame(void)
{
    if (!s_display_ready || s_dpu == NULL) {
        return;
    }
    const uint32_t w = (uint32_t)s_cp_cfg.display.panel_w;
    const uint32_t h = (uint32_t)s_cp_cfg.display.panel_h;
    const uint32_t frame_bytes = w * h * 2U;
    uint8_t *fb = (uint8_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, frame_bytes);
    if (fb == NULL) {
        LOGE("standby FB alloc %uB failed\r\n", (unsigned)frame_bytes);
        return;
    }
    memset(fb, 0, frame_bytes);
#if CONFIG_L2_CACHE_ENABLE || CONFIG_DCACHE
    flush_dcache(fb, (long)frame_bytes);
#endif

    /* Guarantee linear RGB565 before flushing all-zero standby black so DPU never
     * interprets zeros as DEC_HV_SAMPLE compressed ARGB8888 (which shows solid green). */
    bk_display_pixel_format_config_t standby_fmt = {
        .format = BK_PIXEL_FORMAT_RGB565,
        .decompress = false,
    };
    (void)bk_display_pixel_format_set(s_dpu, &standby_fmt);

    avdk_err_t err = bk_display_flush(s_dpu, fb, display_frame_free_cb);
    if (err != AVDK_ERR_OK) {
        LOGE("bk_display_flush(standby) failed err=%d\r\n", (int)err);
        bk_frame_buffer_free(fb);
        return;
    }
    LOGI("flushed %ux%u RGB565 standby black (%u bytes)\r\n",
         (unsigned)w, (unsigned)h, (unsigned)frame_bytes);
}

static void init_display_hx8399c(void)
{
    enable_lcd_power_rails();
    media_service_init();
    bk_frame_buffer_init();

    if (bk_display_dsi_bus_new(&s_dsi_bus, NULL) != AVDK_ERR_OK) {
        LOGE("bk_display_dsi_bus_new failed\r\n");
        return;
    }

    bk_lcd_panel_config_t panel_cfg = {
        .reset_pin = (int8_t)BOARD_LCD_PIN_RESET,
    };
    if (bk_lcd_mipi_panel_new(s_dsi_bus, &panel_cfg,
                              &lcd_device_hx8399c_mipi_1080x1920,
                              &s_panel) != AVDK_ERR_OK) {
        LOGE("bk_lcd_mipi_panel_new(hx8399c_mipi_1080x1920) failed\r\n");
        (void)bk_display_bus_delete(s_dsi_bus);
        s_dsi_bus = NULL;
        return;
    }

    /* Use linear RGB565 (decompress=false): proven on HX8399C 1080x1920. */
    bk_display_dpu_config_t dpu_cfg = {
        .video.enable = true,
        .video.format = BK_PIXEL_FORMAT_RGB565,
        .video.decompress = false,
    };
    if (bk_display_dpu_ctlr_new(&s_dpu, s_panel, &dpu_cfg) != AVDK_ERR_OK ||
        bk_display_init(s_dpu) != AVDK_ERR_OK ||
        bk_display_open(s_dpu) != AVDK_ERR_OK) {
        LOGE("bk_display_dpu init/open failed\r\n");
        if (s_dpu != NULL) {
            (void)bk_display_delete(s_dpu);
            s_dpu = NULL;
        }
        (void)bk_lcd_panel_delete(s_panel);
        s_panel = NULL;
        (void)bk_display_bus_delete(s_dsi_bus);
        s_dsi_bus = NULL;
        return;
    }

    if (BOARD_LCD_PIN_BACKLIGHT >= 0) {
        gpio_id_t bl = (gpio_id_t)BOARD_LCD_PIN_BACKLIGHT;
        gpio_dev_unmap(bl);
        bk_gpio_enable_output(bl);
        bk_gpio_pull_up(bl);
        bk_gpio_set_capacity(bl, GPIO_DRIVER_CAPACITY_3);
        if (BOARD_LCD_BACKLIGHT_ACTIVE_LOW) {
            bk_gpio_set_output_low(bl);
        } else {
            bk_gpio_set_output_high(bl);
        }
    }
    s_display_ready = true;
    LOGI("HX8399C 1080x1920 4-lane MIPI-DSI ready (reset_pin=%d bl_pin=%d)\r\n",
         (int)BOARD_LCD_PIN_RESET, (int)BOARD_LCD_PIN_BACKLIGHT);
    flush_standby_black_frame();
}

#define CP_MUX_GEN_MAP_CAP 8U

static struct {
    uint32_t mux_gen;
    uint32_t session_gen;
} s_mux_gen_map[CP_MUX_GEN_MAP_CAP];
static size_t s_mux_gen_map_pos = 0U;
static volatile uint32_t s_attach_session_gen = 0U;
static volatile uint32_t s_deferred_lockdown_gen = 0U;
static volatile uint32_t s_session_gen = 0U;
static volatile bool s_first_frame_seen = false;

static void bind_mux_session_gen(uint32_t mux_gen, uint32_t session_gen)
{
    if (mux_gen == 0U || session_gen == 0U) {
        return;
    }
    for (size_t i = 0U; i < CP_MUX_GEN_MAP_CAP; ++i) {
        if (s_mux_gen_map[i].mux_gen == mux_gen) {
            s_mux_gen_map[i].session_gen = session_gen;
            return;
        }
    }
    s_mux_gen_map[s_mux_gen_map_pos].mux_gen = mux_gen;
    s_mux_gen_map[s_mux_gen_map_pos].session_gen = session_gen;
    s_mux_gen_map_pos = (s_mux_gen_map_pos + 1U) % CP_MUX_GEN_MAP_CAP;
}

static uint32_t resolve_session_gen(uint32_t mux_gen)
{
    if (mux_gen == 0U) {
        return 0U;
    }
    for (size_t i = 0U; i < CP_MUX_GEN_MAP_CAP; ++i) {
        if (s_mux_gen_map[i].mux_gen == mux_gen) {
            return s_mux_gen_map[i].session_gen;
        }
    }
    return 0U;
}

static void try_advance_streaming(void)
{
    uint32_t session_gen = s_session_gen;
    if (s_cp == NULL || session_gen == 0U || !s_first_frame_seen) {
        return;
    }
    (void)bk_carplay_advance_state(s_cp, session_gen, BK_CP_STATE_STREAMING);
}

static void on_first_video_frame(void *ctx)
{
    (void)ctx;
    s_first_frame_seen = true;
    try_advance_streaming();
}

static void on_usb_apple_attach(uint16_t vid,
                                uint16_t pid,
                                const uint8_t *raw_config_desc,
                                size_t raw_config_len,
                                void *ctx)
{
    (void)ctx;
    if (s_cp == NULL) {
        return;
    }
    uint32_t gen = 0;
    bk_err_t err = bk_carplay_on_usb_attach(s_cp, vid, pid, raw_config_desc, raw_config_len, &gen);
    if (err == BK_OK && gen != 0U) {
        s_attach_session_gen = gen;
    }
    LOGI("USB attach vid=0x%04x pid=0x%04x cfg_len=%u gen=%u err=%d\r\n",
         (unsigned)vid, (unsigned)pid, (unsigned)raw_config_len, (unsigned)gen, (int)err);
}

static void on_lockdown_event(bk_cp_lockdown_evt_t evt,
                              uint32_t generation,
                              uint16_t carkit_port,
                              bool carkit_ssl,
                              const char *detail,
                              void *ctx)
{
    (void)ctx;
    if (s_cp == NULL) {
        return;
    }
    uint32_t session_gen = resolve_session_gen(generation);
    if (detail != NULL) {
        snprintf(s_lockdown_detail, sizeof(s_lockdown_detail), "%s", detail);
    }
    switch (evt) {
    case BK_CP_LOCKDOWN_EVT_TRUST_PENDING:
        (void)bk_carplay_advance_state(s_cp, session_gen, BK_CP_STATE_TRUST_PENDING);
        LOGW("Lockdown waiting for user Trust on iPhone (%s)\r\n", detail ? detail : "");
        break;
    case BK_CP_LOCKDOWN_EVT_PAIRED:
        LOGI("Lockdown paired with iPhone (%s)\r\n", detail ? detail : "");
        break;
    case BK_CP_LOCKDOWN_EVT_TLS_READY:
        (void)bk_carplay_advance_state(s_cp, session_gen, BK_CP_STATE_LOCKDOWN);
        LOGI("Lockdown TLS 1.2 session verified (%s)\r\n", detail ? detail : "");
        break;
    case BK_CP_LOCKDOWN_EVT_CARKIT_READY:
        s_carkit_port = carkit_port;
        s_carkit_ssl = carkit_ssl;
        (void)bk_carplay_advance_state(s_cp, session_gen, BK_CP_STATE_IAP2_AUTH);
        LOGI("CarKit service connected port=%u ssl=%d (%s)\r\n",
             (unsigned)carkit_port, carkit_ssl ? 1 : 0, detail ? detail : "");
        break;
    case BK_CP_LOCKDOWN_EVT_ERROR:
        LOGE("Lockdown error: %s\r\n", detail ? detail : "unknown");
        (void)bk_carplay_report_fault(s_cp, session_gen);
        break;
    }
}

static void on_iap2_event(bk_cp_iap2_evt_t evt, uint32_t generation, const char *detail, void *ctx)
{
    (void)ctx;
    if (detail != NULL) {
        snprintf(s_lockdown_detail, sizeof(s_lockdown_detail), "IAP2:%s", detail);
    }
    uint32_t session_gen = resolve_session_gen(generation);
    LOGI("iAP2 evt=%d mux_gen=%u sess_gen=%u (%s)\r\n",
         (int)evt, (unsigned)generation, (unsigned)session_gen, detail ? detail : "");
    if (s_cp == NULL) {
        return;
    }
    if (evt == BK_CP_IAP2_EVT_AUTHENTICATED) {
        (void)bk_carplay_report_auth_result(s_cp, session_gen, true);
    } else if (evt == BK_CP_IAP2_EVT_AUTH_REJECTED) {
        (void)bk_carplay_report_auth_result(s_cp, session_gen, false);
    } else if (evt == BK_CP_IAP2_EVT_SESSION_STARTED) {
        s_session_gen = session_gen;
        (void)bk_carplay_advance_state(s_cp, session_gen, BK_CP_STATE_SESSION);
        try_advance_streaming();
    } else if (evt == BK_CP_IAP2_EVT_CARPLAY_AVAILABLE) {
        /* Late fallback if early NCM-time RTSP bind did not finish. */
        bk_cp_airplay_full_request_start();
    }
}

static void on_airplay_boot_ready(void *ctx)
{
    (void)ctx;
    uint32_t gen = s_deferred_lockdown_gen;
    if (gen == 0U) {
        return;
    }
    s_deferred_lockdown_gen = 0U;
    /* Match working cast path: accept must be live before 0x4301 (SO_RCVTIMEO
     * already set at NCM-LL prebind — safe during subsequent TLS). */
    if (bk_cp_airplay_full_start_accept() != BK_OK) {
        LOGW("RTSP accept arm before TLS failed\r\n");
    }
    LOGI("AirPlay NCM-LL listen+accept ready; starting Lockdown/TLS (gen=%u)\r\n",
         (unsigned)gen);
    (void)bk_carplay_lockdown_start(gen);
}

static volatile bool s_standby_task_running = false;

static void standby_black_task(void *arg)
{
    (void)arg;
    /* Run on a fresh 4KB stack (CherryUSB's usbh_psc stack overflows inside
     * dpu_frame_commit -> viv_layer_commit after ARGB8888->RGB565 format switch). */
    bk_cp_video_hw_deinit();
    flush_standby_black_frame();
    s_standby_task_running = false;
    rtos_delete_thread(NULL);
}

static void schedule_standby_black_frame(void)
{
    if (s_standby_task_running) {
        return;
    }
    s_standby_task_running = true;
    beken_thread_t th = NULL;
    if (rtos_create_thread(&th, BEKEN_DEFAULT_WORKER_PRIORITY, "cp_standby",
                           (beken_thread_function_t)standby_black_task, 4096, NULL) != BK_OK) {
        s_standby_task_running = false;
        LOGW("create cp_standby task failed\r\n");
    }
}

static void on_usbmux_event(bool connected, bool lockdown_ok, void *ctx)
{
    (void)ctx;
    if (s_cp == NULL) {
        return;
    }
    if (!connected) {
        s_carkit_port = 0;
        s_carkit_ssl = false;
        s_deferred_lockdown_gen = 0;
        s_attach_session_gen = 0U;
        s_session_gen = 0U;
        s_first_frame_seen = false;
        snprintf(s_lockdown_detail, sizeof(s_lockdown_detail), "DETACHED");
        if (bk_cp_airplay_full_stop() != BK_OK) {
            LOGW("AirPlay stop left cp_ap_boot running\r\n");
        }
        schedule_standby_black_frame();
        (void)bk_carplay_on_usb_detach(s_cp);
        return;
    }
    uint32_t mux_gen = bk_cp_mux_generation();
    if (mux_gen != 0U && s_attach_session_gen != 0U) {
        bind_mux_session_gen(mux_gen, s_attach_session_gen);
    }
    if (lockdown_ok) {
        bk_cp_status_t st;
        int ncm_if = 3;
        if (bk_carplay_get_status(s_cp, &st) == BK_OK && st.usb_eps_valid && st.usb_eps.has_ncm) {
            ncm_if = (int)st.usb_eps.ncm.control_intf;
        }
#if defined(BK_OF_CARPLAY_HAS_AUTH_SW)
        const bk_cp_auth_provider_t *iap2_auth = bk_carplay_auth_sw_get();
#else
        const bk_cp_auth_provider_t *iap2_auth = NULL;
#endif
        bk_carplay_lockdown_set_iap2_cfg(ncm_if, iap2_auth, on_iap2_event, NULL);
        snprintf(s_lockdown_detail, sizeof(s_lockdown_detail), "QUERY_OK");
        LOGI("Lockdown QueryType VERIFIED; binding AirPlay to NCM LL before TLS (ncm_if=%d)...\r\n", ncm_if);
        /* Sequence: boot task NCM-LL prebind + RTSP listen, THEN lockdown TLS.
         * Socket ops on USBMUX thread or during/after TLS hang on BK7259. */
        s_deferred_lockdown_gen = mux_gen;
        if (bk_cp_airplay_full_is_running(NULL)) {
            on_airplay_boot_ready(NULL);
        } else {
            bk_cp_airplay_full_request_start();
        }
    }
}

static void init_usb_host(void)
{
    bk_cp_airplay_full_set_boot_ready_cb(on_airplay_boot_ready, NULL);
    bk_cp_airplay_set_first_frame_cb(on_first_video_frame, NULL);
    bk_carplay_usb_set_attach_cb(on_usb_apple_attach, NULL);
    bk_carplay_usbmux_set_event_cb(on_usbmux_event, NULL);
    bk_carplay_lockdown_set_cb(on_lockdown_event, NULL);

    /* Enable USB-A VBUS on BK7259_QFN128B_EVB_V1 (GPIO32 active high). */
    if ((int)s_cp_cfg.usb_vbus_gpio != CONFIG_USB_VBAT_CONTROL_GPIO_ID) {
        LOGW("USB VBUS GPIO mismatch: cfg=%u defconfig=%d\r\n",
             (unsigned)s_cp_cfg.usb_vbus_gpio, (int)CONFIG_USB_VBAT_CONTROL_GPIO_ID);
    }
    set_gpio_out((int)s_cp_cfg.usb_vbus_gpio, true);

    if (bk_usb_power_ops(s_cp_cfg.usb_vbus_gpio, true) != BK_OK) {
        LOGW("bk_usb_power_ops returned non-OK (GPIO%u already driven high)\r\n",
             (unsigned)s_cp_cfg.usb_vbus_gpio);
    }
    if (bk_usb_open(USB_HOST_MODE) != BK_OK) {
        LOGE("bk_usb_open(USB_HOST_MODE) failed\r\n");
        return;
    }
    s_usb_ready = true;
    LOGI("USB_HS Host ready (Apple 0x52 multi-config + CDC-NCM IPv6 enabled)\r\n");
}

static void cli_carplay_cmd(char *pcWriteBuffer, int xWriteBufferLen, int argc, char **argv)
{
    (void)pcWriteBuffer;
    (void)xWriteBufferLen;

    const char *sub = (argc >= 2) ? argv[1] : "status";
    if (strcmp(sub, "reset") == 0) {
        bk_carplay_usb_reset_mode_retry();
        if (s_cp != NULL) {
            (void)bk_carplay_on_usb_detach(s_cp);
            LOGI("session reset to DETACHED (mode-switch retry cleared)\r\n");
        }
        return;
    }

    bk_cp_status_t st;
    memset(&st, 0, sizeof(st));
    if (s_cp != NULL) {
        (void)bk_carplay_get_status(s_cp, &st);
    }

    if (strcmp(sub, "airplay") == 0) {
        bk_cp_airplay_status_t ast;
        bk_cp_airplay_get_status(&ast);
        LOGI("airplay running=%d port=%u conns=%u reqs=%u ipv6=%s\r\n",
             ast.running ? 1 : 0,
             (unsigned)ast.bound_port,
             (unsigned)ast.connections,
             (unsigned)ast.requests,
             ast.ipv6_addr[0] ? ast.ipv6_addr : "none");
        return;
    }

    if (strcmp(sub, "touch") == 0) {
        bk_cp_touch_probe_t tp;
        bk_err_t terr = bk_cp_touch_probe_i2c(&s_cp_cfg.display, &tp);
        LOGI("touch err=%d detected=%d chip=%s addr=0x%02x touching=%d raw=(%u,%u) cp=(%u,%u)\r\n",
             (int)terr, tp.detected ? 1 : 0, tp.chip_name, (unsigned)tp.i2c_addr,
             tp.touching ? 1 : 0, (unsigned)tp.raw_x, (unsigned)tp.raw_y,
             (unsigned)tp.cp_x, (unsigned)tp.cp_y);
        return;
    }

    if (strcmp(sub, "tap") == 0) {
        uint16_t px = (argc >= 3) ? (uint16_t)strtoul(argv[2], NULL, 0) : (uint16_t)(s_cp_cfg.display.panel_w / 2U);
        uint16_t py = (argc >= 4) ? (uint16_t)strtoul(argv[3], NULL, 0) : (uint16_t)(s_cp_cfg.display.panel_h / 2U);
        uint16_t cx = 0U, cy = 0U;
        bk_err_t ed = bk_cp_touch_inject(&s_cp_cfg.display, true, px, py, &cx, &cy);
        rtos_delay_milliseconds(60);
        bk_err_t eu = bk_cp_touch_inject(&s_cp_cfg.display, false, px, py, NULL, NULL);
        LOGI("tap panel=(%u,%u) cp=(%u,%u) down=%d up=%d\r\n",
             (unsigned)px, (unsigned)py, (unsigned)cx, (unsigned)cy, (int)ed, (int)eu);
        return;
    }

    if (strcmp(sub, "swipe") == 0) {
        if (argc < 6) {
            LOGI("usage: carplay swipe <x1> <y1> <x2> <y2> [steps]\r\n");
            return;
        }
        int32_t x1 = (int32_t)strtol(argv[2], NULL, 0);
        int32_t y1 = (int32_t)strtol(argv[3], NULL, 0);
        int32_t x2 = (int32_t)strtol(argv[4], NULL, 0);
        int32_t y2 = (int32_t)strtol(argv[5], NULL, 0);
        uint32_t steps = (argc >= 7) ? (uint32_t)strtoul(argv[6], NULL, 0) : 10U;
        if (steps < 2U) steps = 2U;
        if (steps > 30U) steps = 30U;
        uint16_t cx0 = 0U, cy0 = 0U, cx1 = 0U, cy1 = 0U;
        bk_err_t err = BK_OK;
        for (uint32_t i = 0U; i <= steps; ++i) {
            uint16_t px = (uint16_t)(x1 + ((x2 - x1) * (int32_t)i) / (int32_t)steps);
            uint16_t py = (uint16_t)(y1 + ((y2 - y1) * (int32_t)i) / (int32_t)steps);
            err = bk_cp_touch_inject(&s_cp_cfg.display, true, px, py,
                                     (i == 0U) ? &cx0 : &cx1,
                                     (i == 0U) ? &cy0 : &cy1);
            if (err != BK_OK) {
                break;
            }
            rtos_delay_milliseconds(20);
        }
        bk_err_t eu = bk_cp_touch_inject(&s_cp_cfg.display, false, (uint16_t)x2, (uint16_t)y2, NULL, NULL);
        LOGI("swipe (%ld,%ld)->(%ld,%ld) cp=(%u,%u)->(%u,%u) steps=%u err=%d up=%d\r\n",
             (long)x1, (long)y1, (long)x2, (long)y2,
             (unsigned)cx0, (unsigned)cy0, (unsigned)cx1, (unsigned)cy1,
             (unsigned)steps, (int)err, (int)eu);
        return;
    }

    if (strcmp(sub, "vtest") == 0) {
        if (!s_display_ready || s_dpu == NULL) {
            LOGE("display not ready for vtest\r\n");
            return;
        }
        bk_err_t verr = bk_cp_video_hw_run_selftest(s_dpu,
                                                    s_cp_cfg.display.panel_w,
                                                    s_cp_cfg.display.panel_h);
        LOGI("vtest result err=%d\r\n", (int)verr);
        return;
    }

    if (strcmp(sub, "net") == 0) {
        struct netif *n = &g_cdc_ncm_netif;
        LOGI("ncm_netif up=%d link=%d mac=%02x:%02x:%02x:%02x:%02x:%02x\r\n",
             netif_is_up(n) ? 1 : 0,
             netif_is_link_up(n) ? 1 : 0,
             n->hwaddr[0], n->hwaddr[1], n->hwaddr[2],
             n->hwaddr[3], n->hwaddr[4], n->hwaddr[5]);
#if LWIP_IPV6
        LOGI("ncm_ipv6[0]=%s state=0x%02x\r\n",
             ip6addr_ntoa(netif_ip6_addr(n, 0)),
             (unsigned)netif_ip6_addr_state(n, 0));
#endif
#if LWIP_STATS
        LOGI("lwip link(rx=%u tx=%u drop=%u) ip6(rx=%u tx=%u drop=%u) icmp6(rx=%u tx=%u) tcp(rx=%u tx=%u)\r\n",
             (unsigned)lwip_stats.link.recv, (unsigned)lwip_stats.link.xmit, (unsigned)lwip_stats.link.drop,
             (unsigned)lwip_stats.ip6.recv, (unsigned)lwip_stats.ip6.xmit, (unsigned)lwip_stats.ip6.drop,
             (unsigned)lwip_stats.icmp6.recv, (unsigned)lwip_stats.icmp6.xmit,
             (unsigned)lwip_stats.tcp.recv, (unsigned)lwip_stats.tcp.xmit);
#endif
        return;
    }

    if (strcmp(sub, "usb") == 0) {
        LOGI("usb=%s usbmux=%d lockdown=%d attach=%u detach=%u mode_retries=%u eps_valid=%d\r\n",
             s_usb_ready ? "READY" : "OFF",
             bk_carplay_usbmux_is_connected() ? 1 : 0,
             bk_carplay_usbmux_is_lockdown_ok() ? 1 : 0,
             (unsigned)st.attach_count,
             (unsigned)st.detach_count,
             (unsigned)st.mode_switch_attempts,
             st.usb_eps_valid ? 1 : 0);
        if (st.usb_eps_valid) {
            LOGI("cfg=%u USBMUX(if=%u in=0x%02x out=0x%02x) NCM(ctrl=%u data=%u/%u in=0x%02x out=0x%02x)\r\n",
                 (unsigned)st.usb_eps.config_value,
                 (unsigned)st.usb_eps.usbmux.intf,
                 (unsigned)st.usb_eps.usbmux.ep_in,
                 (unsigned)st.usb_eps.usbmux.ep_out,
                 (unsigned)st.usb_eps.ncm.control_intf,
                 (unsigned)st.usb_eps.ncm.data_intf,
                 (unsigned)st.usb_eps.ncm.data_alt,
                 (unsigned)st.usb_eps.ncm.ep_in,
                 (unsigned)st.usb_eps.ncm.ep_out);
        }
        return;
    }

    bk_cp_viewport_t vp;
    bk_cp_psram_budget_t budget;
    (void)bk_cp_display_compute_viewport(&s_cp_cfg.display, &vp);
    bk_cp_display_estimate_psram(&s_cp_cfg.display, 3U, BK_CP_VIDEO_STREAM_BUDGET_BYTES, &budget);

    if (strcmp(sub, "budget") == 0) {
        LOGI("fb=%uKB(x2=%uKB) vpu_dpb=%uKB stream=%uKB total=%uKB fits16MB=%d\r\n",
             (unsigned)(budget.display_fb_bytes / 1024U),
             (unsigned)(budget.display_total_bytes / 1024U),
             (unsigned)(budget.vpu_dpb_bytes / 1024U),
             (unsigned)(budget.stream_queue_bytes / 1024U),
             (unsigned)(budget.total_estimated_bytes / 1024U),
             budget.fits_16mb_psram ? 1 : 0);
        return;
    }

    LOGI("state=%s auth=%s gen=%u display=%s usb=%s ld=%s(run=%d) carkit=%u(ssl=%d)\r\n",
         bk_carplay_state_name(st.state),
         bk_carplay_auth_status_name(st.auth_status),
         (unsigned)st.generation,
         s_display_ready ? "READY" : "OFF",
         s_usb_ready ? "READY" : "OFF",
         s_lockdown_detail,
         bk_carplay_lockdown_is_running() ? 1 : 0,
         (unsigned)s_carkit_port,
         s_carkit_ssl ? 1 : 0);
    LOGI("panel=%ux%u rot=%d -> logical=%ux%u stream=%ux%u@%ufps psram_est=%uKB fits16MB=%d\r\n",
         (unsigned)s_cp_cfg.display.panel_w,
         (unsigned)s_cp_cfg.display.panel_h,
         (int)s_cp_cfg.display.rotation,
         (unsigned)vp.logical_w,
         (unsigned)vp.logical_h,
         (unsigned)s_cp_cfg.display.stream_w,
         (unsigned)s_cp_cfg.display.stream_h,
         (unsigned)s_cp_cfg.display.target_fps,
         (unsigned)(budget.total_estimated_bytes / 1024U),
         budget.fits_16mb_psram ? 1 : 0);
    bk_cp_video_hw_stats_t vst;
    bk_cp_video_hw_get_stats(&vst);
    LOGI("vhw init=%d dec=%u ren=%u dec_ms=%u gpu_ms=%u derr=%u gerr=%u\r\n",
         vst.initialized ? 1 : 0, (unsigned)vst.frames_decoded, (unsigned)vst.frames_rendered,
         (unsigned)vst.last_decode_ms, (unsigned)vst.last_gpu_ms,
         (unsigned)vst.decode_errors, (unsigned)vst.gpu_errors);
}

static const struct cli_command s_carplay_cli_cmds[] = {
    { "carplay", "carplay [status|usb|net|touch|airplay|budget|reset|vtest]", cli_carplay_cmd },
};

static void carplay_boot_task(void *arg)
{
    (void)arg;

#if defined(BK_OF_CARPLAY_HAS_AUTH_SW)
    bk_carplay_auth_sw_init();
#endif
    net_ipv4stack_init();

    /* One listen socket for the whole boot — creating another during QueryType
     * races Lockdown TLS and hangs lwip_socket on BK7259. */
    if (bk_cp_airplay_full_prebind() != BK_OK) {
        LOGW("AirPlay RTSP prebind failed\r\n");
    }

    bk_carplay_config_default_hx8399c(&s_cp_cfg);
#if defined(CONFIG_TAB5_VIDEO_PROFILE_HEIGHT) && (CONFIG_TAB5_VIDEO_PROFILE_HEIGHT == 1024)
    /* Portrait 576x1024 CarPlay stream: native 0-deg scan on HX8399C (no 90-deg rotate). */
    s_cp_cfg.display.stream_w = 576U;
    s_cp_cfg.display.stream_h = 1024U;
    s_cp_cfg.display.rotation = BK_CP_ROTATE_0;
#endif
    s_cp_cfg.on_state_change = on_carplay_state_change;
    if (bk_carplay_create(&s_cp_cfg, &s_cp) != BK_OK) {
        LOGE("bk_carplay_create failed\r\n");
        goto out;
    }
#if defined(BK_OF_CARPLAY_HAS_AUTH_SW)
    const bk_cp_auth_provider_t *auth = bk_carplay_auth_sw_get();
    bk_cp_airplay_set_auth_provider(auth);
    if (bk_carplay_set_auth_provider(s_cp, auth) != BK_OK) {
        LOGW("bk_carplay_set_auth_provider failed; session FSM stays AUTH_MISSING\r\n");
    }
#else
    /* Production / prebuilt builds do not embed development MFi test keys.
     * Inject a hardware MFi coprocessor provider via bk_carplay_set_auth_provider()
     * and bk_cp_airplay_set_auth_provider(). */
    LOGI("No embedded SW test auth; waiting for external MFi auth provider\r\n");
#endif

    init_display_hx8399c();
    if (s_display_ready && s_dpu != NULL) {
        bk_cp_airplay_set_display(s_dpu, s_cp_cfg.display.panel_w, s_cp_cfg.display.panel_h);
    }
    if (bk_cp_touch_service_start(&s_cp_cfg.display) != BK_OK) {
        LOGW("touch service start failed (probe via 'carplay touch')\r\n");
    }
    init_usb_host();

    int cli_rc = cli_register_commands(s_carplay_cli_cmds,
                                       sizeof(s_carplay_cli_cmds) / sizeof(s_carplay_cli_cmds[0]));
    if (cli_rc != 0) {
        LOGW("cli_register_commands(carplay) failed rc=%d\r\n", cli_rc);
    }

    LOGI("CarPlay Phase-1 ready (auth provider=software MFi)\r\n");

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "carplay_boot",
                           (beken_thread_function_t)carplay_boot_task, 8192, NULL) != BK_OK) {
        LOGE("create carplay_boot task failed\r\n");
        return -1;
    }
    return 0;
}
