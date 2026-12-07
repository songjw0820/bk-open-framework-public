/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <bk_private/bk_cli.h>
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <driver/gpio.h>
#include "gpio_driver.h"

#include <components/bk_display.h>
#include <components/bk_display_bus.h>
#include <components/bk_frame_buffer.h>
#include <components/bk_lcd_panel.h>
#include "media_service.h"
#include "lvgl.h"
#include "lv_vendor.h"

#if CONFIG_TP
#include <driver/drv_tp.h>
#endif

extern const bk_display_dsi_panel_t lcd_device_jd9855_mipi_320x385;

#include "bk_board.h"
#include "bk_port_mem.h"
#include "qrcode.h"

#include <stdio.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("board_pins.h")
#include "board_pins.h"
#endif
#endif

#ifndef BOARD_PIN_PERIPH_3V3
#define BOARD_PIN_PERIPH_3V3 (-1)
#endif
#ifndef BOARD_LCD_PIN_RESET
#define BOARD_LCD_PIN_RESET (-1)
#endif
#ifndef BOARD_LCD_PIN_BACKLIGHT
#define BOARD_LCD_PIN_BACKLIGHT (-1)
#endif
#ifndef BOARD_LCD_BACKLIGHT_ACTIVE_LOW
#define BOARD_LCD_BACKLIGHT_ACTIVE_LOW 1
#endif

#define TAG "ex_qr"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define DISP_W 320
#define DISP_H 385
#define DISP_COMP_W ((DISP_W + 15) & ~15)
#define DISP_COMP_H ((DISP_H + 3) & ~3)

#define QR_CANVAS_SIZE 260
#define QR_QUIET_MODS  2

static bk_display_bus_handle_t s_dsi_bus = NULL;
static bk_avdk_lcd_panel_handle_t s_panel = NULL;
static bk_display_ctlr_handle_t s_dpu = NULL;

static lv_obj_t *s_qr_canvas = NULL;
static lv_obj_t *s_text_lbl = NULL;
static uint16_t *s_qr_buf = NULL;

static void lvgl_flush_cb(void *args, void *frame_buffer, int (*cb)(void *args))
{
    bk_display_ctlr_handle_t dpu = (args != NULL) ? *(bk_display_ctlr_handle_t *)args : NULL;
    if (dpu == NULL) {
        if (cb != NULL) {
            cb(frame_buffer);
        }
        return;
    }
    bk_display_flush(dpu, frame_buffer, cb);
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

static void render_qr_to_canvas(esp_qrcode_handle_t qrcode)
{
    if (qrcode == NULL || s_qr_buf == NULL || s_qr_canvas == NULL) {
        return;
    }

    int qr_size = esp_qrcode_get_size(qrcode);
    int total_mods = qr_size + 2 * QR_QUIET_MODS;
    int scale = QR_CANVAS_SIZE / total_mods;
    if (scale < 1) {
        scale = 1;
    }
    int qr_px = total_mods * scale;
    int offset = (QR_CANVAS_SIZE - qr_px) / 2;

    for (int i = 0; i < QR_CANVAS_SIZE * QR_CANVAS_SIZE; i++) {
        s_qr_buf[i] = 0xFFFFU;
    }

    for (int y = 0; y < qr_size; y++) {
        for (int x = 0; x < qr_size; x++) {
            if (!esp_qrcode_get_module(qrcode, x, y)) {
                continue;
            }
            int px0 = offset + (x + QR_QUIET_MODS) * scale;
            int py0 = offset + (y + QR_QUIET_MODS) * scale;
            for (int dy = 0; dy < scale; dy++) {
                int py = py0 + dy;
                if (py < 0 || py >= QR_CANVAS_SIZE) {
                    continue;
                }
                uint16_t *row = &s_qr_buf[py * QR_CANVAS_SIZE];
                for (int dx = 0; dx < scale; dx++) {
                    int px = px0 + dx;
                    if (px >= 0 && px < QR_CANVAS_SIZE) {
                        row[px] = 0x0000U;
                    }
                }
            }
        }
    }

    lv_obj_invalidate(s_qr_canvas);
    LOGI("QR rendered: modules=%d, scale=%d, px=%d\r\n", qr_size, scale, qr_px);
}

static esp_err_t show_qrcode(const char *text)
{
    if (text == NULL || text[0] == '\0' || s_qr_canvas == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func = render_qr_to_canvas;
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_MED;

    lv_vendor_disp_lock();
    esp_err_t err = esp_qrcode_generate(&cfg, text);
    if (err == ESP_OK && s_text_lbl != NULL) {
        lv_label_set_text(s_text_lbl, text);
    }
    lv_vendor_disp_unlock();

    return err;
}

static void build_qrcode_ui(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0B132B), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_obj_set_style_text_color(title, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_label_set_text(title, "BK7259 QR Code");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 14);

    s_qr_canvas = lv_canvas_create(scr);
    lv_canvas_set_buffer(s_qr_canvas, s_qr_buf, QR_CANVAS_SIZE, QR_CANVAS_SIZE, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_size(s_qr_canvas, QR_CANVAS_SIZE, QR_CANVAS_SIZE);
    lv_obj_align(s_qr_canvas, LV_ALIGN_CENTER, 0, -10);

    s_text_lbl = lv_label_create(scr);
    lv_obj_set_width(s_text_lbl, DISP_W - 24);
    lv_label_set_long_mode(s_text_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_text_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_text_lbl, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_font(s_text_lbl, &lv_font_montserrat_14, 0);
    lv_label_set_text(s_text_lbl, "");
    lv_obj_align(s_text_lbl, LV_ALIGN_BOTTOM_MID, 0, -18);
}

static void qr_cli_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    if (argc < 2) {
        LOGI("Usage: qr <text>\r\n");
        return;
    }

    char text[256] = {0};
    size_t pos = 0;
    for (int i = 1; i < argc && pos + 1 < sizeof(text); i++) {
        if (i > 1 && pos + 1 < sizeof(text)) {
            text[pos++] = ' ';
        }
        size_t alen = strlen(argv[i]);
        size_t copy = (pos + alen < sizeof(text)) ? alen : (sizeof(text) - 1 - pos);
        memcpy(text + pos, argv[i], copy);
        pos += copy;
    }
    text[pos] = '\0';

    esp_err_t err = show_qrcode(text);
    if (err == ESP_OK) {
        LOGI("qr updated: %s\r\n", text);
    } else {
        LOGE("qr update failed: %d\r\n", (int)err);
    }
}

static const struct cli_command s_qr_cmds[] = {
    {"qr", "display QR code: qr <text>", qr_cli_cmd},
};

static void ex_qrcode_task(void *arg)
{
    (void)arg;

    if (bk_board_init(BK_BOARD_PROFILE_ROBOT) != BK_OK) {
        LOGE("bk_board_init failed\r\n");
        goto out;
    }

    if (BOARD_LCD_PIN_RESET < 0) {
        LOGW("SKIP: BOARD_LCD_PIN_RESET not mapped on this board\r\n");
        goto out;
    }

    set_gpio_out(BOARD_PIN_PERIPH_3V3, true);
    media_service_init();
    bk_frame_buffer_init();

    if (bk_display_dsi_bus_new(&s_dsi_bus, NULL) != AVDK_ERR_OK) {
        LOGE("bk_display_dsi_bus_new failed\r\n");
        goto out;
    }

    bk_lcd_panel_config_t panel_cfg = {
        .reset_pin = (int8_t)BOARD_LCD_PIN_RESET,
    };
    if (bk_lcd_mipi_panel_new(s_dsi_bus, &panel_cfg,
                              &lcd_device_jd9855_mipi_320x385,
                              &s_panel) != AVDK_ERR_OK) {
        LOGE("bk_lcd_mipi_panel_new failed\r\n");
        goto out;
    }

    bk_display_dpu_config_t dpu_cfg = {
        .video.enable = true,
        .video.format = BK_PIXEL_FORMAT_ARGB8888,
        .video.decompress = true,
    };
    if (bk_display_dpu_ctlr_new(&s_dpu, s_panel, &dpu_cfg) != AVDK_ERR_OK ||
        bk_display_init(s_dpu) != AVDK_ERR_OK ||
        bk_display_open(s_dpu) != AVDK_ERR_OK) {
        LOGE("bk_display_dpu init/open failed\r\n");
        goto out;
    }

    set_gpio_out(BOARD_LCD_PIN_BACKLIGHT, BOARD_LCD_BACKLIGHT_ACTIVE_LOW ? false : true);

    s_qr_buf = (uint16_t *)bk_port_malloc(
        (size_t)QR_CANVAS_SIZE * (size_t)QR_CANVAS_SIZE * sizeof(uint16_t),
        BK_MEM_CAP_PSRAM,
        "qr_buf");
    if (s_qr_buf == NULL) {
        LOGE("alloc s_qr_buf failed\r\n");
        goto out;
    }

    const size_t fb_bytes = (size_t)DISP_COMP_W * (size_t)DISP_COMP_H;
    void *fb0 = bk_port_malloc(fb_bytes, BK_MEM_CAP_PSRAM_SLAB_CODED, "lv_fb0");
    void *fb1 = bk_port_malloc(fb_bytes, BK_MEM_CAP_PSRAM_SLAB_UNCODED, "lv_fb1");
    if (fb0 == NULL || fb1 == NULL) {
        LOGE("Slab framebuffer alloc failed (%p, %p)\r\n", fb0, fb1);
        goto out;
    }

    lv_vnd_config_t lv_cfg = {0};
    lv_cfg.width = DISP_W;
    lv_cfg.height = DISP_H;
    lv_cfg.render_mode = RENDER_PARTIAL_MODE;
    lv_cfg.rotation = ROTATE_90;
    lv_cfg.output_compress = true;
    lv_cfg.disp_width = DISP_COMP_W;
    lv_cfg.disp_height = DISP_COMP_H;
    lv_cfg.frame_buffer[0] = fb0;
    lv_cfg.frame_buffer[1] = fb1;
    lv_cfg.args = &s_dpu;
    lv_cfg.flush_cb = lvgl_flush_cb;
    lv_vendor_init(&lv_cfg);

    lv_vendor_disp_lock();
    build_qrcode_ui();
    lv_vendor_disp_unlock();

    lv_vendor_start();

    if (show_qrcode("WIFI:T:WPA;S:BK7259;P:12345678;;") != ESP_OK) {
        LOGE("initial show_qrcode failed\r\n");
        goto out;
    }

    (void)cli_register_commands(s_qr_cmds, sizeof(s_qr_cmds) / sizeof(s_qr_cmds[0]));
    LOGI("PASS: example qrcode_display\r\n");

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex_qr",
                           (beken_thread_function_t)ex_qrcode_task, 8192, NULL) != BK_OK) {
        LOGE("create ex_qr task failed\r\n");
        return -1;
    }

    return 0;
}
