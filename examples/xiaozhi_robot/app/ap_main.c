/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <bk_private/bk_cli.h>
#include <components/system.h>
#include <os/os.h>
#include "FreeRTOS.h"
#include <components/log.h>
#include <components/netif.h>
#include <driver/gpio.h>
#include "gpio_driver.h"
#include <modules/wifi.h>

#include <components/bk_display.h>
#include <components/bk_display_bus.h>
#include <components/bk_frame_buffer.h>
#include <components/bk_lcd_panel.h>
#include <components/bk_audio/audio_pipeline/audio_pipeline.h>
#include <components/bk_audio/audio_streams/raw_stream.h>
#include <components/bk_audio/audio_streams/onboard_speaker_stream_v2.h>
#include <components/bk_audio/audio_streams/onboard_mic_stream_v2.h>
#include <modules/opus.h>
#include "media_service.h"
#include "lvgl.h"
#include "lv_vendor.h"

#if CONFIG_TP
#include <driver/drv_tp.h>
#endif

extern const bk_display_dsi_panel_t lcd_device_jd9855_mipi_320x385;
extern void net_ipv4stack_init(void);
extern int demo_sta_app_init(char *oob_ssid, char *connect_key);

#include "bk_audio_session.h"
#include "bk_board.h"
#include "bk_core_event.h"
#include "easyflash.h"
#include "bk_of_net.h"
#include "bk_softap_prov.h"
#include "qrcode.h"
#include "bk_port_mem.h"
#include "bk_protocol_xiaozhi.h"
#include "bk_robot_face.h"
#include "bk_storage.h"
#include "bk_ui_core.h"
#include "bk_ws_transport.h"
#include "bk_port_os.h"
#include "bk_xiaozhi_certs.h"
#include "bk_xiaozhi_ota.h"
#include "robot_link.h"

#include <stdio.h>
#include <stdlib.h>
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
#ifndef BOARD_AUDIO_PA_GPIO
#define BOARD_AUDIO_PA_GPIO (-1)
#endif
#ifndef BOARD_AUDIO_PA_ACTIVE_HIGH
#define BOARD_AUDIO_PA_ACTIVE_HIGH 1
#endif
#ifndef BOARD_AUDIO_DMIC_CLK_GPIO
#define BOARD_AUDIO_DMIC_CLK_GPIO (-1)
#endif
#ifndef BOARD_AUDIO_DMIC_DAT_GPIO
#define BOARD_AUDIO_DMIC_DAT_GPIO (-1)
#endif
#ifndef BOARD_AUDIO_DMIC_MODE
#define BOARD_AUDIO_DMIC_MODE 1
#endif
#ifndef BOARD_AUDIO_CH_BITMAP
#define BOARD_AUDIO_CH_BITMAP 0x6U
#endif

#define TAG "ex_robot"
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
static lv_obj_t *s_topbar_lbl = NULL;
static lv_obj_t *s_top_dot = NULL;
static lv_obj_t *s_state_lbl = NULL;
static lv_obj_t *s_status_lbl = NULL;
static lv_obj_t *s_vol_popup = NULL;
static lv_obj_t *s_vol_slider = NULL;
static lv_obj_t *s_talk_btn = NULL;
static lv_obj_t *s_talk_btn_lbl = NULL;
static lv_obj_t *s_qr_canvas = NULL;
static volatile uint64_t s_vol_popup_hide_ms = 0;
static volatile uint64_t s_ui_tick_ms = 0;

typedef enum {
    TALK_CMD_NONE = 0,
    TALK_CMD_START,
    TALK_CMD_STOP,
    TALK_CMD_ABORT_AND_LISTEN,
    TALK_CMD_RECONNECT,
} talk_cmd_t;

static volatile talk_cmd_t s_pending_talk_cmd = TALK_CMD_NONE;

extern const lv_font_t lv_font_gb2312_16;
static uint16_t *s_qr_buf = NULL;
#define QR_OVERLAY_SIZE 220

typedef enum {
    ROBOT_STATE_IDLE = 0,
    ROBOT_STATE_WIFI_CONFIGURING,
    ROBOT_STATE_CONNECTING,
    ROBOT_STATE_ACTIVATING,
    ROBOT_STATE_LISTENING,
    ROBOT_STATE_SPEAKING,
} robot_app_state_t;

static volatile robot_app_state_t s_app_state = ROBOT_STATE_IDLE;
static volatile int s_speaker_volume = 70;
static volatile bool s_vol_save_pending = false;
static volatile uint64_t s_vol_save_at_ms = 0;
static volatile bool s_ui_dirty = false;
static volatile bool s_need_listen_start = false;
static volatile bool s_need_voice_start = false;
static robot_link_t *s_link = NULL;
static volatile bool s_uplink_stop = false;

static const char *state_name(robot_app_state_t st)
{
    switch (st) {
    case ROBOT_STATE_WIFI_CONFIGURING: return "WIFI_CFG";
    case ROBOT_STATE_CONNECTING:       return "CONNECTING";
    case ROBOT_STATE_ACTIVATING:       return "ACTIVATE";
    case ROBOT_STATE_LISTENING:        return "LISTENING";
    case ROBOT_STATE_SPEAKING:         return "SPEAKING";
    default:                           return "IDLE";
    }
}

static bk_storage_handle_t s_storage = NULL;
static bk_event_loop_handle_t s_loop = NULL;
static bk_net_handle_t s_net = NULL;
static bk_audio_session_handle_t s_audio = NULL;
static bk_ws_transport_handle_t s_ws = NULL;
static bk_xiaozhi_handle_t s_xz = NULL;
static bk_robot_emotion_t s_emotion = BK_ROBOT_EMOTION_NEUTRAL;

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

static void set_status_text(const char *text, bk_robot_emotion_t emotion)
{
    s_emotion = emotion;
    if (s_ui_core != NULL) {
        (void)bk_robot_face_set_emotion(s_ui_core, emotion);
    }
    if (s_link != NULL) {
        (void)robot_link_set_status(s_link, text);
    }
    s_ui_dirty = true;
}

static const char *top_state_text_for_state(robot_app_state_t st)
{
    switch (st) {
    case ROBOT_STATE_LISTENING:        return "正在听";
    case ROBOT_STATE_SPEAKING:         return "回复中";
    case ROBOT_STATE_CONNECTING:       return "连接中";
    case ROBOT_STATE_WIFI_CONFIGURING: return "待配网";
    case ROBOT_STATE_ACTIVATING:       return "待激活";
    default:                           return "小智 AI";
    }
}

static const char *talk_btn_text_for_state(robot_app_state_t st)
{
    switch (st) {
    case ROBOT_STATE_LISTENING:        return "正在听 · 点击停止";
    case ROBOT_STATE_SPEAKING:         return "正在回复 · 点击打断";
    case ROBOT_STATE_CONNECTING:       return "正在连接...";
    case ROBOT_STATE_WIFI_CONFIGURING: return "请先配网";
    case ROBOT_STATE_ACTIVATING:       return "等待激活";
    default:                           return "点击对话";
    }
}

static lv_color_t accent_color_for_state(robot_app_state_t st)
{
    switch (st) {
    case ROBOT_STATE_LISTENING:        return lv_color_hex(0x38BDF8);
    case ROBOT_STATE_SPEAKING:         return lv_color_hex(0x34D399);
    case ROBOT_STATE_CONNECTING:       return lv_color_hex(0xF59E0B);
    case ROBOT_STATE_WIFI_CONFIGURING: return lv_color_hex(0xA855F7);
    case ROBOT_STATE_ACTIVATING:       return lv_color_hex(0xF59E0B);
    default:                           return lv_color_hex(0x64748B);
    }
}

static void update_volume_ui_locked(int vol)
{
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    s_speaker_volume = vol;
    if (s_vol_slider != NULL && lv_slider_get_value(s_vol_slider) != vol) {
        lv_slider_set_value(s_vol_slider, vol, LV_ANIM_OFF);
    }
    if (s_topbar_lbl != NULL) {
        lv_label_set_text_fmt(s_topbar_lbl, "音量 %d%%", s_speaker_volume);
    }
    if (s_state_lbl != NULL) {
        lv_label_set_text(s_state_lbl, top_state_text_for_state(s_app_state));
    }
    lv_color_t acc = accent_color_for_state(s_app_state);
    if (s_top_dot != NULL) {
        lv_obj_set_style_bg_color(s_top_dot, acc, 0);
    }
    if (s_eye_l != NULL && s_eye_r != NULL) {
        lv_obj_set_style_bg_color(s_eye_l, acc, 0);
        lv_obj_set_style_bg_color(s_eye_r, acc, 0);
    }
    if (s_talk_btn != NULL) {
        lv_color_t btn_c = (s_app_state == ROBOT_STATE_SPEAKING)  ? lv_color_hex(0xD97706)
                         : (s_app_state == ROBOT_STATE_LISTENING) ? lv_color_hex(0x0284C7)
                         : (s_app_state == ROBOT_STATE_IDLE)      ? lv_color_hex(0x1E3A5F)
                                                                  : lv_color_hex(0x334155);
        lv_obj_set_style_bg_color(s_talk_btn, btn_c, 0);
    }
    if (s_talk_btn_lbl != NULL) {
        lv_label_set_text(s_talk_btn_lbl, talk_btn_text_for_state(s_app_state));
    }
}

static void robot_ota_task(void *arg);

static void on_talk_btn_clicked(lv_event_t *e)
{
    (void)e;
    if (s_app_state == ROBOT_STATE_WIFI_CONFIGURING) {
        return;
    }
    if (s_app_state == ROBOT_STATE_SPEAKING) {
        if (s_audio != NULL) {
            (void)bk_audio_session_flush_downlink(s_audio);
        }
        s_app_state = ROBOT_STATE_IDLE;
        s_pending_talk_cmd = TALK_CMD_ABORT_AND_LISTEN;
        set_status_text("Listening...", BK_ROBOT_EMOTION_THINKING);
        return;
    }
    if (s_app_state == ROBOT_STATE_LISTENING) {
        s_app_state = ROBOT_STATE_IDLE;
        s_pending_talk_cmd = TALK_CMD_STOP;
        set_status_text("Paused", BK_ROBOT_EMOTION_NEUTRAL);
        return;
    }
    if (s_ws != NULL && bk_ws_transport_is_connected(s_ws)) {
        s_pending_talk_cmd = TALK_CMD_START;
        set_status_text("Listening...", BK_ROBOT_EMOTION_THINKING);
    } else {
        s_app_state = ROBOT_STATE_CONNECTING;
        s_pending_talk_cmd = TALK_CMD_RECONNECT;
        set_status_text("Connecting...", BK_ROBOT_EMOTION_THINKING);
    }
}

static void load_volume_from_flash(void)
{
    int32_t saved_vol = 70;
    size_t vlen = 0U;
    (void)ef_get_env_blob("xz_vol", &saved_vol, sizeof(saved_vol), &vlen);
    if (vlen == sizeof(saved_vol) && saved_vol >= 0 && saved_vol <= 100) {
        s_speaker_volume = (int)saved_vol;
        LOGI("Loaded saved volume: %d%%\r\n", s_speaker_volume);
    }
}

static void save_volume_to_flash(int vol)
{
    int32_t v = (int32_t)vol;
    (void)ef_set_env_blob("xz_vol", &v, sizeof(v));
    LOGI("Saved volume %d%% to EasyFlash\r\n", vol);
}

static void on_vol_slider_changed(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    update_volume_ui_locked((int)lv_slider_get_value(slider));
    s_vol_popup_hide_ms = s_ui_tick_ms + 3500ULL;
    s_vol_save_at_ms = s_ui_tick_ms + 800ULL;
    s_vol_save_pending = true;
}

static void on_vol_step_clicked(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    update_volume_ui_locked(s_speaker_volume + delta);
    s_vol_popup_hide_ms = s_ui_tick_ms + 3500ULL;
    s_vol_save_at_ms = s_ui_tick_ms + 800ULL;
    s_vol_save_pending = true;
}

static void on_vol_pill_clicked(lv_event_t *e)
{
    (void)e;
    if (s_vol_popup == NULL) {
        return;
    }
    if (lv_obj_has_flag(s_vol_popup, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_clear_flag(s_vol_popup, LV_OBJ_FLAG_HIDDEN);
        s_vol_popup_hide_ms = s_ui_tick_ms + 4000ULL;
    } else {
        lv_obj_add_flag(s_vol_popup, LV_OBJ_FLAG_HIDDEN);
        s_vol_popup_hide_ms = 0;
    }
}

static void build_robot_ui(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Borderless top status row (y=12..42) */
    lv_obj_t *top_bar = lv_obj_create(scr);
    lv_obj_set_size(top_bar, DISP_W - 36, 30);
    lv_obj_set_style_bg_opa(top_bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(top_bar, 0, 0);
    lv_obj_set_style_pad_all(top_bar, 0, 0);
    lv_obj_clear_flag(top_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(top_bar, LV_ALIGN_TOP_MID, 0, 12);

    s_top_dot = lv_obj_create(top_bar);
    lv_obj_set_size(s_top_dot, 8, 8);
    lv_obj_set_style_radius(s_top_dot, 4, 0);
    lv_obj_set_style_bg_color(s_top_dot, lv_color_hex(0x64748B), 0);
    lv_obj_set_style_border_width(s_top_dot, 0, 0);
    lv_obj_align(s_top_dot, LV_ALIGN_LEFT_MID, 2, 0);

    s_state_lbl = lv_label_create(top_bar);
    lv_obj_set_style_text_color(s_state_lbl, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_font(s_state_lbl, &lv_font_gb2312_16, 0);
    lv_label_set_text(s_state_lbl, "小智 AI");
    lv_obj_align(s_state_lbl, LV_ALIGN_LEFT_MID, 16, 0);

    lv_obj_t *vol_btn = lv_btn_create(top_bar);
    lv_obj_set_size(vol_btn, 88, 26);
    lv_obj_set_style_radius(vol_btn, 13, 0);
    lv_obj_set_style_bg_color(vol_btn, lv_color_hex(0x161E2E), 0);
    lv_obj_set_style_border_width(vol_btn, 0, 0);
    lv_obj_set_style_shadow_width(vol_btn, 0, 0);
    lv_obj_align(vol_btn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(vol_btn, on_vol_pill_clicked, LV_EVENT_CLICKED, NULL);

    s_topbar_lbl = lv_label_create(vol_btn);
    lv_obj_set_style_text_color(s_topbar_lbl, lv_color_hex(0x7DD3FC), 0);
    lv_obj_set_style_text_font(s_topbar_lbl, &lv_font_gb2312_16, 0);
    lv_label_set_text_fmt(s_topbar_lbl, "音量 %d%%", s_speaker_volume);
    lv_obj_center(s_topbar_lbl);

    /* 2. Expressive face stage (y=54..186) */
    s_eye_l = lv_obj_create(scr);
    lv_obj_set_size(s_eye_l, 60, 72);
    lv_obj_set_style_radius(s_eye_l, 28, 0);
    lv_obj_set_style_bg_color(s_eye_l, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_border_width(s_eye_l, 0, 0);
    lv_obj_clear_flag(s_eye_l, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(s_eye_l, LV_ALIGN_TOP_MID, -52, 60);

    lv_obj_t *pupil_l = lv_obj_create(s_eye_l);
    lv_obj_set_size(pupil_l, 12, 12);
    lv_obj_set_style_radius(pupil_l, 6, 0);
    lv_obj_set_style_bg_color(pupil_l, lv_color_hex(0xE0F2FE), 0);
    lv_obj_set_style_border_width(pupil_l, 0, 0);
    lv_obj_align(pupil_l, LV_ALIGN_TOP_RIGHT, -10, 10);

    s_eye_r = lv_obj_create(scr);
    lv_obj_set_size(s_eye_r, 60, 72);
    lv_obj_set_style_radius(s_eye_r, 28, 0);
    lv_obj_set_style_bg_color(s_eye_r, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_border_width(s_eye_r, 0, 0);
    lv_obj_clear_flag(s_eye_r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(s_eye_r, LV_ALIGN_TOP_MID, 52, 60);

    lv_obj_t *pupil_r = lv_obj_create(s_eye_r);
    lv_obj_set_size(pupil_r, 12, 12);
    lv_obj_set_style_radius(pupil_r, 6, 0);
    lv_obj_set_style_bg_color(pupil_r, lv_color_hex(0xE0F2FE), 0);
    lv_obj_set_style_border_width(pupil_r, 0, 0);
    lv_obj_align(pupil_r, LV_ALIGN_TOP_RIGHT, -10, 10);

    s_mouth = lv_obj_create(scr);
    lv_obj_set_size(s_mouth, 46, 8);
    lv_obj_set_style_radius(s_mouth, 6, 0);
    lv_obj_set_style_bg_color(s_mouth, lv_color_hex(0x67E8F9), 0);
    lv_obj_set_style_border_width(s_mouth, 0, 0);
    lv_obj_align(s_mouth, LV_ALIGN_TOP_MID, 0, 152);

    /* 3. Clean borderless subtitle zone (y=194..304, strictly below mouth) */
    s_status_lbl = lv_label_create(scr);
    lv_obj_set_size(s_status_lbl, DISP_W - 44, 104);
    lv_label_set_long_mode(s_status_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_status_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(s_status_lbl, 5, 0);
    lv_obj_set_style_text_color(s_status_lbl, lv_color_hex(0xF1F5F9), 0);
    lv_obj_set_style_text_font(s_status_lbl, &lv_font_gb2312_16, 0);
    lv_label_set_text(s_status_lbl, "准备就绪");
    lv_obj_align(s_status_lbl, LV_ALIGN_TOP_MID, 0, 198);

    /* 4. Bottom pill button (always visible, inset from 2.5D curved glass) */
    s_talk_btn = lv_btn_create(scr);
    lv_obj_set_size(s_talk_btn, DISP_W - 72, 42);
    lv_obj_set_style_radius(s_talk_btn, 21, 0);
    lv_obj_set_style_bg_color(s_talk_btn, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(s_talk_btn, 0, 0);
    lv_obj_set_style_shadow_width(s_talk_btn, 0, 0);
    lv_obj_align(s_talk_btn, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_add_event_cb(s_talk_btn, on_talk_btn_clicked, LV_EVENT_CLICKED, NULL);

    s_talk_btn_lbl = lv_label_create(s_talk_btn);
    lv_obj_set_style_text_font(s_talk_btn_lbl, &lv_font_gb2312_16, 0);
    lv_label_set_text(s_talk_btn_lbl, "点击对话");
    lv_obj_center(s_talk_btn_lbl);

    /* Floating volume popup (toggled by top-right volume pill) */
    s_vol_popup = lv_obj_create(scr);
    lv_obj_set_size(s_vol_popup, DISP_W - 40, 52);
    lv_obj_set_style_radius(s_vol_popup, 16, 0);
    lv_obj_set_style_bg_color(s_vol_popup, lv_color_hex(0x161E2E), 0);
    lv_obj_set_style_border_color(s_vol_popup, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_border_width(s_vol_popup, 1, 0);
    lv_obj_set_style_pad_hor(s_vol_popup, 10, 0);
    lv_obj_set_style_pad_ver(s_vol_popup, 8, 0);
    lv_obj_clear_flag(s_vol_popup, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(s_vol_popup, LV_ALIGN_TOP_MID, 0, 48);
    lv_obj_add_flag(s_vol_popup, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *btn_dec = lv_btn_create(s_vol_popup);
    lv_obj_set_size(btn_dec, 38, 32);
    lv_obj_set_style_radius(btn_dec, 10, 0);
    lv_obj_set_style_bg_color(btn_dec, lv_color_hex(0x0F172A), 0);
    lv_obj_align(btn_dec, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_add_event_cb(btn_dec, on_vol_step_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)-10);
    lv_obj_t *lbl_dec = lv_label_create(btn_dec);
    lv_label_set_text(lbl_dec, "-");
    lv_obj_center(lbl_dec);

    s_vol_slider = lv_slider_create(s_vol_popup);
    lv_obj_set_size(s_vol_slider, DISP_W - 148, 8);
    lv_slider_set_range(s_vol_slider, 0, 100);
    lv_slider_set_value(s_vol_slider, s_speaker_volume, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_vol_slider, lv_color_hex(0x334155), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_vol_slider, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_vol_slider, lv_color_hex(0xE0F2FE), LV_PART_KNOB);
    lv_obj_align(s_vol_slider, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_event_cb(s_vol_slider, on_vol_slider_changed, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *btn_inc = lv_btn_create(s_vol_popup);
    lv_obj_set_size(btn_inc, 38, 32);
    lv_obj_set_style_radius(btn_inc, 10, 0);
    lv_obj_set_style_bg_color(btn_inc, lv_color_hex(0x0F172A), 0);
    lv_obj_align(btn_inc, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(btn_inc, on_vol_step_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)10);
    lv_obj_t *lbl_inc = lv_label_create(btn_inc);
    lv_label_set_text(lbl_inc, "+");
    lv_obj_center(lbl_inc);

    if (s_qr_buf != NULL) {
        s_qr_canvas = lv_canvas_create(scr);
        lv_canvas_set_buffer(s_qr_canvas, s_qr_buf, QR_OVERLAY_SIZE, QR_OVERLAY_SIZE, LV_COLOR_FORMAT_RGB565);
        lv_obj_set_size(s_qr_canvas, QR_OVERLAY_SIZE, QR_OVERLAY_SIZE);
        lv_obj_align(s_qr_canvas, LV_ALIGN_CENTER, 0, -20);
        lv_obj_add_flag(s_qr_canvas, LV_OBJ_FLAG_HIDDEN);
    }
}

static void render_qr_overlay_cb(esp_qrcode_handle_t qrcode)
{
    if (qrcode == NULL || s_qr_buf == NULL || s_qr_canvas == NULL) {
        return;
    }
    int qr_size = esp_qrcode_get_size(qrcode);
    int total_mods = qr_size + 4;
    int scale = QR_OVERLAY_SIZE / total_mods;
    if (scale < 1) {
        scale = 1;
    }
    int offset = (QR_OVERLAY_SIZE - total_mods * scale) / 2;
    for (int i = 0; i < QR_OVERLAY_SIZE * QR_OVERLAY_SIZE; i++) {
        s_qr_buf[i] = 0xFFFFU;
    }
    for (int y = 0; y < qr_size; y++) {
        for (int x = 0; x < qr_size; x++) {
            if (!esp_qrcode_get_module(qrcode, x, y)) {
                continue;
            }
            int px0 = offset + (x + 2) * scale;
            int py0 = offset + (y + 2) * scale;
            for (int dy = 0; dy < scale; dy++) {
                int py = py0 + dy;
                if (py >= 0 && py < QR_OVERLAY_SIZE) {
                    uint16_t *row = &s_qr_buf[py * QR_OVERLAY_SIZE];
                    for (int dx = 0; dx < scale; dx++) {
                        int px = px0 + dx;
                        if (px >= 0 && px < QR_OVERLAY_SIZE) {
                            row[px] = 0x0000U;
                        }
                    }
                }
            }
        }
    }
    lv_obj_clear_flag(s_qr_canvas, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_qr_canvas);
    lv_obj_invalidate(s_qr_canvas);
}

static void show_prov_qr(const char *qr_text, const char *label_text)
{
    if (s_qr_canvas == NULL) {
        return;
    }
    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func = render_qr_overlay_cb;
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_MED;

    lv_vendor_disp_lock();
    (void)esp_qrcode_generate(&cfg, qr_text);
    if (s_status_lbl != NULL && label_text != NULL) {
        lv_label_set_text(s_status_lbl, label_text);
    }
    lv_vendor_disp_unlock();
}

static void hide_prov_qr(void)
{
    if (s_qr_canvas == NULL) {
        return;
    }
    lv_vendor_disp_lock();
    lv_obj_add_flag(s_qr_canvas, LV_OBJ_FLAG_HIDDEN);
    lv_vendor_disp_unlock();
}

static bk_err_t on_mcp_tool(const char *method,
                            const char *params_json,
                            char *out_result_json,
                            size_t out_result_cap,
                            void *user_ctx)
{
    (void)user_ctx;
    LOGI("MCP tool invoked: %s\r\n", method ? method : "(null)");
    if (strcmp(method, "initialize") == 0) {
        snprintf(out_result_json, out_result_cap,
                 "{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{\"tools\":{}},"
                 "\"serverInfo\":{\"name\":\"bk7259-robot\",\"version\":\"1.0.0\"}}");
        return BK_OK;
    }
    if (strcmp(method, "tools/list") == 0) {
        snprintf(out_result_json, out_result_cap,
                 "{\"tools\":["
                 "{\"name\":\"self.audio_speaker.set_volume\",\"description\":\"Set speaker volume (0-100)\","
                 "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"volume\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100}},\"required\":[\"volume\"]}},"
                 "{\"name\":\"self.screen.set_emotion\",\"description\":\"Set robot face emotion\","
                 "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"emotion\":{\"type\":\"string\"}},\"required\":[\"emotion\"]}},"
                 "{\"name\":\"self.get_device_status\",\"description\":\"Get device state and volume\","
                 "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}"
                 "]}");
        return BK_OK;
    }
    if (strcmp(method, "tools/call") == 0 && params_json != NULL) {
        if (strstr(params_json, "self.audio_speaker.set_volume") != NULL) {
            const char *vp = strstr(params_json, "\"volume\"");
            int vol = s_speaker_volume;
            if (vp != NULL) {
                const char *col = strchr(vp, ':');
                if (col != NULL) {
                    vol = atoi(col + 1);
                }
            }
            if (vol < 0) vol = 0;
            if (vol > 100) vol = 100;
            s_speaker_volume = vol;
            s_ui_dirty = true;
            snprintf(out_result_json, out_result_cap,
                     "{\"content\":[{\"type\":\"text\",\"text\":\"volume=%d\"}]}", vol);
            return BK_OK;
        }
        if (strstr(params_json, "self.get_device_status") != NULL) {
            snprintf(out_result_json, out_result_cap,
                     "{\"content\":[{\"type\":\"text\",\"text\":\"state=%s,vol=%d,ws=%d,libopus=%d\"}]}",
                     state_name(s_app_state), s_speaker_volume,
                     s_ws ? (int)bk_ws_transport_is_connected(s_ws) : 0,
                     s_xz ? (int)bk_xiaozhi_is_native_libopus_loaded(s_xz) : 0);
            return BK_OK;
        }
        if (strstr(params_json, "self.screen.set_emotion") != NULL ||
            strstr(params_json, "robot.set_emotion") != NULL) {
            bk_robot_emotion_t em = BK_ROBOT_EMOTION_HAPPY;
            if (strstr(params_json, "thinking") != NULL) {
                em = BK_ROBOT_EMOTION_THINKING;
            } else if (strstr(params_json, "speaking") != NULL) {
                em = BK_ROBOT_EMOTION_SPEAKING;
            } else if (strstr(params_json, "neutral") != NULL) {
                em = BK_ROBOT_EMOTION_NEUTRAL;
            }
            set_status_text("Robot | Emotion Updated", em);
            snprintf(out_result_json, out_result_cap, "{\"content\":[{\"type\":\"text\",\"text\":\"ok\"}]}");
            return BK_OK;
        }
        return BK_ERR_NOT_FOUND;
    }
    return BK_ERR_NOT_FOUND;
}

static volatile bool s_voice_running = false;
static void start_voice_streaming(void);

static bk_err_t on_ws_rx(bk_ws_frame_type_t type,
                         const uint8_t *data,
                         size_t len,
                         void *user_ctx)
{
    (void)user_ctx;
    if (s_xz == NULL) {
        return BK_OK;
    }
    if (type == BK_WS_FRAME_TEXT && data != NULL && len > 0) {
        LOGI("WS RX text: %.*s\r\n", (int)(len > 180U ? 180U : len), (const char *)data);
        bk_err_t err = bk_xiaozhi_on_text_frame(s_xz, (const char *)data, len);
        bk_xiaozhi_tts_state_t tts = bk_xiaozhi_get_tts_state(s_xz);
        const char *tts_txt = bk_xiaozhi_get_last_tts_text(s_xz);
        const char *stt_txt = bk_xiaozhi_get_last_stt_text(s_xz);
        if (tts == BK_XIAOZHI_TTS_START || tts == BK_XIAOZHI_TTS_SENTENCE_START) {
            s_app_state = ROBOT_STATE_SPEAKING;
            set_status_text((tts_txt && tts_txt[0]) ? tts_txt : "Robot | SPEAKING", BK_ROBOT_EMOTION_SPEAKING);
        } else if (tts == BK_XIAOZHI_TTS_STOP) {
            s_app_state = ROBOT_STATE_IDLE;
            set_status_text((stt_txt && stt_txt[0]) ? stt_txt : "Listening...", BK_ROBOT_EMOTION_NEUTRAL);
            if (s_voice_running) {
                s_need_listen_start = true;
            }
        } else if (stt_txt != NULL && stt_txt[0] != '\0') {
            set_status_text(stt_txt, s_emotion);
        }
        return err;
    }
    if (type == BK_WS_FRAME_BINARY && data != NULL && len > 0) {
        bk_err_t berr = bk_xiaozhi_on_binary_opus_60ms(s_xz, data, len);
        if (berr != BK_OK) {
            LOGW("WS RX bin len=%u decode/push err=%d\r\n", (unsigned)len, (int)berr);
        }
        return berr;
    }
    return BK_OK;
}

static void on_ws_disconnect(bk_ws_transport_handle_t ws, int reason_code, void *user_ctx)
{
    (void)ws;
    (void)user_ctx;
    LOGW("WS disconnected, reason=%d\r\n", reason_code);
    set_status_text("Robot | DISCONNECTED", BK_ROBOT_EMOTION_NEUTRAL);
}

static void save_wifi_to_flash(const char *ssid, const char *psk)
{
    if (ssid != NULL && ssid[0] != '\0') {
        (void)ef_set_env_blob("xz_wifi_ssid", ssid, strlen(ssid) + 1U);
        const char *p = (psk != NULL) ? psk : "";
        (void)ef_set_env_blob("xz_wifi_psk", p, strlen(p) + 1U);
        LOGI("Saved Wi-Fi '%s' to EasyFlash\r\n", ssid);
    }
}

static bool load_wifi_from_flash(char *ssid, size_t ssid_cap, char *psk, size_t psk_cap)
{
    size_t slen = 0U;
    memset(ssid, 0, ssid_cap);
    memset(psk, 0, psk_cap);
    (void)ef_get_env_blob("xz_wifi_ssid", ssid, ssid_cap - 1U, &slen);
    if (slen == 0U || ssid[0] == '\0') {
        return false;
    }
    size_t plen = 0U;
    (void)ef_get_env_blob("xz_wifi_psk", psk, psk_cap - 1U, &plen);
    return true;
}

static void robot_wifi_clear_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    (void)ef_del_env("xz_wifi_ssid");
    (void)ef_del_env("xz_wifi_psk");
    LOGI("Cleared saved Wi-Fi credentials from EasyFlash\r\n");
}

static void robot_wifi_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    if (argc < 3) {
        LOGI("Usage: robot_wifi <ssid> <password>\r\n");
        return;
    }
    save_wifi_to_flash(argv[1], argv[2]);
    if (s_net != NULL) {
        (void)bk_net_save_credential(s_net, argv[1], argv[2]);
    }
    s_app_state = ROBOT_STATE_CONNECTING;
    set_status_text("Robot | Wi-Fi Connecting...", BK_ROBOT_EMOTION_THINKING);
    int rc = demo_sta_app_init(argv[1], argv[2]);
    LOGI("demo_sta_app_init(%s) rc=%d\r\n", argv[1], rc);
}

static void get_device_identity(char *dev_id, size_t dev_cap, char *cli_id, size_t cli_cap)
{
    uint8_t mac[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    (void)bk_wifi_sta_get_mac(mac);
    snprintf(dev_id, dev_cap, "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(cli_id, cli_cap, "550e8400-e29b-41d4-a716-%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void destroy_xiaozhi_pair(bk_ws_transport_handle_t ws, bk_xiaozhi_handle_t xz)
{
    if (xz != NULL) {
        bk_xiaozhi_destroy(xz);
    }
    if (ws != NULL) {
        bk_ws_transport_destroy(ws);
    }
}

static bk_err_t create_xiaozhi_pair(const char *uri,
                                    const char *token,
                                    const char *device_id,
                                    const char *client_id,
                                    bk_ws_transport_handle_t *out_ws,
                                    bk_xiaozhi_handle_t *out_xz)
{
    if (out_ws == NULL || out_xz == NULL || uri == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    *out_ws = NULL;
    *out_xz = NULL;

    bool is_wss = (strncmp(uri, "wss://", 6) == 0);
    size_t ca_len = 0U;
    const uint8_t *ca_pem = bk_xiaozhi_ca_bundle_pem(&ca_len);
    bk_ws_transport_config_t ws_cfg = {
        .uri = uri,
        .net = s_net,
        .verify_cert_chain = is_wss,
        .verify_sni = is_wss,
        .ca_cert_pem = is_wss ? ca_pem : NULL,
        .ca_cert_len = is_wss ? ca_len : 0U,
        .allow_plain_ws = !is_wss,
        .auth_token = (token != NULL && token[0] != '\0') ? token : "demo-token",
        .protocol_version = 1,
        .device_id = device_id,
        .client_id = client_id,
        .require_xiaozhi_headers = true,
        .connect_timeout_ms = 8000,
        .rx_cb = on_ws_rx,
        .disconnect_cb = on_ws_disconnect,
    };
    if (bk_ws_transport_create(&ws_cfg, out_ws) != BK_OK) {
        LOGE("bk_ws_transport_create failed\r\n");
        return BK_FAIL;
    }
    bk_xiaozhi_config_t xz_cfg = {
        .ws = *out_ws,
        .audio_session = s_audio,
        .mcp_cb = on_mcp_tool,
    };
    if (bk_xiaozhi_create(&xz_cfg, out_xz) != BK_OK) {
        LOGE("bk_xiaozhi_create failed\r\n");
        bk_ws_transport_destroy(*out_ws);
        *out_ws = NULL;
        return BK_FAIL;
    }
    return BK_OK;
}

static bk_err_t connect_xiaozhi_pair(bk_ws_transport_handle_t ws, bk_xiaozhi_handle_t xz)
{
    set_status_text("Robot | WS Connecting...", BK_ROBOT_EMOTION_THINKING);
    bk_err_t err = bk_ws_transport_connect(ws);
    if (err != BK_OK) {
        LOGE("bk_ws_transport_connect failed: %d\r\n", err);
        set_status_text("Robot | WS Connect Fail", BK_ROBOT_EMOTION_NEUTRAL);
        return err;
    }
    err = bk_xiaozhi_send_hello(xz);
    LOGI("WS connected, send_hello=%d\r\n", err);
    set_status_text("Robot | CONNECTED", BK_ROBOT_EMOTION_HAPPY);
    return err;
}

static bk_err_t robot_fill_connect(robot_link_connect_req_t *req,
                                   const char *uri,
                                   const char *token,
                                   const char *device_id,
                                   const char *client_id,
                                   bool start_voice)
{
    if (req == NULL || uri == NULL || uri[0] == '\0') {
        return BK_ERR_INVALID_ARG;
    }
    if (strlen(uri) >= sizeof(req->uri) ||
        (token != NULL && strlen(token) >= sizeof(req->token)) ||
        (device_id != NULL && strlen(device_id) >= sizeof(req->device_id)) ||
        (client_id != NULL && strlen(client_id) >= sizeof(req->client_id))) {
        return BK_ERR_INVALID_ARG;
    }
    memset(req, 0, sizeof(*req));
    memcpy(req->uri, uri, strlen(uri) + 1U);
    if (token != NULL) {
        memcpy(req->token, token, strlen(token) + 1U);
    }
    if (device_id != NULL) {
        memcpy(req->device_id, device_id, strlen(device_id) + 1U);
    }
    if (client_id != NULL) {
        memcpy(req->client_id, client_id, strlen(client_id) + 1U);
    }
    req->start_voice = start_voice;
    return BK_OK;
}

static void robot_ws_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    if (argc < 2) {
        LOGI("Usage: robot_ws <ws_or_wss_uri> [token]\r\n");
        return;
    }
    if (s_link == NULL || robot_link_acquire_work(s_link) != BK_OK) {
        LOGW("robot_ws busy\r\n");
        return;
    }
    char dev_id[ROBOT_LINK_DEVICE_ID_LEN];
    char cli_id[ROBOT_LINK_CLIENT_ID_LEN];
    get_device_identity(dev_id, sizeof(dev_id), cli_id, sizeof(cli_id));
    robot_link_connect_req_t req;
    if (robot_fill_connect(&req, argv[1], (argc >= 3) ? argv[2] : "demo-token", dev_id, cli_id, false) != BK_OK ||
        robot_link_submit_connect(s_link, &req) != BK_OK) {
        robot_link_release_work(s_link);
        LOGE("robot_ws submit failed\r\n");
    }
}

static char s_ota_url_buf[192] = {0};

static void run_online_ota_and_ws(void);

static void robot_ota_task(void *arg)
{
    (void)arg;
    run_online_ota_and_ws();
    rtos_delete_thread(NULL);
}

static bk_err_t robot_spawn_held_worker(const char *name)
{
    beken_thread_t th = NULL;
    if (rtos_create_thread(&th, BEKEN_DEFAULT_WORKER_PRIORITY, name,
                           (beken_thread_function_t)robot_ota_task, 16384, NULL) != BK_OK) {
        robot_link_release_work(s_link);
        LOGE("create %s task failed\r\n", name);
        return BK_FAIL;
    }
    return BK_OK;
}

static void robot_ota_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    if (s_link == NULL || robot_link_acquire_work(s_link) != BK_OK) {
        LOGW("robot_ota busy\r\n");
        return;
    }
    if (argc >= 2) {
        snprintf(s_ota_url_buf, sizeof(s_ota_url_buf), "%s", argv[1]);
    } else {
        s_ota_url_buf[0] = '\0';
    }
    (void)robot_spawn_held_worker("xz_ota");
}

static void robot_status_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    LOGI("net_state=%d ws_state=%d libopus=%d emotion=%d\r\n",
         s_net ? (int)bk_net_get_state(s_net) : -1,
         s_ws ? (int)bk_ws_transport_get_state(s_ws) : -1,
         s_xz ? (int)bk_xiaozhi_is_native_libopus_loaded(s_xz) : -1,
         (int)s_emotion);
}

#define ROBOT_MIC_CHANNELS   ((BOARD_AUDIO_CH_BITMAP == 0x1U) ? 1U : 2U)
#define ROBOT_MIC_READ_BYTES (BK_AUDIO_PCM_20MS_BYTES * ROBOT_MIC_CHANNELS)

typedef struct {
    audio_pipeline_handle_t mic_pipe;
    audio_element_handle_t mic_el;
    audio_element_handle_t raw_rd;
    audio_pipeline_handle_t spk_pipe;
    audio_element_handle_t raw_wr;
    audio_element_handle_t spk_el;
} robot_audio_hw_t;

typedef struct {
    int16_t dmic_2ch[ROBOT_MIC_READ_BYTES / sizeof(int16_t)];
    int16_t accum_960[BK_XIAOZHI_OPUS_60MS_PCM_SAMPLES];
    int16_t decoded_960[BK_XIAOZHI_OPUS_60MS_PCM_SAMPLES];
    int16_t spk_320[BK_AUDIO_PCM_20MS_SAMPLES];
    uint8_t opus_pkt[BK_XIAOZHI_MAX_OPUS_PACKET_BYTES];
} robot_audio_loop_buf_t;

static void stop_pipeline(audio_pipeline_handle_t pipe)
{
    if (pipe == NULL) {
        return;
    }
    audio_pipeline_stop(pipe);
    audio_pipeline_wait_for_stop(pipe);
    audio_pipeline_terminate(pipe);
    audio_pipeline_unlink(pipe);
    audio_pipeline_deinit(pipe);
}

static void robot_audio_hw_stop(robot_audio_hw_t *hw)
{
    if (hw == NULL) {
        return;
    }
    stop_pipeline(hw->mic_pipe);
    stop_pipeline(hw->spk_pipe);
    memset(hw, 0, sizeof(*hw));
}

static bk_err_t robot_audio_hw_start(robot_audio_hw_t *hw)
{
    if (hw == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    memset(hw, 0, sizeof(*hw));
    if (BOARD_AUDIO_PA_GPIO < 0 || BOARD_AUDIO_DMIC_CLK_GPIO < 0 || BOARD_AUDIO_DMIC_DAT_GPIO < 0) {
        LOGE("Audio GPIOs not mapped on this board\r\n");
        return BK_ERR_NOT_SUPPORTED;
    }

    audio_pipeline_cfg_t spk_pipe_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    hw->spk_pipe = audio_pipeline_init(&spk_pipe_cfg);
    if (hw->spk_pipe == NULL) {
        return BK_FAIL;
    }

    raw_stream_cfg_t raw_wr_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_wr_cfg.type = AUDIO_STREAM_WRITER;
    raw_wr_cfg.out_block_size = BK_AUDIO_PCM_20MS_BYTES;
    raw_wr_cfg.out_block_num = 2;
    hw->raw_wr = raw_stream_init(&raw_wr_cfg);

    onboard_speaker_stream_cfg_t spk_cfg = ONBOARD_SPEAKER_STREAM_CFG_DEFAULT();
    spk_cfg.chl_num = 1;
    for (uint32_t i = 0; i < AUD_DAC_SOURCE_MAX; i++) {
        spk_cfg.sample_rate[i] = BK_AUDIO_SAMPLE_RATE_HZ;
        spk_cfg.frame_size[i] = BK_AUDIO_PCM_20MS_BYTES;
    }
    spk_cfg.dig_gain = -6.0f;
    spk_cfg.pa_ctrl_en = true;
    spk_cfg.pa_ctrl_gpio = (uint16_t)BOARD_AUDIO_PA_GPIO;
    spk_cfg.pa_on_level = (uint8_t)BOARD_AUDIO_PA_ACTIVE_HIGH;
    spk_cfg.pa_on_delay = 10;
    spk_cfg.pa_off_delay = 10;
    hw->spk_el = onboard_speaker_stream_init(&spk_cfg);

    if (hw->raw_wr == NULL || hw->spk_el == NULL) {
        robot_audio_hw_stop(hw);
        return BK_FAIL;
    }
    audio_pipeline_register(hw->spk_pipe, hw->raw_wr, "raw_wr");
    audio_pipeline_register(hw->spk_pipe, hw->spk_el, "spk");
    audio_pipeline_link(hw->spk_pipe, (const char *[]){"raw_wr", "spk"}, 2);
    audio_pipeline_run(hw->spk_pipe);

    audio_pipeline_cfg_t mic_pipe_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    hw->mic_pipe = audio_pipeline_init(&mic_pipe_cfg);
    if (hw->mic_pipe == NULL) {
        robot_audio_hw_stop(hw);
        return BK_FAIL;
    }

    onboard_mic_stream_cfg_t mic_cfg = ONBOARD_MIC_ADC_STREAM_CFG_DEFAULT();
    mic_cfg.adc_cfg.sample_rate = BK_AUDIO_SAMPLE_RATE_HZ;
    mic_cfg.adc_cfg.chl_num = ROBOT_MIC_CHANNELS;
    mic_cfg.adc_cfg.chl_cfg[0].dig_gain = 24.0f;
    mic_cfg.adc_cfg.aec_en = 0;
    mic_cfg.ch_bitmap = BOARD_AUDIO_CH_BITMAP;
    mic_cfg.dmic_en = 1;
    mic_cfg.dmic_cfg.dmic_clk_gpio = (gpio_id_t)BOARD_AUDIO_DMIC_CLK_GPIO;
    mic_cfg.dmic_cfg.dmic_data_gpio = (gpio_id_t)BOARD_AUDIO_DMIC_DAT_GPIO;
    mic_cfg.dmic_cfg.dmic_mode = (aud_dmic_mode_t)BOARD_AUDIO_DMIC_MODE;
    mic_cfg.frame_size = 640;
    mic_cfg.out_block_size = ROBOT_MIC_READ_BYTES;
    mic_cfg.out_block_num = 2;
    hw->mic_el = onboard_mic_stream_init(&mic_cfg);

    raw_stream_cfg_t raw_rd_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_rd_cfg.type = AUDIO_STREAM_READER;
    raw_rd_cfg.out_block_size = ROBOT_MIC_READ_BYTES;
    raw_rd_cfg.out_block_num = 2;
    hw->raw_rd = raw_stream_init(&raw_rd_cfg);

    if (hw->mic_el == NULL || hw->raw_rd == NULL) {
        robot_audio_hw_stop(hw);
        return BK_FAIL;
    }
    audio_pipeline_register(hw->mic_pipe, hw->mic_el, "mic");
    audio_pipeline_register(hw->mic_pipe, hw->raw_rd, "raw_rd");
    audio_pipeline_link(hw->mic_pipe, (const char *[]){"mic", "raw_rd"}, 2);
    audio_pipeline_run(hw->mic_pipe);

    return BK_OK;
}

static robot_audio_hw_t s_voice_hw;

static void voice_uplink_task(void *arg)
{
    (void)arg;
    LOGI("voice_uplink: entered\r\n");
    int16_t *dmic_2ch = (int16_t *)bk_port_malloc(ROBOT_MIC_READ_BYTES, BK_MEM_CAP_DEFAULT, "v_mic");
    int16_t *pcm_320 = (int16_t *)bk_port_malloc(BK_AUDIO_PCM_20MS_BYTES, BK_MEM_CAP_DEFAULT, "v_pcm");
    if (dmic_2ch == NULL || pcm_320 == NULL) {
        LOGE("voice_uplink alloc failed\r\n");
        if (dmic_2ch) bk_port_free(dmic_2ch);
        if (pcm_320) bk_port_free(pcm_320);
        robot_link_set_uplink_running(s_link, false);
        rtos_delete_thread(NULL);
        return;
    }

    uint32_t frame_cnt = 0;
    while (s_voice_running) {
        if (s_uplink_stop) {
            robot_link_set_uplink_running(s_link, false);
            while (s_uplink_stop && s_voice_running) {
                rtos_delay_milliseconds(10);
            }
            if (!s_voice_running) {
                break;
            }
            robot_link_set_uplink_running(s_link, true);
            continue;
        }
        int rd = raw_stream_read(s_voice_hw.raw_rd, (char *)dmic_2ch, ROBOT_MIC_READ_BYTES);
        if (s_uplink_stop || rd != ROBOT_MIC_READ_BYTES) {
            if (rd != ROBOT_MIC_READ_BYTES) {
                rtos_delay_milliseconds(5);
            }
            continue;
        }
        talk_cmd_t cmd = s_pending_talk_cmd;
        if (cmd != TALK_CMD_NONE) {
            s_pending_talk_cmd = TALK_CMD_NONE;
            if (cmd == TALK_CMD_ABORT_AND_LISTEN && s_xz != NULL) {
                (void)bk_xiaozhi_send_abort(s_xz, "user_interrupt");
                s_need_listen_start = true;
            } else if (cmd == TALK_CMD_STOP && s_xz != NULL) {
                (void)bk_xiaozhi_send_listen_stop(s_xz);
            } else if (cmd == TALK_CMD_START) {
                s_need_listen_start = true;
            } else if (cmd == TALK_CMD_RECONNECT) {
                if (s_link != NULL && robot_link_acquire_work(s_link) == BK_OK) {
                    (void)robot_spawn_held_worker("xz_wake");
                }
            }
        }
        if (s_need_listen_start && s_xz != NULL && s_ws != NULL && bk_ws_transport_is_connected(s_ws) &&
            (s_audio == NULL || bk_audio_session_get_queued_frames(s_audio) == 0U)) {
            bk_err_t lerr = bk_xiaozhi_send_listen_start(s_xz, BK_XIAOZHI_LISTEN_MODE_AUTO);
            if (lerr == BK_OK) {
                s_need_listen_start = false;
                s_app_state = ROBOT_STATE_LISTENING;
                set_status_text("Listening...", BK_ROBOT_EMOTION_THINKING);
                LOGI("voice_uplink: listen_start=0\r\n");
            } else if (lerr != BK_ERR_INVALID_STATE) {
                s_need_listen_start = false;
                LOGW("voice_uplink: listen_start=%d\r\n", (int)lerr);
            }
        }
        if (s_xz != NULL && s_ws != NULL && bk_ws_transport_is_connected(s_ws) &&
            s_app_state == ROBOT_STATE_LISTENING) {
            int peak0 = 0;
            for (size_t i = 0; i < BK_AUDIO_PCM_20MS_SAMPLES; i++) {
                int16_t s0 = dmic_2ch[ROBOT_MIC_CHANNELS * i];
                pcm_320[i] = s0;
                int a0 = (s0 < 0) ? -s0 : s0;
                if (a0 > peak0) peak0 = a0;
            }
            if ((++frame_cnt % 100U) == 1U) {
                LOGI("voice_uplink: mic_peak=%d\r\n", peak0);
            }
            bool sent = false;
            bk_err_t uerr = bk_xiaozhi_push_uplink_pcm_20ms(s_xz, pcm_320, &sent);
            if (uerr != BK_OK) {
                LOGW("voice_uplink: push err=%d\r\n", (int)uerr);
            }
        }
    }

    robot_link_set_uplink_running(s_link, false);
    bk_port_free(dmic_2ch);
    bk_port_free(pcm_320);
    rtos_delete_thread(NULL);
}

static void voice_downlink_task(void *arg)
{
    (void)arg;
    int16_t *spk_320 = (int16_t *)bk_port_malloc(BK_AUDIO_PCM_20MS_BYTES, BK_MEM_CAP_DEFAULT, "v_spk");
    if (spk_320 == NULL) {
        LOGE("voice_downlink alloc failed\r\n");
        rtos_delete_thread(NULL);
        return;
    }

    while (s_voice_running) {
        if (s_audio != NULL && bk_audio_session_read_downlink_20ms(s_audio, spk_320) == BK_OK) {
            int vol = s_speaker_volume;
            if (vol < 100) {
                for (size_t i = 0; i < BK_AUDIO_PCM_20MS_SAMPLES; i++) {
                    spk_320[i] = (int16_t)(((int32_t)spk_320[i] * vol) / 100);
                }
            }
            (void)raw_stream_write(s_voice_hw.raw_wr, (char *)spk_320, BK_AUDIO_PCM_20MS_BYTES);
        } else {
            rtos_delay_milliseconds(4);
        }
    }

    bk_port_free(spk_320);
    rtos_delete_thread(NULL);
}

static StaticTask_t s_xz_up_tcb;
static void *s_xz_up_stack = NULL;

static void start_voice_streaming(void)
{
    if (s_voice_running) {
        s_need_listen_start = true;
        return;
    }
    if (robot_audio_hw_start(&s_voice_hw) != BK_OK) {
        LOGE("start_voice_streaming: robot_audio_hw_start failed\r\n");
        return;
    }
    if (s_xz_up_stack == NULL) {
        s_xz_up_stack = bk_port_malloc(32768, BK_MEM_CAP_PSRAM, "xz_up_stk");
    }
    s_uplink_stop = false;
    robot_link_set_uplink_running(s_link, true);
    s_voice_running = true;
    s_need_listen_start = true;
    bk_err_t up_rc = (s_xz_up_stack != NULL)
        ? rtos_create_thread_static(NULL, BEKEN_DEFAULT_WORKER_PRIORITY, "xz_up",
                                    (beken_thread_function_t)voice_uplink_task, 32768, NULL,
                                    s_xz_up_stack, &s_xz_up_tcb, 0xFFFFFFFFU)
        : BK_FAIL;
    if (up_rc != BK_OK) {
        robot_link_set_uplink_running(s_link, false);
    }
    bk_err_t dn_rc = rtos_create_thread(NULL, BEKEN_DEFAULT_WORKER_PRIORITY, "xz_dn",
                                        (beken_thread_function_t)voice_downlink_task, 4096, NULL);
    LOGI("Full-duplex Xiaozhi voice streaming started (up=%d dn=%d stk=%p)\r\n",
         (int)up_rc, (int)dn_rc, s_xz_up_stack);
}

static volatile bool s_audio_loop_running = false;

static void robot_audio_loop_task(void *arg)
{
    int seconds = (int)(uintptr_t)arg;

    int enc_err = 0;
    int dec_err = 0;
    OpusEncoder *enc = opus_encoder_create((opus_int32)BK_AUDIO_SAMPLE_RATE_HZ, 1, OPUS_APPLICATION_VOIP, &enc_err);
    if (enc != NULL && enc_err == OPUS_OK) {
        (void)opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(3));
    }
    OpusDecoder *dec = opus_decoder_create((opus_int32)BK_AUDIO_SAMPLE_RATE_HZ, 1, &dec_err);
    if (enc == NULL || dec == NULL || enc_err != OPUS_OK || dec_err != OPUS_OK) {
        LOGE("Opus init failed: enc_err=%d dec_err=%d\r\n", enc_err, dec_err);
        if (enc != NULL) {
            opus_encoder_destroy(enc);
        }
        if (dec != NULL) {
            opus_decoder_destroy(dec);
        }
        s_audio_loop_running = false;
        rtos_delete_thread(NULL);
        return;
    }

    robot_audio_loop_buf_t *lb = (robot_audio_loop_buf_t *)bk_port_calloc(
        1, sizeof(*lb), BK_MEM_CAP_DEFAULT, "robot_aloop");
    if (lb == NULL) {
        LOGE("Loopback buffer alloc failed\r\n");
        opus_encoder_destroy(enc);
        opus_decoder_destroy(dec);
        s_audio_loop_running = false;
        rtos_delete_thread(NULL);
        return;
    }

    robot_audio_hw_t hw;
    if (robot_audio_hw_start(&hw) != BK_OK) {
        LOGE("robot_audio_hw_start failed\r\n");
        bk_port_free(lb);
        opus_encoder_destroy(enc);
        opus_decoder_destroy(dec);
        s_audio_loop_running = false;
        rtos_delete_thread(NULL);
        return;
    }

    set_status_text("Robot | AUDIO LOOP", BK_ROBOT_EMOTION_LISTENING);
    const uint32_t total_20ms_frames = (uint32_t)seconds * 50U;
    uint32_t accum_idx = 0;
    uint32_t packets_looped = 0;

    for (uint32_t f = 0; f < total_20ms_frames; f++) {
        int rd = raw_stream_read(hw.raw_rd, (char *)lb->dmic_2ch, ROBOT_MIC_READ_BYTES);
        if (rd != ROBOT_MIC_READ_BYTES) {
            continue;
        }
        /* De-interleave channel 0 (320 mono samples @ 16kHz) */
        int16_t *dst_20ms = &lb->accum_960[accum_idx * BK_AUDIO_PCM_20MS_SAMPLES];
        for (size_t i = 0; i < BK_AUDIO_PCM_20MS_SAMPLES; i++) {
            dst_20ms[i] = lb->dmic_2ch[ROBOT_MIC_CHANNELS * i];
        }
        if (s_xz != NULL && s_ws != NULL && bk_ws_transport_is_connected(s_ws)) {
            bool sent = false;
            (void)bk_xiaozhi_push_uplink_pcm_20ms(s_xz, dst_20ms, &sent);
        }
        accum_idx++;
        if (accum_idx < 3U) {
            continue;
        }
        accum_idx = 0U;

        int enc_bytes = opus_encode(enc, lb->accum_960, (int)BK_XIAOZHI_OPUS_60MS_PCM_SAMPLES,
                                    lb->opus_pkt, (opus_int32)sizeof(lb->opus_pkt));
        if (enc_bytes <= 0) {
            LOGW("opus_encode failed: %d\r\n", enc_bytes);
            continue;
        }
        int dec_samples = opus_decode(dec, lb->opus_pkt, (opus_int32)enc_bytes,
                                      lb->decoded_960, (int)BK_XIAOZHI_OPUS_60MS_PCM_SAMPLES, 0);
        if (dec_samples != (int)BK_XIAOZHI_OPUS_60MS_PCM_SAMPLES) {
            LOGW("opus_decode failed: %d\r\n", dec_samples);
            continue;
        }

        uint32_t epoch = bk_audio_session_get_epoch(s_audio);
        for (size_t k = 0; k < 3U; k++) {
            (void)bk_audio_session_write_downlink_20ms_epoch(
                s_audio, epoch, &lb->decoded_960[k * BK_AUDIO_PCM_20MS_SAMPLES], 0U);
            if (bk_audio_session_read_downlink_20ms(s_audio, lb->spk_320) == BK_OK) {
                (void)raw_stream_write(hw.raw_wr, (char *)lb->spk_320, BK_AUDIO_PCM_20MS_BYTES);
            }
        }
        packets_looped++;
    }

    rtos_delay_milliseconds(60);
    robot_audio_hw_stop(&hw);

    /* Simulate Xiaozhi abort: queue a frame, flush, and verify epoch/queued state */
    memset(lb->spk_320, 0, sizeof(lb->spk_320));
    uint32_t epoch_before = bk_audio_session_get_epoch(s_audio);
    (void)bk_audio_session_write_downlink_20ms(s_audio, lb->spk_320, 0U);
    size_t queued_before = bk_audio_session_get_queued_frames(s_audio);
    bk_err_t flush_err = bk_audio_session_flush(s_audio);
    size_t queued_after = bk_audio_session_get_queued_frames(s_audio);
    uint32_t epoch_after = bk_audio_session_get_epoch(s_audio);
    bk_err_t stale_err = bk_audio_session_write_downlink_20ms_epoch(
        s_audio, epoch_before, lb->spk_320, 0U);

    LOGI("robot_audio_loop done (%ds): opus_pkts=%u flush=%d queued=%u->%u epoch=%u->%u stale=%d\r\n",
         seconds, (unsigned)packets_looped, (int)flush_err,
         (unsigned)queued_before, (unsigned)queued_after,
         (unsigned)epoch_before, (unsigned)epoch_after, (int)stale_err);
    set_status_text("Robot | IDLE", BK_ROBOT_EMOTION_NEUTRAL);

    bk_port_free(lb);
    opus_encoder_destroy(enc);
    opus_decoder_destroy(dec);
    s_audio_loop_running = false;
    rtos_delete_thread(NULL);
}

static void robot_audio_loop_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    if (s_audio == NULL) {
        LOGE("s_audio not initialized\r\n");
        return;
    }
    if (s_audio_loop_running) {
        LOGW("robot_audio_loop already running\r\n");
        return;
    }

    int seconds = 3;
    if (argc >= 2) {
        int parsed = atoi(argv[1]);
        if (parsed > 0 && parsed <= 30) {
            seconds = parsed;
        }
    }

    s_audio_loop_running = true;
    beken_thread_t th = NULL;
    if (rtos_create_thread(&th, BEKEN_DEFAULT_WORKER_PRIORITY, "aud_loop",
                           (beken_thread_function_t)robot_audio_loop_task, 40960,
                           (void *)(uintptr_t)seconds) != BK_OK) {
        s_audio_loop_running = false;
        LOGE("create aud_loop task failed\r\n");
    }
}

static void start_softap_provisioning(void);

static bool wait_for_sta_ip(uint32_t timeout_ms)
{
    uint32_t waited = 0U;
    while (waited < timeout_ms) {
        netif_ip4_config_t ip4 = {0};
        if (bk_netif_get_ip4_config(NETIF_IF_STA, &ip4) == BK_OK &&
            ip4.ip[0] != '\0' && strcmp(ip4.ip, "0.0.0.0") != 0) {
            LOGI("STA IP ready: %s\r\n", ip4.ip);
            return true;
        }
        rtos_delay_milliseconds(250);
        waited += 250U;
    }
    return false;
}

static void run_online_ota_and_ws(void)
{
    char dev_id[ROBOT_LINK_DEVICE_ID_LEN];
    char cli_id[ROBOT_LINK_CLIENT_ID_LEN];
    get_device_identity(dev_id, sizeof(dev_id), cli_id, sizeof(cli_id));

    if (s_net != NULL) {
        (void)bk_net_notify_dhcp_bound(s_net, 0xC0A80101U);
    }

    s_app_state = ROBOT_STATE_CONNECTING;
    set_status_text("Robot | SNTP Sync...", BK_ROBOT_EMOTION_THINKING);
    if (bk_xiaozhi_sync_time_sntp(s_net, 4000) != BK_OK) {
        LOGE("SNTP sync failed\r\n");
        set_status_text("Robot | SNTP Fail", BK_ROBOT_EMOTION_NEUTRAL);
        robot_link_release_work(s_link);
        return;
    }

    set_status_text("Robot | OTA Check...", BK_ROBOT_EMOTION_THINKING);
    bk_xiaozhi_ota_config_t ota_cfg = {
        .ota_url = (s_ota_url_buf[0] != '\0') ? s_ota_url_buf : BK_XIAOZHI_OFFICIAL_OTA_URL,
        .net = s_net,
        .device_id = dev_id,
        .client_id = cli_id,
        .app_version = "1.0.0",
        .board_type = "bk7259-robot",
        .board_name = "bk7259-robot",
        .timeout_ms = 8000,
    };
    bk_xiaozhi_ota_result_t res;
    if (bk_xiaozhi_ota_check(&ota_cfg, &res) != BK_OK) {
        LOGE("bk_xiaozhi_ota_check failed\r\n");
        set_status_text("Robot | OTA Fail", BK_ROBOT_EMOTION_NEUTRAL);
        robot_link_release_work(s_link);
        return;
    }

    LOGI("OTA ok: has_ws=%d url=%s has_act=%d code=%s\r\n",
         (int)res.has_websocket, res.websocket_url,
         (int)res.has_activation, res.activation_code);

    if (res.has_activation) {
        s_app_state = ROBOT_STATE_ACTIVATING;
        char act_lbl[64];
        snprintf(act_lbl, sizeof(act_lbl), "Activate: %s", res.activation_code);
        set_status_text(act_lbl, BK_ROBOT_EMOTION_HAPPY);
    }

    if (res.has_websocket) {
        robot_link_connect_req_t req;
        if (robot_fill_connect(&req, res.websocket_url, res.websocket_token, dev_id, cli_id,
                               !res.has_activation) == BK_OK &&
            robot_link_submit_connect(s_link, &req) == BK_OK) {
            LOGI("OTA websocket request queued for robot_task\r\n");
            return;
        }
        LOGE("OTA websocket request rejected\r\n");
    }
    robot_link_release_work(s_link);
}

static void auto_online_task(void *arg)
{
    (void)arg;
    if (wait_for_sta_ip(15000)) {
        if (s_link != NULL && robot_link_acquire_work(s_link) == BK_OK) {
            run_online_ota_and_ws();
        } else {
            LOGW("link busy, skipping online OTA\r\n");
        }
    } else {
        LOGW("STA IP timeout, falling back to SoftAP provisioning\r\n");
        start_softap_provisioning();
    }
    rtos_delete_thread(NULL);
}

static void on_softap_configured(const char *ssid, const char *password, void *ctx)
{
    (void)ctx;
    LOGI("SoftAP configured: ssid=%s, connecting STA...\r\n", ssid);
    save_wifi_to_flash(ssid, password);
    hide_prov_qr();
    s_app_state = ROBOT_STATE_CONNECTING;
    set_status_text("Robot | Wi-Fi Connecting...", BK_ROBOT_EMOTION_THINKING);
    (void)demo_sta_app_init((char *)ssid, (char *)password);
    (void)rtos_create_thread(NULL, BEKEN_DEFAULT_WORKER_PRIORITY, "xz_online",
                             (beken_thread_function_t)auto_online_task, 16384, NULL);
}

static void start_softap_provisioning(void)
{
    char ap_ssid[33] = {0};
    char ap_ip[20] = {0};
    bk_softap_prov_config_t cfg = {
        .net = s_net,
        .ap_ssid_prefix = "Xiaozhi",
        .on_configured = on_softap_configured,
    };
    if (bk_softap_prov_start(&cfg, ap_ssid, sizeof(ap_ssid), ap_ip, sizeof(ap_ip)) != BK_OK) {
        LOGE("bk_softap_prov_start failed\r\n");
        return;
    }
    s_app_state = ROBOT_STATE_WIFI_CONFIGURING;
    char qr_text[96];
    char lbl[96];
    snprintf(qr_text, sizeof(qr_text), "WIFI:T:nopass;S:%s;;", ap_ssid);
    snprintf(lbl, sizeof(lbl), "AP: %s | http://%s", ap_ssid, ap_ip);
    show_prov_qr(qr_text, lbl);
    LOGI("PASS: Phase 3 SoftAP portal ready (%s @ http://%s/)\r\n", ap_ssid, ap_ip);
}

static void auto_boot_task(void *arg)
{
    (void)arg;
    rtos_delay_milliseconds(500);
    bk_net_credential_t cred = {0};
    bool has_cred = load_wifi_from_flash(cred.ssid, sizeof(cred.ssid), cred.psk, sizeof(cred.psk));
    if (!has_cred && s_net != NULL && bk_net_get_saved_credential_count(s_net) > 0U) {
        has_cred = (bk_net_get_credential_by_index(s_net, 0U, &cred) == BK_OK && cred.ssid[0] != '\0');
    }
    if (!has_cred) {
        LOGI("No saved Wi-Fi credentials -> entering SoftAP provisioning automatically\r\n");
        start_softap_provisioning();
        rtos_delete_thread(NULL);
        return;
    }

    if (s_net != NULL) {
        (void)bk_net_save_credential(s_net, cred.ssid, cred.psk);
    }
    LOGI("Found saved Wi-Fi '%s' -> connecting STA automatically\r\n", cred.ssid);
    s_app_state = ROBOT_STATE_CONNECTING;
    set_status_text("Robot | Wi-Fi Connecting...", BK_ROBOT_EMOTION_THINKING);
    (void)bk_net_start_provisioning(s_net);
    (void)bk_net_complete_provisioning(s_net, cred.ssid, cred.psk);
    (void)demo_sta_app_init(cred.ssid, cred.psk);

    if (wait_for_sta_ip(15000)) {
        if (s_link != NULL && robot_link_acquire_work(s_link) == BK_OK) {
            run_online_ota_and_ws();
        } else {
            LOGW("link busy, skipping boot OTA\r\n");
        }
    } else {
        LOGW("Saved Wi-Fi '%s' failed -> entering SoftAP provisioning\r\n", cred.ssid);
        start_softap_provisioning();
    }
    rtos_delete_thread(NULL);
}

static void robot_prov_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    start_softap_provisioning();
}

static void robot_prov_stop_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    bk_softap_prov_stop();
    hide_prov_qr();
    set_status_text("Robot | IDLE", BK_ROBOT_EMOTION_NEUTRAL);
}

static void robot_listen_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    if (s_xz == NULL || s_ws == NULL || !bk_ws_transport_is_connected(s_ws)) {
        LOGW("WS not connected\r\n");
        return;
    }
    s_app_state = ROBOT_STATE_LISTENING;
    set_status_text("Listening...", BK_ROBOT_EMOTION_THINKING);
    bk_err_t err = bk_xiaozhi_send_listen_start(s_xz, BK_XIAOZHI_LISTEN_MODE_AUTO);
    LOGI("listen_start=%d\r\n", (int)err);
}

static void robot_abort_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    if (s_xz == NULL) {
        return;
    }
    bk_err_t err = bk_xiaozhi_send_abort(s_xz, "user_interrupt");
    s_app_state = ROBOT_STATE_IDLE;
    set_status_text("Aborted", BK_ROBOT_EMOTION_NEUTRAL);
    LOGI("abort=%d epoch=%u\r\n", (int)err, s_audio ? (unsigned)bk_audio_session_get_epoch(s_audio) : 0U);
}

static const struct cli_command s_robot_cmds[] = {
    {"robot_prov", "start Xiaozhi SoftAP web provisioning + QR", robot_prov_cmd},
    {"robot_prov_stop", "stop SoftAP provisioning", robot_prov_stop_cmd},
    {"robot_listen", "start Xiaozhi listen state", robot_listen_cmd},
    {"robot_abort", "abort speaking and flush audio", robot_abort_cmd},
    {"robot_wifi", "connect Wi-Fi STA: robot_wifi <ssid> <pass>", robot_wifi_cmd},
    {"robot_wifi_clear", "clear saved Wi-Fi credentials from flash", robot_wifi_clear_cmd},
    {"robot_ota", "sync SNTP, check Xiaozhi OTA, connect WSS: robot_ota [url]", robot_ota_cmd},
    {"robot_ws", "connect Xiaozhi WS/WSS: robot_ws <uri> [token]", robot_ws_cmd},
    {"robot_status", "show xiaozhi_robot status", robot_status_cmd},
    {"robot_audio_loop", "DMIC->Opus->Session->Speaker loopback: robot_audio_loop [seconds]", robot_audio_loop_cmd},
};

static uint64_t robot_deadline_ms(uint32_t timeout_ms)
{
    uint64_t now = bk_port_get_time_ms();
    if ((uint64_t)timeout_ms > (UINT64_MAX - now)) {
        return UINT64_MAX;
    }
    return now + (uint64_t)timeout_ms;
}

static void robot_apply_pending_connect(void)
{
    robot_link_connect_req_t req;
    if (s_link == NULL || !robot_link_take_connect(s_link, &req)) {
        return;
    }

    bool parked = false;
    if (robot_link_uplink_running(s_link)) {
        s_uplink_stop = true;
        parked = true;
        uint64_t deadline = robot_deadline_ms(2000U);
        while (robot_link_uplink_running(s_link) && bk_port_get_time_ms() < deadline) {
            rtos_delay_milliseconds(10);
        }
        if (robot_link_uplink_running(s_link)) {
            s_uplink_stop = false;
            LOGE("uplink still using the socket; keeping the current session\r\n");
            robot_link_release_work(s_link);
            return;
        }
    }

    bk_ws_transport_handle_t new_ws = NULL;
    bk_xiaozhi_handle_t new_xz = NULL;
    if (create_xiaozhi_pair(req.uri, req.token, req.device_id, req.client_id, &new_ws, &new_xz) != BK_OK ||
        connect_xiaozhi_pair(new_ws, new_xz) != BK_OK) {
        destroy_xiaozhi_pair(new_ws, new_xz);
        if (parked) {
            s_uplink_stop = false;
        }
        robot_link_release_work(s_link);
        return;
    }

    void *old_ws = NULL;
    void *old_xz = NULL;
    if (robot_link_exchange(s_link, new_ws, new_xz, &old_ws, &old_xz) != BK_OK) {
        destroy_xiaozhi_pair(new_ws, new_xz);
        if (parked) {
            s_uplink_stop = false;
        }
        robot_link_release_work(s_link);
        return;
    }
    if (old_xz != NULL && old_xz != new_xz) {
        bk_xiaozhi_destroy((bk_xiaozhi_handle_t)old_xz);
    }
    if (old_ws != NULL && old_ws != new_ws) {
        bk_ws_transport_destroy((bk_ws_transport_handle_t)old_ws);
    }
    s_ws = new_ws;
    s_xz = new_xz;
    if (req.start_voice) {
        s_app_state = ROBOT_STATE_IDLE;
        s_need_voice_start = true;
    }
    if (parked) {
        s_uplink_stop = false;
    }
    robot_link_release_work(s_link);
    LOGI("robot_task published a new Xiaozhi session\r\n");
}

static void robot_task(void *arg)
{
    (void)arg;
    if (robot_link_init(&s_link) != BK_OK) {
        LOGE("robot_link_init failed\r\n");
        goto out;
    }
    net_ipv4stack_init();

    if (bk_board_init(BK_BOARD_PROFILE_ROBOT) != BK_OK) {
        LOGE("bk_board_init failed\r\n");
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
        (size_t)QR_OVERLAY_SIZE * (size_t)QR_OVERLAY_SIZE * sizeof(uint16_t),
        BK_MEM_CAP_PSRAM,
        "qr_ovl");

    const size_t fb_bytes = (size_t)DISP_COMP_W * (size_t)DISP_COMP_H;
    void *fb0 = bk_port_malloc(fb_bytes, BK_MEM_CAP_PSRAM_SLAB_CODED, "lv_fb0");
    void *fb1 = bk_port_malloc(fb_bytes, BK_MEM_CAP_PSRAM_SLAB_UNCODED, "lv_fb1");
    if (fb0 == NULL || fb1 == NULL) {
        LOGE("Slab framebuffer alloc failed\r\n");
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
    drv_tp_open(lv_cfg.width, lv_cfg.height, TP_MIRROR_NONE);
#endif

    load_volume_from_flash();
    (void)bk_ui_core_create(&s_ui_core);
    lv_vendor_disp_lock();
    build_robot_ui();
    lv_vendor_disp_unlock();
    lv_vendor_start();

    (void)bk_storage_open(NULL, &s_storage);
    bk_event_loop_config_t ev_cfg = {
        .queue_depth = 16,
        .worker_stack_size = 4096,
        .worker_name = "robot_evt",
    };
    (void)bk_event_loop_create(&ev_cfg, &s_loop);

    bk_net_config_t net_cfg = {
        .event_loop = s_loop,
        .storage = s_storage,
        .sntp_timeout_ms = 5000,
    };
    (void)bk_net_create(&net_cfg, &s_net);

    bk_audio_session_config_t audio_cfg = {
        .downlink_ring_frames = 350,
        .enable_aec = false,
    };
    if (bk_audio_session_create(&audio_cfg, &s_audio) != BK_OK) {
        LOGE("bk_audio_session_create failed\r\n");
        goto out;
    }

    /* Offline self-check: create WS transport + Xiaozhi session to verify libopus + MCP path */
    bk_ws_transport_config_t init_ws_cfg = {
        .uri = "ws://127.0.0.1:8080/xiaozhi/v1/",
        .net = s_net,
        .allow_plain_ws = true,
        .auth_token = "demo-token",
        .protocol_version = 1,
        .device_id = "bk7259-robot-01",
        .client_id = "bk-open-framework",
        .require_xiaozhi_headers = true,
        .rx_cb = on_ws_rx,
        .disconnect_cb = on_ws_disconnect,
    };
    if (bk_ws_transport_create(&init_ws_cfg, &s_ws) != BK_OK) {
        LOGE("bk_ws_transport_create failed\r\n");
        goto out;
    }
    bk_xiaozhi_config_t xz_cfg = {
        .ws = s_ws,
        .audio_session = s_audio,
        .mcp_cb = on_mcp_tool,
    };
    if (bk_xiaozhi_create(&xz_cfg, &s_xz) != BK_OK) {
        LOGE("bk_xiaozhi_create failed\r\n");
        bk_ws_transport_destroy(s_ws);
        s_ws = NULL;
        goto out;
    }
    void *published_ws = NULL;
    void *published_xz = NULL;
    if (robot_link_exchange(s_link, s_ws, s_xz, &published_ws, &published_xz) != BK_OK) {
        LOGE("robot_link_exchange failed\r\n");
        destroy_xiaozhi_pair(s_ws, s_xz);
        s_ws = NULL;
        s_xz = NULL;
        goto out;
    }
    if (published_xz != NULL && published_xz != s_xz) {
        bk_xiaozhi_destroy((bk_xiaozhi_handle_t)published_xz);
    }
    if (published_ws != NULL && published_ws != s_ws) {
        bk_ws_transport_destroy((bk_ws_transport_handle_t)published_ws);
    }

    const char *mcp_req = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{}}";
    (void)bk_xiaozhi_on_text_frame(s_xz, mcp_req, strlen(mcp_req));

    (void)cli_register_commands(s_robot_cmds, sizeof(s_robot_cmds) / sizeof(s_robot_cmds[0]));

    LOGI("PASS: example xiaozhi_robot (display + audio_session + libopus=%d + xiaozhi_mcp ready)\r\n",
         (int)bk_xiaozhi_is_native_libopus_loaded(s_xz));

    (void)rtos_create_thread(NULL, BEKEN_DEFAULT_WORKER_PRIORITY, "xz_boot",
                             (beken_thread_function_t)auto_boot_task, 16384, NULL);

    uint64_t tick_ms = 0;
    uint64_t last_reconn_ms = 0;
    while (true) {
        if (s_need_voice_start) {
            s_need_voice_start = false;
            rtos_delay_milliseconds(100);
            start_voice_streaming();
        }
        if (s_link != NULL && robot_link_has_connect(s_link)) {
            robot_apply_pending_connect();
        } else if (s_ws != NULL && bk_ws_transport_is_connected(s_ws)) {
            int max_drain = (s_app_state == ROBOT_STATE_SPEAKING) ? 6 : 2;
            for (int d = 0; d < max_drain; d++) {
                if (bk_ws_transport_poll(s_ws, (d == 0) ? 10 : 0) != BK_OK) {
                    break;
                }
            }
            rtos_delay_milliseconds((s_app_state == ROBOT_STATE_SPEAKING) ? 4 : 15);
        } else {
            if (s_voice_running && s_app_state != ROBOT_STATE_WIFI_CONFIGURING &&
                (tick_ms - last_reconn_ms) >= 3000ULL) {
                last_reconn_ms = tick_ms;
                LOGI("WS disconnected in voice mode -> reconnecting Xiaozhi...\r\n");
                if (s_link != NULL && robot_link_acquire_work(s_link) == BK_OK) {
                    (void)robot_spawn_held_worker("xz_reconn");
                } else {
                    LOGW("reconnect skipped; link work is already held\r\n");
                }
            }
            rtos_delay_milliseconds(50);
        }

        bk_robot_face_frame_t frame = {0};
        bool speaking = (s_emotion == BK_ROBOT_EMOTION_SPEAKING);
        (void)bk_robot_face_tick_ms(s_ui_core, tick_ms, speaking, &frame);
        s_ui_tick_ms = tick_ms;
        if (s_vol_save_pending && tick_ms >= s_vol_save_at_ms) {
            s_vol_save_pending = false;
            save_volume_to_flash(s_speaker_volume);
        }
        char status_text[ROBOT_LINK_STATUS_LEN];
        status_text[0] = '\0';
        bool apply_status = s_ui_dirty && s_link != NULL &&
                            robot_link_copy_status(s_link, status_text, sizeof(status_text)) == BK_OK;
        lv_vendor_disp_lock();
        if (s_vol_popup != NULL && s_vol_popup_hide_ms != 0ULL && tick_ms >= s_vol_popup_hide_ms) {
            s_vol_popup_hide_ms = 0ULL;
            lv_obj_add_flag(s_vol_popup, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_ui_dirty) {
            s_ui_dirty = false;
            update_volume_ui_locked(s_speaker_volume);
            if (apply_status && s_status_lbl != NULL) {
                lv_label_set_text(s_status_lbl, status_text);
            }
        }
        if (s_eye_l != NULL && s_eye_r != NULL && s_mouth != NULL) {
            int32_t eye_h = 10 + ((int32_t)frame.left_eye_open_pct * 56) / 100;
            int32_t mouth_h = 8 + ((int32_t)frame.mouth_open_pct * 22) / 100;
            lv_obj_set_height(s_eye_l, eye_h);
            lv_obj_set_height(s_eye_r, eye_h);
            lv_obj_set_height(s_mouth, mouth_h);
        }
        lv_vendor_disp_unlock();
        tick_ms += 50;
    }

out:
    if (s_link != NULL) {
        robot_link_deinit(s_link);
        s_link = NULL;
    }
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex_robot",
                           (beken_thread_function_t)robot_task, 12288, NULL) != BK_OK) {
        LOGE("create ex_robot task failed\r\n");
        return -1;
    }
    return 0;
}
