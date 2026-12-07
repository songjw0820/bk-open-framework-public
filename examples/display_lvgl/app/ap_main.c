/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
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
#include "bk_robot_face.h"
#include "bk_ui_core.h"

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

#define TAG "ex_disp"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define DISP_W 320
#define DISP_H 385
#define DISP_COMP_W ((DISP_W + 15) & ~15)
#define DISP_COMP_H ((DISP_H + 3) & ~3)

static bk_display_bus_handle_t s_dsi_bus = NULL;
static bk_avdk_lcd_panel_handle_t s_panel = NULL;
static bk_display_ctlr_handle_t s_dpu = NULL;
static bk_ui_core_handle_t s_ui_core = NULL;

static lv_obj_t *s_eye_l = NULL;
static lv_obj_t *s_eye_r = NULL;
static lv_obj_t *s_mouth = NULL;
static lv_obj_t *s_status_lbl = NULL;

static const bk_robot_emotion_t k_emotions[] = {
    BK_ROBOT_EMOTION_NEUTRAL,
    BK_ROBOT_EMOTION_HAPPY,
    BK_ROBOT_EMOTION_THINKING,
    BK_ROBOT_EMOTION_SPEAKING,
};
static const char *k_emotion_names[] = {
    "NEUTRAL",
    "HAPPY",
    "THINKING",
    "SPEAKING",
};
static size_t s_emotion_idx = 0;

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

static void btn_emotion_cb(lv_event_t *e)
{
    (void)e;
    s_emotion_idx = (s_emotion_idx + 1U) % (sizeof(k_emotions) / sizeof(k_emotions[0]));
    (void)bk_robot_face_set_emotion(s_ui_core, k_emotions[s_emotion_idx]);
    if (s_status_lbl != NULL) {
        lv_label_set_text_fmt(s_status_lbl, "BK-Open-Framework | %s", k_emotion_names[s_emotion_idx]);
    }
}

static void build_robot_face_ui(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0B132B), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    s_eye_l = lv_obj_create(scr);
    lv_obj_set_size(s_eye_l, 54, 72);
    lv_obj_set_style_radius(s_eye_l, 22, 0);
    lv_obj_set_style_bg_color(s_eye_l, lv_color_hex(0x5BC0BE), 0);
    lv_obj_set_style_border_width(s_eye_l, 0, 0);
    lv_obj_align(s_eye_l, LV_ALIGN_CENTER, -65, -30);

    s_eye_r = lv_obj_create(scr);
    lv_obj_set_size(s_eye_r, 54, 72);
    lv_obj_set_style_radius(s_eye_r, 22, 0);
    lv_obj_set_style_bg_color(s_eye_r, lv_color_hex(0x5BC0BE), 0);
    lv_obj_set_style_border_width(s_eye_r, 0, 0);
    lv_obj_align(s_eye_r, LV_ALIGN_CENTER, 65, -30);

    s_mouth = lv_obj_create(scr);
    lv_obj_set_size(s_mouth, 84, 18);
    lv_obj_set_style_radius(s_mouth, 9, 0);
    lv_obj_set_style_bg_color(s_mouth, lv_color_hex(0x6FFFE9), 0);
    lv_obj_set_style_border_width(s_mouth, 0, 0);
    lv_obj_align(s_mouth, LV_ALIGN_CENTER, 0, 52);

    s_status_lbl = lv_label_create(scr);
    lv_obj_set_style_text_color(s_status_lbl, lv_color_hex(0xE0FBFC), 0);
    lv_label_set_text_fmt(s_status_lbl, "BK-Open-Framework | %s", k_emotion_names[s_emotion_idx]);
    lv_obj_align(s_status_lbl, LV_ALIGN_TOP_MID, 0, 14);

    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_set_size(btn, 160, 40);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_add_event_cb(btn, btn_emotion_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *btn_lbl = lv_label_create(btn);
    lv_label_set_text(btn_lbl, "Next Emotion");
    lv_obj_center(btn_lbl);
}

static void display_task(void *arg)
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

#if CONFIG_TP
    drv_tp_open(DISP_W, DISP_H, TP_MIRROR_NONE);
#endif

    (void)bk_ui_core_create(&s_ui_core);

    lv_vendor_disp_lock();
    build_robot_face_ui();
    lv_vendor_disp_unlock();
    lv_vendor_start();

    LOGI("PASS: example display_lvgl (%dx%d MIPI DSI + LVGL v9 + bk_robot_face)\r\n",
         DISP_W, DISP_H);

    uint64_t tick_ms = 0;
    while (true) {
        bk_robot_face_frame_t frame = {0};
        bool speaking = (k_emotions[s_emotion_idx] == BK_ROBOT_EMOTION_SPEAKING);
        (void)bk_robot_face_tick_ms(s_ui_core, tick_ms, speaking, &frame);

        lv_vendor_disp_lock();
        if (s_eye_l != NULL && s_eye_r != NULL && s_mouth != NULL) {
            int32_t eye_h = 10 + ((int32_t)frame.left_eye_open_pct * 62) / 100;
            int32_t mouth_h = 8 + ((int32_t)frame.mouth_open_pct * 36) / 100;
            lv_obj_set_height(s_eye_l, eye_h);
            lv_obj_set_height(s_eye_r, eye_h);
            lv_obj_set_height(s_mouth, mouth_h);
        }
        lv_vendor_disp_unlock();

        rtos_delay_milliseconds(50);
        tick_ms += 50;
        if ((tick_ms % 5000U) == 0U) {
            lv_vendor_disp_lock();
            btn_emotion_cb(NULL);
            lv_vendor_disp_unlock();
        }
    }

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex_disp",
                           (beken_thread_function_t)display_task, 8192, NULL) != BK_OK) {
        LOGE("create ex_disp task failed\r\n");
        return -1;
    }
    return 0;
}
