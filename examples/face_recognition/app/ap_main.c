/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <bk_private/bk_cli.h>
#include <components/log.h>
#include <components/system.h>
#include <driver/gpio.h>
#include "gpio_driver.h"
#include <modules/pm.h>
#include <os/mem.h>
#include <os/os.h>

#include <components/bk_camera_bus.h>
#include <components/bk_camera_configs.h>
#include <components/bk_camera_isp_ctlr.h>
#include <components/bk_camera_sensor.h>
#include <components/bk_display.h>
#include <components/bk_display_bus.h>
#include <components/bk_flexa_bond.h>
#include <components/bk_frame_buffer.h>
#include <components/bk_gpu.h>
#include <components/bk_gpu_ctlr.h>
#include <components/bk_isp_camera.h>
#include <components/bk_lcd_panel.h>
#include <driver/isp.h>
#include <driver/isp_types.h>
#include <components/bk_audio/audio_pipeline/audio_pipeline.h>
#include <components/bk_audio/audio_streams/onboard_speaker_stream_v2.h>
#include <components/bk_audio/audio_streams/raw_stream.h>
#include "media_service.h"

#include "ff.h"
#include <cache.h>
#include "adc_key_main.h"
#if CONFIG_TP
#include <driver/drv_tp.h>
#endif

#include "bk_board.h"
#include "face_algo.h"
#include "face_npu_engine.h"
#include "face_ui_osd.h"
#include "face_unlock_voice.h"
#include "face_wifi_stream.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("board_pins.h")
#include "board_pins.h"
#endif
#endif

extern const bk_display_dsi_panel_t lcd_device_jd9855_mipi_320x385;

#ifndef BOARD_PIN_PERIPH_3V3
#define BOARD_PIN_PERIPH_3V3 (-1)
#endif
#ifndef BOARD_SD_NAND_PWR_GPIO
#define BOARD_SD_NAND_PWR_GPIO (-1)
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
#ifndef BOARD_CAM_I2C_ID
#define BOARD_CAM_I2C_ID 0
#endif
#ifndef BOARD_CAM_I2C_SCL_GPIO
#define BOARD_CAM_I2C_SCL_GPIO (-1)
#endif
#ifndef BOARD_CAM_I2C_SDA_GPIO
#define BOARD_CAM_I2C_SDA_GPIO (-1)
#endif
#ifndef BOARD_CAM_RST_GPIO
#define BOARD_CAM_RST_GPIO (-1)
#endif
#ifndef BOARD_CAM_PWDN_GPIO
#define BOARD_CAM_PWDN_GPIO (-1)
#endif
#ifndef BOARD_CAM_XCLK_GPIO
#define BOARD_CAM_XCLK_GPIO (-1)
#endif
#ifndef BOARD_AUDIO_PA_GPIO
#define BOARD_AUDIO_PA_GPIO (-1)
#endif
#ifndef BOARD_AUDIO_PA_ACTIVE_HIGH
#define BOARD_AUDIO_PA_ACTIVE_HIGH 1
#endif

#define TAG "face_app"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define ISP_MP_W              1280U
#define ISP_MP_H              720U
#define ISP_MP_NV12_BYTES     (ISP_MP_W * ISP_MP_H * 3U / 2U)
#define ISP_MP_FLEXA_LINES    16U
#define ISP_MP_FLEXA_BLOCKS   ((ISP_MP_H + ISP_MP_FLEXA_LINES - 1U) / ISP_MP_FLEXA_LINES)
#define ISP_PREVIEW_W         400U
#define ISP_PREVIEW_H         320U
#define PREVIEW_ROTATE        270U
#define SP_READ_TIMEOUT_MS    1000U
#define DETECT_LOG_PERIOD_MS  2000U
#define NN_REQ_TIMEOUT_MS     5000U

#define FACE_DB_DIR           "1:/faces"
#define FACE_DB_PATH          "1:/faces/face_db.bin"
#define FACE_DB_TMP_PATH      "1:/faces/face_db.tmp"
#define FACE_DB_BAK_PATH      "1:/faces/face_db.bak"

#define TONE_SAMPLE_RATE      16000U
#define TONE_FRAME_SAMPLES    320U /* 20 ms mono @ 16 kHz */
#define UNLOCK_WAV_SD_PATH    "1:/audio/unlock.wav"
#define SPEAKER_DIG_GAIN_90   (-0.9f) /* ~90% linear volume: 20*log10(0.90) */

typedef enum {
    LOCK_TONE_UNLOCK = 0,
    LOCK_TONE_DENY,
    LOCK_TONE_ENROLL_OK,
    LOCK_TONE_DELETE_OK,
} lock_tone_t;

typedef struct {
    uint16_t freq_hz;
    uint16_t duration_ms;
} tone_note_t;

typedef enum {
    NN_REQ_NONE = 0,
    NN_REQ_ENROLL,
    NN_REQ_VERIFY,
} nn_req_type_t;

typedef struct {
    nn_req_type_t type;
    uint32_t target_id;
    int status;
    bk_face_match_t match;
    uint32_t assigned_id;
    uint32_t sample_count;
} nn_req_t;

static bk_display_bus_handle_t s_dsi_bus = NULL;
static bk_avdk_lcd_panel_handle_t s_panel = NULL;
static bk_display_ctlr_handle_t s_dpu = NULL;
static bk_gpu_ctlr_handle_t s_gpu = NULL;
static beken_semaphore_t s_gpu_done_sem = NULL;
static bk_isp_camera_ctlr_handle_t s_isp_ctlr = NULL;
static uint8_t *s_mp_frame = NULL;
static uint8_t *s_mp_snap = NULL;
static beken_mutex_t s_mp_frame_lock = NULL;
static beken_semaphore_t s_mp_snap_done_sem = NULL;
static volatile bool s_mp_snap_req = false;
static volatile bool s_mp_snap_valid = false;
static volatile uint32_t s_mp_extract_ok = 0U;
static volatile uint32_t s_mp_extract_fallback = 0U;

#define MP_SNAP_WAIT_MS  200U

static FATFS *s_fs = NULL;
static bool s_sd_mounted = false;
static bool s_det_file_ok = false;
static bool s_ver_file_ok = false;
static uint32_t s_det_file_size = 0U;
static uint32_t s_ver_file_size = 0U;

static volatile uint32_t s_preview_frames = 0U;
static volatile uint32_t s_nn_frames = 0U;
static volatile uint32_t s_nn_fps_x10 = 0U;
static volatile bool s_nn_running = false;

static beken_mutex_t s_lock = NULL;
static beken_mutex_t s_audio_lock = NULL;
static beken_semaphore_t s_req_done_sem = NULL;
static nn_req_t s_req = { 0 };

static bk_face_db_t *s_face_db = NULL;
static uint8_t *s_sp_frame = NULL;
static bk_face_detection_t *s_dets_buf = NULL;
static bool s_has_last_det = false;
static bk_face_detection_t s_last_det = { 0 };

static volatile bool s_auto_lock_enabled = true;
static bk_face_lock_fsm_t s_lock_fsm;
static volatile uint32_t s_unlock_count = 0U;
static volatile uint32_t s_deny_count = 0U;
static volatile uint32_t s_audio_min_psram = 0U;

static bk_face_ui_t s_ui;
static beken_queue_t s_key_queue = NULL;
static uint32_t s_last_det_count = 0U;
static bool s_has_pending_emb = false;
static float s_pending_emb[BK_FACE_EMBEDDING_DIM];
static uint16_t *s_frozen_frame = NULL;
static volatile bool s_freeze_capture_req = false;
static volatile bool s_frozen_frame_valid = false;
static bool s_adc_keys_ok = false;
static bool s_tp_ok = false;
static uint32_t s_last_tap_ms = 0U;
static bool s_tp_was_down = false;

#define OSD_FRAME_BYTES  (BK_OSD_PHYS_W * BK_OSD_PHYS_H * sizeof(uint16_t))

typedef struct {
    const char *name;
    bk_face_ui_key_t short_key;
    bk_face_ui_key_t long_key;
} robot_key_ctx_t;

static const robot_key_ctx_t k_key_ctxs[4] = {
    { "S2", BK_UI_KEY_S2_SHORT, BK_UI_KEY_S2_LONG },
    { "S3", BK_UI_KEY_S3_SHORT, BK_UI_KEY_S3_LONG },
    { "S4", BK_UI_KEY_S4_SHORT, BK_UI_KEY_NONE    },
    { "S5", BK_UI_KEY_S5_SHORT, BK_UI_KEY_NONE    },
};
static adc_key_handle_t s_adc_key_handles[4] = { NULL };

static void push_ui_key(bk_face_ui_key_t key)
{
    if (key == BK_UI_KEY_NONE || s_key_queue == NULL) {
        return;
    }
    uint8_t ev = (uint8_t)key;
    (void)rtos_push_to_queue(&s_key_queue, &ev, 0);
}

static void on_adc_key_short(void *user_data)
{
    const robot_key_ctx_t *ctx = (const robot_key_ctx_t *)user_data;
    if (ctx != NULL) {
        LOGI("KEY %s short press\r\n", ctx->name);
        push_ui_key(ctx->short_key);
    }
}

static void on_adc_key_long(void *user_data)
{
    const robot_key_ctx_t *ctx = (const robot_key_ctx_t *)user_data;
    if (ctx != NULL && ctx->long_key != BK_UI_KEY_NONE) {
        LOGI("KEY %s long press\r\n", ctx->name);
        push_ui_key(ctx->long_key);
    }
}

static void init_robot_adc_keys(void)
{
    typedef struct {
        adc_key_id_t key_id;
        gpio_id_t gpio_id;
        adc_chan_t chan;
        uint16_t low_mv;
        uint16_t high_mv;
    } key_hw_t;

    static const key_hw_t k_hw[4] = {
        { 2U, (gpio_id_t)13, (adc_chan_t)15,  500U, 1500U }, /* S2 */
        { 3U, (gpio_id_t)13, (adc_chan_t)15, 4500U, 6000U }, /* S3 */
        { 4U, (gpio_id_t)28, (adc_chan_t)4,   500U, 1500U }, /* S4 */
        { 5U, (gpio_id_t)28, (adc_chan_t)4,  4500U, 6000U }, /* S5 */
    };

    adc_key_driver_config_t drv_cfg = {
        .size = sizeof(adc_key_driver_config_t),
        .version = ADC_KEY_CONFIG_VERSION,
        .sample_period_ms = 20U,
        .max_channels = 2U,
        .max_items = 4U,
    };
    bk_err_t ret = bk_adc_key_init_ex(&drv_cfg);
    if (ret != BK_OK) {
        LOGW("bk_adc_key_init_ex failed ret=%d (CLI face_key still available)\r\n", (int)ret);
        return;
    }

    for (size_t i = 0U; i < 4U; i++) {
        adc_key_item_config_ex_t item = {
            .size = sizeof(adc_key_item_config_ex_t),
            .version = ADC_KEY_CONFIG_VERSION,
            .key_id = k_hw[i].key_id,
            .gpio_id = k_hw[i].gpio_id,
            .adc_chan = k_hw[i].chan,
            .lowest_level = k_hw[i].low_mv,
            .highest_level = k_hw[i].high_mv,
            .short_press_cb = on_adc_key_short,
            .double_press_cb = NULL,
            .long_press_cb = (k_key_ctxs[i].long_key != BK_UI_KEY_NONE) ? on_adc_key_long : NULL,
            .hold_press_cb = NULL,
            .user_data = (void *)&k_key_ctxs[i],
        };
        ret = bk_adc_key_item_configure_ex(&item, &s_adc_key_handles[i]);
        if (ret != BK_OK) {
            LOGW("ADC key %s register failed ret=%d\r\n", k_key_ctxs[i].name, (int)ret);
            (void)bk_adc_key_deinit_ex();
            return;
        }
    }

    s_adc_keys_ok = true;
    LOGI("ADC keys S2/S3(GPIO13 ch15) + S4/S5(GPIO28 ch4) ready\r\n");
}

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits_per_sample;
    uint32_t data_offset;
    uint32_t data_bytes;
} wav_pcm_info_t;

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8U));
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

/* Parse standard RIFF/WAVE PCM header (no transcoding needed). */
static bool parse_wav_pcm(const uint8_t *buf, size_t len, wav_pcm_info_t *out)
{
    if (buf == NULL || out == NULL || len < 44U) {
        return false;
    }
    if (memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) {
        return false;
    }
    os_memset(out, 0, sizeof(*out));
    bool got_fmt = false;
    bool got_data = false;
    size_t pos = 12U;
    while (pos + 8U <= len) {
        const uint8_t *ck = buf + pos;
        const uint32_t ck_sz = rd_le32(ck + 4);
        const size_t body_off = pos + 8U;
        if (memcmp(ck, "fmt ", 4) == 0 && ck_sz >= 16U && body_off + 16U <= len) {
            const uint16_t audio_fmt = rd_le16(buf + body_off);
            if (audio_fmt != 1U) { /* 1 = uncompressed PCM */
                return false;
            }
            out->channels = rd_le16(buf + body_off + 2U);
            out->sample_rate = rd_le32(buf + body_off + 4U);
            out->bits_per_sample = rd_le16(buf + body_off + 14U);
            got_fmt = true;
        } else if (memcmp(ck, "data", 4) == 0) {
            out->data_offset = (uint32_t)body_off;
            out->data_bytes = ck_sz;
            got_data = true;
            break;
        }
        const size_t step = (size_t)ck_sz + (ck_sz & 1U);
        if (body_off + step > len) {
            break;
        }
        pos = body_off + step;
    }
    return got_fmt && got_data && out->bits_per_sample == 16U &&
           (out->channels == 1U || out->channels == 2U) &&
           out->sample_rate >= 8000U && out->sample_rate <= 48000U &&
           out->data_bytes > 0U;
}

static bool play_wav_buffer_locked(const uint8_t *wav, size_t wav_len)
{
    wav_pcm_info_t info;
    if (!parse_wav_pcm(wav, wav_len, &info) ||
        info.data_offset >= wav_len) {
        return false;
    }
    uint32_t pcm_bytes = info.data_bytes;
    if ((size_t)info.data_offset + pcm_bytes > wav_len) {
        pcm_bytes = (uint32_t)(wav_len - info.data_offset);
    }

    const uint32_t frame_bytes = (info.sample_rate / 50U) * info.channels * 2U; /* 20 ms */
    audio_pipeline_cfg_t pipe_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    audio_pipeline_handle_t pipe = audio_pipeline_init(&pipe_cfg);
    if (pipe == NULL) {
        return false;
    }

    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_cfg.type = AUDIO_STREAM_WRITER;
    raw_cfg.out_block_size = (int)frame_bytes;
    raw_cfg.out_block_num = 2;
    audio_element_handle_t raw_wr = raw_stream_init(&raw_cfg);

    onboard_speaker_stream_cfg_t spk_cfg = ONBOARD_SPEAKER_STREAM_CFG_DEFAULT();
    spk_cfg.chl_num = (uint8_t)info.channels;
    /* Only main source [0] supports 8k..48k (incl. 24kHz); keep [1]/[2] at default 16kHz */
    spk_cfg.sample_rate[0] = info.sample_rate;
    spk_cfg.frame_size[0] = frame_bytes;
    spk_cfg.dig_gain = SPEAKER_DIG_GAIN_90;
    spk_cfg.pa_ctrl_en = true;
    spk_cfg.pa_ctrl_gpio = (uint16_t)BOARD_AUDIO_PA_GPIO;
    spk_cfg.pa_on_level = (uint8_t)BOARD_AUDIO_PA_ACTIVE_HIGH;
    spk_cfg.pa_on_delay = 10;
    spk_cfg.pa_off_delay = 10;
    audio_element_handle_t spk = onboard_speaker_stream_init(&spk_cfg);

    if (raw_wr == NULL || spk == NULL) {
        if (raw_wr != NULL) {
            audio_element_deinit(raw_wr);
        }
        if (spk != NULL) {
            audio_element_deinit(spk);
        }
        audio_pipeline_deinit(pipe);
        return false;
    }

    audio_pipeline_register(pipe, raw_wr, "raw_wr");
    audio_pipeline_register(pipe, spk, "spk");
    audio_pipeline_link(pipe, (const char *[]){"raw_wr", "spk"}, 2);
    audio_pipeline_run(pipe);

    const uint32_t cur_free = (uint32_t)rtos_get_psram_free_heap_size();
    if (s_audio_min_psram == 0U || cur_free < s_audio_min_psram) {
        s_audio_min_psram = cur_free;
    }

    const uint8_t *pcm = wav + info.data_offset;
    uint32_t off = 0U;
    static uint8_t tail_buf[1920]; /* guarded by s_audio_lock; avoid large stack frame on cli task */
    while (off < pcm_bytes) {
        uint32_t chunk = pcm_bytes - off;
        if (chunk >= frame_bytes) {
            (void)raw_stream_write(raw_wr, (char *)(pcm + off), (int)frame_bytes);
            off += frame_bytes;
        } else if (frame_bytes <= sizeof(tail_buf)) {
            os_memset(tail_buf, 0, frame_bytes);
            os_memcpy(tail_buf, pcm + off, chunk);
            (void)raw_stream_write(raw_wr, (char *)tail_buf, (int)frame_bytes);
            off = pcm_bytes;
        } else {
            break;
        }
    }
    rtos_delay_milliseconds(60);

    audio_pipeline_stop(pipe);
    audio_pipeline_wait_for_stop(pipe);
    audio_pipeline_terminate(pipe);
    audio_pipeline_unlink(pipe);
    audio_pipeline_deinit(pipe);
    return true;
}

static bool play_sd_wav_locked(const char *path)
{
    if (!s_sd_mounted || path == NULL) {
        return false;
    }
    FIL fp;
    if (f_open(&fp, path, FA_READ) != FR_OK) {
        return false;
    }
    const FSIZE_t fsz = f_size(&fp);
    if (fsz < 44U || fsz > (512U * 1024U)) {
        (void)f_close(&fp);
        return false;
    }
    uint8_t *buf = (uint8_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, (uint32_t)fsz);
    if (buf == NULL) {
        (void)f_close(&fp);
        return false;
    }
    UINT br = 0;
    bool ok = (f_read(&fp, buf, (UINT)fsz, &br) == FR_OK && br == (UINT)fsz);
    (void)f_close(&fp);
    if (ok) {
        ok = play_wav_buffer_locked(buf, (size_t)br);
    }
    bk_frame_buffer_free(buf);
    return ok;
}

static void play_lock_tone(lock_tone_t tone)
{
    if (BOARD_AUDIO_PA_GPIO < 0 || s_audio_lock == NULL) {
        return;
    }

    if (tone == LOCK_TONE_UNLOCK) {
        rtos_lock_mutex(&s_audio_lock);
        bool played = play_sd_wav_locked(UNLOCK_WAV_SD_PATH);
        if (!played) {
            played = play_wav_buffer_locked(k_face_unlock_wav, sizeof(k_face_unlock_wav));
        }
        rtos_unlock_mutex(&s_audio_lock);
        if (played) {
            return;
        }
    }

    static const tone_note_t k_unlock[] = { { 523U, 90U }, { 659U, 90U }, { 784U, 160U } };
    static const tone_note_t k_deny[]   = { { 330U, 110U }, { 0U, 60U }, { 262U, 150U } };
    static const tone_note_t k_enroll[] = { { 880U, 100U }, { 1046U, 130U } };
    static const tone_note_t k_delete[] = { { 659U, 90U }, { 440U, 120U } };

    const tone_note_t *notes = k_unlock;
    size_t note_count = sizeof(k_unlock) / sizeof(k_unlock[0]);
    switch (tone) {
        case LOCK_TONE_UNLOCK:
            notes = k_unlock;
            note_count = sizeof(k_unlock) / sizeof(k_unlock[0]);
            break;
        case LOCK_TONE_DENY:
            notes = k_deny;
            note_count = sizeof(k_deny) / sizeof(k_deny[0]);
            break;
        case LOCK_TONE_ENROLL_OK:
            notes = k_enroll;
            note_count = sizeof(k_enroll) / sizeof(k_enroll[0]);
            break;
        case LOCK_TONE_DELETE_OK:
            notes = k_delete;
            note_count = sizeof(k_delete) / sizeof(k_delete[0]);
            break;
        default:
            return;
    }

    rtos_lock_mutex(&s_audio_lock);

    audio_pipeline_cfg_t pipe_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    audio_pipeline_handle_t pipe = audio_pipeline_init(&pipe_cfg);
    if (pipe == NULL) {
        LOGW("audio_pipeline_init failed (psram_free=%uB)\r\n",
             (unsigned)rtos_get_psram_free_heap_size());
        rtos_unlock_mutex(&s_audio_lock);
        return;
    }

    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_cfg.type = AUDIO_STREAM_WRITER;
    raw_cfg.out_block_size = (int)(TONE_FRAME_SAMPLES * sizeof(int16_t));
    raw_cfg.out_block_num = 2;
    audio_element_handle_t raw_wr = raw_stream_init(&raw_cfg);

    onboard_speaker_stream_cfg_t spk_cfg = ONBOARD_SPEAKER_STREAM_CFG_DEFAULT();
    spk_cfg.chl_num = 1;
    for (uint32_t i = 0U; i < AUD_DAC_SOURCE_MAX; i++) {
        spk_cfg.sample_rate[i] = TONE_SAMPLE_RATE;
        spk_cfg.frame_size[i] = TONE_FRAME_SAMPLES * sizeof(int16_t);
    }
    spk_cfg.dig_gain = SPEAKER_DIG_GAIN_90;
    spk_cfg.pa_ctrl_en = true;
    spk_cfg.pa_ctrl_gpio = (uint16_t)BOARD_AUDIO_PA_GPIO;
    spk_cfg.pa_on_level = (uint8_t)BOARD_AUDIO_PA_ACTIVE_HIGH;
    spk_cfg.pa_on_delay = 10;
    spk_cfg.pa_off_delay = 10;
    audio_element_handle_t spk = onboard_speaker_stream_init(&spk_cfg);

    if (raw_wr == NULL || spk == NULL) {
        LOGW("speaker stream init failed (raw=%p spk=%p psram_free=%uB)\r\n",
             (void *)raw_wr, (void *)spk, (unsigned)rtos_get_psram_free_heap_size());
        if (raw_wr != NULL) {
            audio_element_deinit(raw_wr);
        }
        if (spk != NULL) {
            audio_element_deinit(spk);
        }
        audio_pipeline_deinit(pipe);
        rtos_unlock_mutex(&s_audio_lock);
        return;
    }

    audio_pipeline_register(pipe, raw_wr, "raw_wr");
    audio_pipeline_register(pipe, spk, "spk");
    audio_pipeline_link(pipe, (const char *[]){"raw_wr", "spk"}, 2);
    audio_pipeline_run(pipe);

    const uint32_t cur_free = (uint32_t)rtos_get_psram_free_heap_size();
    if (s_audio_min_psram == 0U || cur_free < s_audio_min_psram) {
        s_audio_min_psram = cur_free;
    }

    int16_t frame[TONE_FRAME_SAMPLES];
    const float two_pi = 6.28318530718f;
    for (size_t n = 0U; n < note_count; n++) {
        const uint32_t total_frames = (notes[n].duration_ms + 19U) / 20U;
        const float freq = (float)notes[n].freq_hz;
        uint32_t sample_idx = 0U;
        const uint32_t total_samples = total_frames * TONE_FRAME_SAMPLES;
        for (uint32_t f = 0U; f < total_frames; f++) {
            for (uint32_t s = 0U; s < TONE_FRAME_SAMPLES; s++, sample_idx++) {
                if (notes[n].freq_hz == 0U) {
                    frame[s] = 0;
                } else {
                    float env = 1.0f;
                    if (sample_idx < 64U) {
                        env = (float)sample_idx / 64.0f;
                    } else if (sample_idx + 64U > total_samples) {
                        env = (float)(total_samples - sample_idx) / 64.0f;
                    }
                    const float phase = two_pi * freq * ((float)sample_idx / (float)TONE_SAMPLE_RATE);
                    frame[s] = (int16_t)(18000.0f * env * sinf(phase));
                }
            }
            (void)raw_stream_write(raw_wr, (char *)frame, (int)sizeof(frame));
        }
    }
    rtos_delay_milliseconds(50);

    audio_pipeline_stop(pipe);
    audio_pipeline_wait_for_stop(pipe);
    audio_pipeline_terminate(pipe);
    audio_pipeline_unlink(pipe);
    audio_pipeline_deinit(pipe);

    rtos_unlock_mutex(&s_audio_lock);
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

static avdk_err_t camera_power_vote(bool enable)
{
    int state = enable ? PM_AUXLDO_ENABLE : PM_AUXLDO_DISABLE;
    pm_auxldo_ctrl_cfg_t cfg = {
        .ldo = AUXLDOS_SEL_1P8V,
        .out = PM_AUXLDO_1P8V_OUT_1P8V,
        .user = PM_AUXLDO_USER_CAMERA,
        .state = state,
    };
    avdk_err_t ret = bk_pm_auxldo_ctrl_vote(&cfg);
    if (ret != AVDK_ERR_OK) {
        return ret;
    }
    cfg = (pm_auxldo_ctrl_cfg_t){
        .ldo = AUXLDOS_SEL_1P2V,
        .out = PM_AUXLDO_1P2V_OUT_1P2V,
        .user = PM_AUXLDO_USER_CAMERA,
        .state = state,
    };
    ret = bk_pm_auxldo_ctrl_vote(&cfg);
    rtos_delay_milliseconds(2);
    return ret;
}

static bool mount_sd_nand_persistent(void)
{
    if (BOARD_SD_NAND_PWR_GPIO >= 0) {
        set_gpio_out(BOARD_SD_NAND_PWR_GPIO, true);
        rtos_delay_milliseconds(50);
    }

    s_fs = (FATFS *)os_malloc(sizeof(FATFS));
    if (s_fs == NULL) {
        LOGE("os_malloc(FATFS) failed\r\n");
        return false;
    }

    FRESULT fr = f_mount(s_fs, "1:", 1);
    if (fr != FR_OK) {
        LOGE("SD-NAND f_mount(\"1:\") failed fr=%d\r\n", (int)fr);
        os_free(s_fs);
        s_fs = NULL;
        return false;
    }

    s_sd_mounted = true;
    LOGI("SD-NAND mounted persistently at 1:/\r\n");

    FILINFO info;
    if (f_stat(BK_FACE_DETECT_MODEL_PATH, &info) == FR_OK) {
        s_det_file_ok = true;
        s_det_file_size = (uint32_t)info.fsize;
        LOGI("model OK: %s (%u bytes)\r\n", BK_FACE_DETECT_MODEL_PATH, (unsigned)s_det_file_size);
    } else {
        LOGW("model MISSING: %s\r\n", BK_FACE_DETECT_MODEL_PATH);
    }

    if (f_stat(BK_FACE_VERIFY_MODEL_PATH, &info) == FR_OK) {
        s_ver_file_ok = true;
        s_ver_file_size = (uint32_t)info.fsize;
        LOGI("model OK: %s (%u bytes)\r\n", BK_FACE_VERIFY_MODEL_PATH, (unsigned)s_ver_file_size);
    } else {
        LOGW("model MISSING: %s\r\n", BK_FACE_VERIFY_MODEL_PATH);
    }

    return true;
}

static int save_face_db_to_sd_locked(void)
{
    if (!s_sd_mounted || s_face_db == NULL) {
        return -1;
    }

    (void)f_mkdir(FACE_DB_DIR);

    const size_t need = bk_face_db_serialized_size(s_face_db);
    uint8_t *buf = (uint8_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, (uint32_t)need);
    if (buf == NULL) {
        LOGE("PSRAM malloc %u for face_db serialize failed\r\n", (unsigned)need);
        return -2;
    }

    size_t ser_len = 0U;
    if (bk_face_db_serialize(s_face_db, buf, need, &ser_len) != 0) {
        LOGE("bk_face_db_serialize failed\r\n");
        bk_frame_buffer_free(buf);
        return -3;
    }

    FIL *fp = (FIL *)os_malloc(sizeof(FIL));
    if (fp == NULL) {
        bk_frame_buffer_free(buf);
        return -4;
    }

    int rc = 0;
    FRESULT fr = f_open(fp, FACE_DB_TMP_PATH, FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) {
        LOGE("f_open(%s) failed fr=%d\r\n", FACE_DB_TMP_PATH, (int)fr);
        rc = -5;
        goto out;
    }

    UINT bw = 0U;
    fr = f_write(fp, buf, (UINT)ser_len, &bw);
    if (fr != FR_OK || bw != (UINT)ser_len) {
        LOGE("f_write(%s) failed fr=%d bw=%u/%u\r\n",
             FACE_DB_TMP_PATH, (int)fr, (unsigned)bw, (unsigned)ser_len);
        rc = -6;
    }
    if (rc == 0) {
        fr = f_sync(fp);
        if (fr != FR_OK) {
            LOGE("f_sync(%s) failed fr=%d\r\n", FACE_DB_TMP_PATH, (int)fr);
            rc = -7;
        }
    }
    FRESULT close_fr = f_close(fp);
    if (rc == 0 && close_fr != FR_OK) {
        LOGE("f_close(%s) failed fr=%d\r\n", FACE_DB_TMP_PATH, (int)close_fr);
        rc = -8;
    }

    if (rc == 0) {
        FILINFO st_info;
        const bool had_old = (f_stat(FACE_DB_PATH, &st_info) == FR_OK);
        if (had_old) {
            (void)f_unlink(FACE_DB_BAK_PATH);
            fr = f_rename(FACE_DB_PATH, FACE_DB_BAK_PATH);
            if (fr != FR_OK) {
                LOGE("f_rename(%s -> %s) failed fr=%d\r\n",
                     FACE_DB_PATH, FACE_DB_BAK_PATH, (int)fr);
                rc = -9;
            }
        }
        if (rc == 0) {
            fr = f_rename(FACE_DB_TMP_PATH, FACE_DB_PATH);
            if (fr != FR_OK) {
                LOGE("f_rename(%s -> %s) failed fr=%d\r\n",
                     FACE_DB_TMP_PATH, FACE_DB_PATH, (int)fr);
                if (had_old) {
                    (void)f_rename(FACE_DB_BAK_PATH, FACE_DB_PATH);
                }
                rc = -10;
            } else if (had_old) {
                (void)f_unlink(FACE_DB_BAK_PATH);
            }
        }
    } else {
        (void)f_unlink(FACE_DB_TMP_PATH);
    }

out:
    os_free(fp);
    bk_frame_buffer_free(buf);
    return rc;
}

static bool try_load_face_db_file(const char *path)
{
    FIL *fp = (FIL *)os_malloc(sizeof(FIL));
    if (fp == NULL) {
        return false;
    }

    FRESULT fr = f_open(fp, path, FA_READ);
    if (fr != FR_OK) {
        os_free(fp);
        return false;
    }

    const FSIZE_t fsize = f_size(fp);
    if (fsize == 0U || fsize > BK_FACE_DB_MAX_SERIALIZED_BYTES) {
        LOGW("ignoring %s: invalid size %u\r\n", path, (unsigned)fsize);
        (void)f_close(fp);
        os_free(fp);
        return false;
    }

    uint8_t *buf = (uint8_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, (uint32_t)fsize);
    if (buf == NULL) {
        LOGE("PSRAM malloc %u for %s load failed\r\n", (unsigned)fsize, path);
        (void)f_close(fp);
        os_free(fp);
        return false;
    }

    UINT br = 0U;
    fr = f_read(fp, buf, (UINT)fsize, &br);
    (void)f_close(fp);
    os_free(fp);

    if (fr != FR_OK || br != (UINT)fsize) {
        LOGW("read %s failed fr=%d br=%u/%u\r\n",
             path, (int)fr, (unsigned)br, (unsigned)fsize);
        bk_frame_buffer_free(buf);
        return false;
    }

    bool ok = false;
    rtos_lock_mutex(&s_lock);
    if (bk_face_db_deserialize(buf, (size_t)fsize, s_face_db) == 0) {
        LOGI("loaded %s (%u profiles)\r\n", path, (unsigned)s_face_db->profile_count);
        ok = true;
    } else {
        LOGW("corrupt %s (CRC/format check failed)\r\n", path);
    }
    rtos_unlock_mutex(&s_lock);

    bk_frame_buffer_free(buf);
    return ok;
}

static void load_face_db_from_sd(void)
{
    if (!s_sd_mounted || s_face_db == NULL) {
        return;
    }
    if (try_load_face_db_file(FACE_DB_PATH)) {
        return;
    }
    if (try_load_face_db_file(FACE_DB_BAK_PATH)) {
        LOGW("recovered face DB from %s\r\n", FACE_DB_BAK_PATH);
        return;
    }
    if (try_load_face_db_file(FACE_DB_TMP_PATH)) {
        LOGW("recovered face DB from %s\r\n", FACE_DB_TMP_PATH);
        return;
    }
    rtos_lock_mutex(&s_lock);
    bk_face_db_init(s_face_db);
    rtos_unlock_mutex(&s_lock);
    LOGI("no valid face DB on SD-NAND (starting empty)\r\n");
}

static void *gpu_frame_malloc(uint32_t size)
{
    return bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, size);
}

static avdk_err_t gpu_frame_free(void *ptr)
{
    if (ptr != NULL) {
        bk_frame_buffer_free(ptr);
    }
    return AVDK_ERR_OK;
}

static int dpu_flush_free_cb(void *ptr)
{
    if (ptr != NULL) {
        bk_frame_buffer_free(ptr);
    }
    return 0;
}

static void on_gpu_frame_done(void *frame, uint32_t frame_size, void *args)
{
    (void)args;
    if (frame != NULL && frame_size >= OSD_FRAME_BYTES && s_lock != NULL) {
        bk_face_ui_t ui_snap;
        bk_face_osd_det_t det_snap = { 0 };

        rtos_lock_mutex(&s_lock);
        ui_snap = s_ui;
        if (s_has_last_det) {
            det_snap.has_face = true;
            det_snap.face_count = s_last_det_count;
            det_snap.score = s_last_det.score;
            det_snap.x1 = s_last_det.x1;
            det_snap.y1 = s_last_det.y1;
            det_snap.x2 = s_last_det.x2;
            det_snap.y2 = s_last_det.y2;
            det_snap.quality_ok = (s_last_det_count == 1U) &&
                                  bk_face_is_quality_ok(s_last_det.score,
                                                        s_last_det.x1, s_last_det.y1,
                                                        s_last_det.x2, s_last_det.y2,
                                                        BK_FACE_DEFAULT_QUALITY_SCORE,
                                                        BK_FACE_DEFAULT_MIN_BOX_PX);
        }

        if (s_freeze_capture_req && s_frozen_frame != NULL) {
            os_memcpy(s_frozen_frame, frame, OSD_FRAME_BYTES);
            s_frozen_frame_valid = true;
            s_freeze_capture_req = false;
        }
        if (ui_snap.mode == BK_UI_MODE_ENROLL_CONFIRM &&
            s_frozen_frame != NULL && s_frozen_frame_valid) {
            os_memcpy(frame, s_frozen_frame, OSD_FRAME_BYTES);
        }

        bk_face_osd_render_rgb565((uint16_t *)frame, &ui_snap, s_face_db,
                                  &det_snap, rtos_get_time());
        rtos_unlock_mutex(&s_lock);
        (void)arch_dcache_flush_range(frame, frame_size);
    }

    if (s_dpu == NULL || bk_display_flush(s_dpu, frame, dpu_flush_free_cb) != AVDK_ERR_OK) {
        gpu_frame_free(frame);
        if (s_gpu_done_sem != NULL) {
            (void)rtos_set_semaphore(&s_gpu_done_sem);
        }
        return;
    }
    s_preview_frames++;
    if (s_gpu_done_sem != NULL) {
        (void)rtos_set_semaphore(&s_gpu_done_sem);
    }
}

/**
 * Prefer HD verify from a complete ISP MP frame via zero-copy pointer swap.
 * face_mp hands off the buffer only after bk_isp_camera_read() returns (no tear)
 * and before Wi-Fi swap (no stale post-swap buffer). Falls back to SP on timeout.
 */
static int extract_face_embedding(const uint8_t *sp_bgrx320,
                                  const bk_face_detection_t *det,
                                  float embedding[BK_FACE_EMBEDDING_DIM])
{
    if (sp_bgrx320 == NULL || det == NULL || embedding == NULL) {
        return -1;
    }

    uint8_t *mp_owned = NULL;
    if (s_mp_snap != NULL && s_mp_frame_lock != NULL && s_mp_snap_done_sem != NULL) {
        (void)rtos_get_semaphore(&s_mp_snap_done_sem, 0); /* clear stale */
        rtos_lock_mutex(&s_mp_frame_lock);
        s_mp_snap_valid = false;
        s_mp_snap_req = true;
        rtos_unlock_mutex(&s_mp_frame_lock);

        if (rtos_get_semaphore(&s_mp_snap_done_sem, MP_SNAP_WAIT_MS) == kNoErr) {
            rtos_lock_mutex(&s_mp_frame_lock);
            if (s_mp_snap_valid && s_mp_snap != NULL) {
                mp_owned = s_mp_snap;
            } else {
                s_mp_snap_req = false;
            }
            rtos_unlock_mutex(&s_mp_frame_lock);
        } else {
            rtos_lock_mutex(&s_mp_frame_lock);
            s_mp_snap_req = false;
            rtos_unlock_mutex(&s_mp_frame_lock);
            LOGW("MP snap timeout (%ums), fallback SP\r\n", (unsigned)MP_SNAP_WAIT_MS);
        }
    }

    if (mp_owned != NULL) {
        const int mp_rc = bk_face_engine_extract_from_mp(mp_owned,
                                                         ISP_MP_W,
                                                         ISP_MP_H,
                                                         det,
                                                         embedding);
        /* Release ownership so face_mp may recycle s_mp_snap on next request */
        rtos_lock_mutex(&s_mp_frame_lock);
        s_mp_snap_valid = false;
        rtos_unlock_mutex(&s_mp_frame_lock);

        if (mp_rc == 0) {
            s_mp_extract_ok++;
            return 0;
        }
        LOGW("MP extract failed rc=%d, fallback to SP\r\n", mp_rc);
        s_mp_extract_fallback++;
    } else if (s_mp_snap != NULL) {
        s_mp_extract_fallback++;
    }

    return bk_face_engine_extract(sp_bgrx320, det, embedding);
}

static void face_mp_preview_worker_task(void *arg)
{
    (void)arg;
    if (s_mp_frame == NULL) {
        s_mp_frame = (uint8_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, ISP_MP_NV12_BYTES + 64U);
    }
    if (s_mp_snap == NULL) {
        s_mp_snap = (uint8_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, ISP_MP_NV12_BYTES + 64U);
    }
    if (s_mp_frame == NULL) {
        LOGE("alloc MP 720p NV12 buffer failed (%uB)\r\n", (unsigned)ISP_MP_NV12_BYTES);
        rtos_delete_thread(NULL);
        return;
    }
    if (s_mp_snap == NULL) {
        LOGW("alloc MP verify snap failed — HD align disabled, SP fallback only\r\n");
    }

    uint32_t seq = 0U;
    uint32_t frame_idx = 0U;
    LOGI("MP 720p preview worker started (%ux%u NV12 -> GPU %ux%u + Wi-Fi 720p + NN swap)\r\n",
         (unsigned)ISP_MP_W, (unsigned)ISP_MP_H,
         (unsigned)ISP_PREVIEW_W, (unsigned)ISP_PREVIEW_H);

    while (true) {
        avdk_err_t rc = bk_isp_camera_read(s_isp_ctlr, ISP_MP_CHN_ID, s_mp_frame,
                                           ISP_MP_NV12_BYTES, 1000);
        if (rc != AVDK_ERR_OK) {
            rtos_delay_milliseconds(5);
            continue;
        }
        frame_idx++;

        /*
         * When a Wi-Fi viewer is watching 720p stream, update the local small
         * LCD on every 2nd frame so odd frames go straight to the HW JPEG
         * encoder with zero GPU wait, keeping web playback smooth (~12-15 fps)
         * and reducing ISP ring buffer overflows.
         */
        const bool streaming = face_wifi_stream_has_viewer();
        const bool render_lcd = (!streaming) || ((frame_idx & 1U) == 0U);

        /* Scale + rotate 1280x720 NV12 -> 400x320 RGB565 via VG-Lite GPU for local LCD */
        if (render_lcd && s_gpu != NULL) {
            seq++;
            (void)rtos_get_semaphore(&s_gpu_done_sem, 0);
            if (bk_gpu_ioctl(s_gpu, BK_GPU_IOCTL_FLEXA_ADDR_MAPPING, s_mp_frame) == AVDK_ERR_OK) {
                bk_gpu_isp_flexa_event_t ev1 = { .frame_seq = seq, .line_cnt = 1U };
                bk_gpu_isp_flexa_event_t ev2 = { .frame_seq = seq, .line_cnt = ISP_MP_FLEXA_BLOCKS };
                if (bk_gpu_ioctl(s_gpu, BK_GPU_IOCTL_ISP_FLEXA_READY, &ev1) == AVDK_ERR_OK &&
                    bk_gpu_ioctl(s_gpu, BK_GPU_IOCTL_ISP_FLEXA_READY, &ev2) == AVDK_ERR_OK) {
                    (void)rtos_get_semaphore(&s_gpu_done_sem, 250);
                }
            }
        }

        /*
         * On-demand zero-copy handoff: only after ISP read completed (no tear)
         * and before Wi-Fi swap (no stale recycled buffer). Skip while NN still
         * owns the previous s_mp_snap (s_mp_snap_valid).
         */
        bool nn_took = false;
        if (s_mp_frame_lock != NULL && s_mp_snap != NULL && s_mp_snap_req) {
            rtos_lock_mutex(&s_mp_frame_lock);
            if (s_mp_snap_req && !s_mp_snap_valid) {
                uint8_t *tmp = s_mp_frame;
                s_mp_frame = s_mp_snap;
                s_mp_snap = tmp;
                s_mp_snap_req = false;
                s_mp_snap_valid = true;
                nn_took = true;
                rtos_unlock_mutex(&s_mp_frame_lock);
                if (s_mp_snap_done_sem != NULL) {
                    (void)rtos_set_semaphore(&s_mp_snap_done_sem);
                }
            } else {
                rtos_unlock_mutex(&s_mp_frame_lock);
            }
        }

        /* Wi-Fi zero-copy swap; skip if NN just took this frame (s_mp_frame is now recycled) */
        if (!nn_took) {
            face_wifi_stream_swap_nv12(&s_mp_frame, ISP_MP_NV12_BYTES);
        }
    }
}

static avdk_err_t start_display_for_camera(void)
{
    if (BOARD_LCD_PIN_RESET < 0) {
        return AVDK_ERR_UNSUPPORTED;
    }
    if (bk_display_dsi_bus_new(&s_dsi_bus, NULL) != AVDK_ERR_OK) {
        return AVDK_ERR_GENERIC;
    }
    bk_lcd_panel_config_t panel_cfg = {
        .reset_pin = (int8_t)BOARD_LCD_PIN_RESET,
    };
    if (bk_lcd_mipi_panel_new(s_dsi_bus, &panel_cfg,
                              &lcd_device_jd9855_mipi_320x385,
                              &s_panel) != AVDK_ERR_OK) {
        return AVDK_ERR_GENERIC;
    }
    bk_display_dpu_config_t dpu_cfg = {
        .video.enable = true,
        .video.format = BK_PIXEL_FORMAT_RGB565,
        .video.decompress = false,
    };
    if (bk_display_dpu_ctlr_new(&s_dpu, s_panel, &dpu_cfg) != AVDK_ERR_OK ||
        bk_display_init(s_dpu) != AVDK_ERR_OK ||
        bk_display_open(s_dpu) != AVDK_ERR_OK) {
        return AVDK_ERR_GENERIC;
    }
    set_gpio_out(BOARD_LCD_PIN_BACKLIGHT, BOARD_LCD_BACKLIGHT_ACTIVE_LOW ? false : true);
    return AVDK_ERR_OK;
}

static bool handle_pending_nn_request(const uint8_t *frame,
                                      const bk_face_detection_t *dets,
                                      size_t det_count)
{
    rtos_lock_mutex(&s_lock);
    const nn_req_type_t req_type = s_req.type;
    const uint32_t target_id = s_req.target_id;
    rtos_unlock_mutex(&s_lock);

    if (req_type == NN_REQ_NONE) {
        return false;
    }

    int status = 0;
    bk_face_match_t match = { 0 };
    uint32_t assigned_id = 0U;
    uint32_t sample_count = 0U;

    if (det_count == 0U) {
        status = -100; /* no face detected in current frame */
    } else if (req_type == NN_REQ_ENROLL && det_count > 1U) {
        status = -103; /* multiple faces in frame; require single face for enroll */
    } else if (req_type == NN_REQ_ENROLL &&
               !bk_face_is_quality_ok(dets[0].score,
                                      dets[0].x1, dets[0].y1,
                                      dets[0].x2, dets[0].y2,
                                      BK_FACE_DEFAULT_QUALITY_SCORE,
                                      BK_FACE_DEFAULT_MIN_BOX_PX)) {
        status = -104; /* face score or size below quality threshold */
    } else {
        float embedding[BK_FACE_EMBEDDING_DIM];
        if (extract_face_embedding(frame, &dets[0], embedding) != 0) {
            status = -101; /* align or verify inference failed */
        } else if (req_type == NN_REQ_ENROLL) {
            bk_face_db_t *backup = (bk_face_db_t *)bk_frame_buffer_malloc(
                MEM_SLAB_HEAP_UNCODED, sizeof(bk_face_db_t));
            rtos_lock_mutex(&s_lock);
            if (backup != NULL) {
                os_memcpy(backup, s_face_db, sizeof(bk_face_db_t));
            }
            assigned_id = (target_id != 0U) ? target_id : bk_face_db_next_id(s_face_db);
            status = bk_face_db_enroll(s_face_db, assigned_id, embedding);
            if (status == 0) {
                int save_rc = save_face_db_to_sd_locked();
                if (save_rc != 0) {
                    LOGE("face_db persist failed rc=%d; rolling back enroll\r\n", save_rc);
                    if (backup != NULL) {
                        os_memcpy(s_face_db, backup, sizeof(bk_face_db_t));
                    }
                    status = -102;
                } else {
                    for (uint32_t i = 0U; i < s_face_db->profile_count; i++) {
                        if (s_face_db->profiles[i].profile_id == assigned_id) {
                            sample_count = s_face_db->profiles[i].sample_count;
                            break;
                        }
                    }
                    bk_face_lock_fsm_reset_streak(&s_lock_fsm);
                }
            }
            rtos_unlock_mutex(&s_lock);
            if (backup != NULL) {
                bk_frame_buffer_free(backup);
            }
            if (status == 0) {
                play_lock_tone(LOCK_TONE_ENROLL_OK);
            }
        } else if (req_type == NN_REQ_VERIFY) {
            rtos_lock_mutex(&s_lock);
            (void)bk_face_db_match(s_face_db, embedding, BK_FACE_DEFAULT_MATCH_THRESHOLD, &match);
            rtos_unlock_mutex(&s_lock);
            play_lock_tone(match.matched ? LOCK_TONE_UNLOCK : LOCK_TONE_DENY);
        }
    }

    rtos_lock_mutex(&s_lock);
    s_req.status = status;
    s_req.match = match;
    s_req.assigned_id = assigned_id;
    s_req.sample_count = sample_count;
    s_req.type = NN_REQ_NONE;
    rtos_unlock_mutex(&s_lock);

    (void)rtos_set_semaphore(&s_req_done_sem);
    return true;
}

static void execute_ui_cmd(bk_face_ui_cmd_t cmd,
                           uint32_t target_id,
                           const uint8_t *frame,
                           const bk_face_detection_t *dets,
                           size_t det_count,
                           uint32_t now_ms)
{
    if (cmd == BK_UI_CMD_CAPTURE_ENROLL) {
            if (det_count == 0U) {
                rtos_lock_mutex(&s_lock);
                bk_face_ui_on_capture_fail(&s_ui, "未检测到人脸", now_ms);
                rtos_unlock_mutex(&s_lock);
                play_lock_tone(LOCK_TONE_DENY);
            } else if (det_count > 1U) {
                rtos_lock_mutex(&s_lock);
                bk_face_ui_on_capture_fail(&s_ui, "仅限单人录入", now_ms);
                rtos_unlock_mutex(&s_lock);
                play_lock_tone(LOCK_TONE_DENY);
            } else if (!bk_face_is_quality_ok(dets[0].score,
                                              dets[0].x1, dets[0].y1,
                                              dets[0].x2, dets[0].y2,
                                              BK_FACE_DEFAULT_QUALITY_SCORE,
                                              BK_FACE_DEFAULT_MIN_BOX_PX)) {
                rtos_lock_mutex(&s_lock);
                bk_face_ui_on_capture_fail(&s_ui, "请靠近对准人脸", now_ms);
                rtos_unlock_mutex(&s_lock);
                play_lock_tone(LOCK_TONE_DENY);
            } else {
                float emb[BK_FACE_EMBEDDING_DIM];
                if (extract_face_embedding(frame, &dets[0], emb) == 0) {
                    rtos_lock_mutex(&s_lock);
                    os_memcpy(s_pending_emb, emb, sizeof(s_pending_emb));
                    s_has_pending_emb = true;
                    s_frozen_frame_valid = false;
                    s_freeze_capture_req = true;
                    const uint32_t next_id = bk_face_db_next_id(s_face_db);
                    bk_face_ui_on_capture_ok(&s_ui, next_id, rtos_get_time());
                    rtos_unlock_mutex(&s_lock);
                    LOGI("UI CAPTURE OK: pending id=%u (tap SAVE or RETAKE)\r\n",
                         (unsigned)next_id);
                    play_lock_tone(LOCK_TONE_ENROLL_OK);
                } else {
                    rtos_lock_mutex(&s_lock);
                    bk_face_ui_on_capture_fail(&s_ui, "提取失败", rtos_get_time());
                    rtos_unlock_mutex(&s_lock);
                    play_lock_tone(LOCK_TONE_DENY);
                }
            }
        } else if (cmd == BK_UI_CMD_SAVE_CAPTURED) {
            bool saved = false;
            if (s_has_pending_emb) {
                bk_face_db_t *backup = (bk_face_db_t *)bk_frame_buffer_malloc(
                    MEM_SLAB_HEAP_UNCODED, sizeof(bk_face_db_t));
                rtos_lock_mutex(&s_lock);
                if (backup != NULL) {
                    os_memcpy(backup, s_face_db, sizeof(bk_face_db_t));
                }
                const uint32_t save_id = (target_id != 0U) ? target_id : bk_face_db_next_id(s_face_db);
                int erc = bk_face_db_enroll(s_face_db, save_id, s_pending_emb);
                if (erc == 0) {
                    if (save_face_db_to_sd_locked() == 0) {
                        saved = true;
                        bk_face_lock_fsm_reset_streak(&s_lock_fsm);
                    } else if (backup != NULL) {
                        os_memcpy(s_face_db, backup, sizeof(bk_face_db_t));
                    }
                }
                s_has_pending_emb = false;
                s_frozen_frame_valid = false;
                bk_face_ui_on_save_done(&s_ui, saved, save_id, rtos_get_time());
                rtos_unlock_mutex(&s_lock);
                if (backup != NULL) {
                    bk_frame_buffer_free(backup);
                }
                LOGI("UI SAVE %s: id=%u\r\n", saved ? "OK" : "FAIL", (unsigned)save_id);
                play_lock_tone(saved ? LOCK_TONE_ENROLL_OK : LOCK_TONE_DENY);
            }
        } else if (cmd == BK_UI_CMD_DISCARD_CAPTURED) {
            rtos_lock_mutex(&s_lock);
            s_has_pending_emb = false;
            s_frozen_frame_valid = false;
            rtos_unlock_mutex(&s_lock);
            LOGI("UI CAPTURE DISCARDED\r\n");
        } else if (cmd == BK_UI_CMD_VERIFY_NOW) {
            if (det_count == 0U) {
                rtos_lock_mutex(&s_lock);
                bk_face_ui_set_toast(&s_ui, "未检测到人脸", true, now_ms, 1500U);
                rtos_unlock_mutex(&s_lock);
            } else {
                float emb[BK_FACE_EMBEDDING_DIM];
                if (extract_face_embedding(frame, &dets[0], emb) == 0) {
                    bk_face_match_t m = { 0 };
                    char msg[40];
                    rtos_lock_mutex(&s_lock);
                    (void)bk_face_db_match(s_face_db, emb, BK_FACE_DEFAULT_MATCH_THRESHOLD, &m);
                    if (m.matched) {
                        s_unlock_count++;
                        (void)snprintf(msg, sizeof(msg), "已开锁 ID:%u %.2f",
                                       (unsigned)m.profile_id, (double)m.score);
                        bk_face_ui_set_toast(&s_ui, msg, false, rtos_get_time(), 2500U);
                    } else {
                        s_deny_count++;
                        (void)snprintf(msg, sizeof(msg), "陌生人 %.2f", (double)m.score);
                        bk_face_ui_set_toast(&s_ui, msg, true, rtos_get_time(), 2000U);
                    }
                    rtos_unlock_mutex(&s_lock);
                    LOGI("UI VERIFY: matched=%d id=%u score=%.4f avg=%.4f (th=%.2f/%.2f)\r\n",
                         m.matched ? 1 : 0, (unsigned)m.profile_id,
                         (double)m.score, (double)m.avg_score,
                         (double)BK_FACE_DEFAULT_MATCH_THRESHOLD,
                         (double)BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD);
                    play_lock_tone(m.matched ? LOCK_TONE_UNLOCK : LOCK_TONE_DENY);
                }
            }
        } else if (cmd == BK_UI_CMD_DELETE_PROFILE) {
            bk_face_db_t *backup = (bk_face_db_t *)bk_frame_buffer_malloc(
                MEM_SLAB_HEAP_UNCODED, sizeof(bk_face_db_t));
            bool ok = false;
            char msg[40];
            rtos_lock_mutex(&s_lock);
            if (backup != NULL) {
                os_memcpy(backup, s_face_db, sizeof(bk_face_db_t));
            }
            if (bk_face_db_delete(s_face_db, target_id) == 0) {
                if (save_face_db_to_sd_locked() == 0) {
                    ok = true;
                    bk_face_lock_fsm_reset_streak(&s_lock_fsm);
                } else if (backup != NULL) {
                    os_memcpy(s_face_db, backup, sizeof(bk_face_db_t));
                }
            }
            (void)snprintf(msg, sizeof(msg), ok ? "已删除 ID:%u" : "删除失败",
                           (unsigned)target_id);
            bk_face_ui_on_manage_done(&s_ui, ok, msg, s_face_db, rtos_get_time());
            rtos_unlock_mutex(&s_lock);
            if (backup != NULL) {
                bk_frame_buffer_free(backup);
            }
            LOGI("UI DELETE %s: id=%u\r\n", ok ? "OK" : "FAIL", (unsigned)target_id);
            play_lock_tone(ok ? LOCK_TONE_DELETE_OK : LOCK_TONE_DENY);
        } else if (cmd == BK_UI_CMD_CLEAR_ALL) {
            rtos_lock_mutex(&s_lock);
            bk_face_db_clear(s_face_db);
            if (s_sd_mounted) {
                (void)f_unlink(FACE_DB_PATH);
                (void)f_unlink(FACE_DB_TMP_PATH);
                (void)f_unlink(FACE_DB_BAK_PATH);
            }
            bk_face_lock_fsm_reset_streak(&s_lock_fsm);
            bk_face_ui_on_manage_done(&s_ui, true, "已清空全部", s_face_db, rtos_get_time());
            rtos_unlock_mutex(&s_lock);
            LOGI("UI CLEAR ALL OK\r\n");
            play_lock_tone(LOCK_TONE_DELETE_OK);
        }
}

static bool handle_ui_key_events(const uint8_t *frame,
                                 const bk_face_detection_t *dets,
                                 size_t det_count,
                                 uint32_t now_ms)
{
    bool handled_any = false;

#if CONFIG_TP
    if (s_tp_ok) {
        tp_point_infor_t pt;
        while (drv_tp_read(&pt) == kNoErr) {
            if (pt.m_state == 1U) {
                if (!s_tp_was_down && (uint32_t)(now_ms - s_last_tap_ms) >= 250U) {
                    s_last_tap_ms = now_ms;
                    /* Map physical (320x385) -> landscape (385x320) matching ROTATE_270 OSD */
                    const int lx = (int)(BK_OSD_LOG_W - 1U) - (int)pt.m_y;
                    const int ly = (int)pt.m_x;
                    LOGI("TP tap: phys=(%u,%u) log=(%d,%d)\r\n",
                         (unsigned)pt.m_x, (unsigned)pt.m_y, lx, ly);
                    uint32_t target_id = 0U;
                    rtos_lock_mutex(&s_lock);
                    const bk_face_ui_cmd_t cmd = bk_face_ui_on_touch(
                        &s_ui, lx, ly, s_face_db, now_ms, &target_id);
                    rtos_unlock_mutex(&s_lock);
                    execute_ui_cmd(cmd, target_id, frame, dets, det_count, now_ms);
                    handled_any = true;
                }
                s_tp_was_down = true;
            } else {
                s_tp_was_down = false;
            }
        }
    }
#endif

    if (s_key_queue == NULL) {
        return handled_any;
    }

    uint8_t ev = 0U;
    while (rtos_pop_from_queue(&s_key_queue, &ev, 0) == kNoErr) {
        handled_any = true;
        uint32_t target_id = 0U;
        rtos_lock_mutex(&s_lock);
        const bk_face_ui_cmd_t cmd = bk_face_ui_on_key(&s_ui, (bk_face_ui_key_t)ev,
                                                       s_face_db, now_ms, &target_id);
        rtos_unlock_mutex(&s_lock);
        execute_ui_cmd(cmd, target_id, frame, dets, det_count, now_ms);
    }

    return handled_any;
}

static void run_auto_smart_lock(const uint8_t *frame,
                                const bk_face_detection_t *dets,
                                size_t det_count,
                                uint32_t now_ms)
{
    if (!s_auto_lock_enabled) {
        return;
    }

    rtos_lock_mutex(&s_lock);
    const uint32_t prof_cnt = (s_face_db != NULL) ? s_face_db->profile_count : 0U;
    const bk_face_ui_mode_t cur_mode = s_ui.mode;
    rtos_unlock_mutex(&s_lock);
    if (prof_cnt == 0U || cur_mode != BK_UI_MODE_LOCK) {
        return;
    }

    if (bk_face_lock_fsm_in_cooldown(&s_lock_fsm, now_ms)) {
        return;
    }

    if (det_count != 1U ||
        !bk_face_is_quality_ok(dets[0].score,
                               dets[0].x1, dets[0].y1,
                               dets[0].x2, dets[0].y2,
                               BK_FACE_DEFAULT_QUALITY_SCORE,
                               BK_FACE_DEFAULT_MIN_BOX_PX)) {
        bk_face_lock_fsm_reset_streak(&s_lock_fsm);
        return;
    }

    float embedding[BK_FACE_EMBEDDING_DIM];
    if (extract_face_embedding(frame, &dets[0], embedding) != 0) {
        bk_face_lock_fsm_reset_streak(&s_lock_fsm);
        return;
    }

    bk_face_match_t match = { 0 };
    rtos_lock_mutex(&s_lock);
    (void)bk_face_db_match(s_face_db, embedding, BK_FACE_DEFAULT_MATCH_THRESHOLD, &match);
    rtos_unlock_mutex(&s_lock);

    const uint32_t verify_done_ms = rtos_get_time();
    const bk_face_lock_action_t action = bk_face_lock_fsm_on_verify(&s_lock_fsm, &match, verify_done_ms);
    if (action == BK_LOCK_ACTION_UNLOCK) {
        char msg[40];
        s_unlock_count++;
        (void)snprintf(msg, sizeof(msg), "已开锁 ID:%u %.2f",
                       (unsigned)match.profile_id, (double)match.score);
        rtos_lock_mutex(&s_lock);
        bk_face_ui_set_toast(&s_ui, msg, false, verify_done_ms, 3000U);
        rtos_unlock_mutex(&s_lock);
        LOGI("LOCK UNLOCKED: id=%u score=%.4f avg=%.4f (th=%.2f/%.2f, sound=UNLOCK)\r\n",
             (unsigned)match.profile_id,
             (double)match.score,
             (double)match.avg_score,
             (double)BK_FACE_DEFAULT_MATCH_THRESHOLD,
             (double)BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD);
        play_lock_tone(LOCK_TONE_UNLOCK);
    } else if (action == BK_LOCK_ACTION_DENY) {
        char msg[40];
        s_deny_count++;
        (void)snprintf(msg, sizeof(msg), "陌生人 %.2f", (double)match.score);
        rtos_lock_mutex(&s_lock);
        bk_face_ui_set_toast(&s_ui, msg, true, verify_done_ms, 2000U);
        rtos_unlock_mutex(&s_lock);
        LOGW("LOCK DENIED: unknown face best_id=%u score=%.4f avg=%.4f (th=%.2f/%.2f, sound=DENY)\r\n",
             (unsigned)match.profile_id,
             (double)match.score,
             (double)match.avg_score,
             (double)BK_FACE_DEFAULT_MATCH_THRESHOLD,
             (double)BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD);
        play_lock_tone(LOCK_TONE_DENY);
    }
}

static void face_nn_worker_task(void *arg)
{
    (void)arg;
    s_nn_running = true;

    uint32_t last_log_ms = rtos_get_time();
    uint32_t fps_window_start = last_log_ms;
    uint32_t fps_window_frames = 0U;

    while (s_nn_running) {
        avdk_err_t rc = bk_isp_camera_read(s_isp_ctlr, ISP_SP_CHN_ID,
                                           s_sp_frame, BK_FACE_FRAME_BYTES,
                                           SP_READ_TIMEOUT_MS);
        if (rc != AVDK_ERR_OK) {
            rtos_delay_milliseconds(20);
            continue;
        }
        /* Invalidate D-Cache for ISP DMA buffer so CPU reads fresh 320x320 pixels */
        (void)arch_dcache_invd_range(s_sp_frame, BK_FACE_FRAME_BYTES);

        size_t det_count = 0U;
        if (bk_face_engine_detect(s_sp_frame, s_dets_buf, BK_FACE_MAX_DETECTIONS, &det_count) != 0) {
            rtos_delay_milliseconds(50);
            continue;
        }

        s_nn_frames++;
        fps_window_frames++;

        rtos_lock_mutex(&s_lock);
        s_last_det_count = (uint32_t)det_count;
        if (det_count > 0U) {
            s_last_det = s_dets_buf[0];
            s_has_last_det = true;
        } else {
            s_has_last_det = false;
        }
        rtos_unlock_mutex(&s_lock);

        const uint32_t now = rtos_get_time();
        if (now - fps_window_start >= 1000U) {
            s_nn_fps_x10 = (fps_window_frames * 10000U) / (now - fps_window_start);
            fps_window_start = now;
            fps_window_frames = 0U;
        }

        if (det_count > 0U && (now - last_log_ms >= DETECT_LOG_PERIOD_MS)) {
            bk_face_engine_stats_t st;
            bk_face_engine_get_stats(&st);
            LOGI("face detected: count=%u score=%.2f box=[%.0f,%.0f,%.0f,%.0f] det=%ums\r\n",
                 (unsigned)det_count,
                 (double)s_dets_buf[0].score,
                 (double)s_dets_buf[0].x1, (double)s_dets_buf[0].y1,
                 (double)s_dets_buf[0].x2, (double)s_dets_buf[0].y2,
                 (unsigned)st.last_detect_ms);
            last_log_ms = now;
        }

        if (!handle_pending_nn_request(s_sp_frame, s_dets_buf, det_count) &&
            !handle_ui_key_events(s_sp_frame, s_dets_buf, det_count, now)) {
            run_auto_smart_lock(s_sp_frame, s_dets_buf, det_count, now);
        }
    }

    rtos_delete_thread(NULL);
}

static int submit_nn_request(nn_req_type_t type, uint32_t target_id, nn_req_t *out_res)
{
    if (!s_nn_running) {
        LOGW("NN worker not running (check SD-NAND models)\r\n");
        return -1;
    }

    rtos_lock_mutex(&s_lock);
    if (s_req.type != NN_REQ_NONE) {
        rtos_unlock_mutex(&s_lock);
        LOGW("another NN request is already in progress\r\n");
        return -2;
    }
    os_memset(&s_req, 0, sizeof(s_req));
    s_req.type = type;
    s_req.target_id = target_id;
    rtos_unlock_mutex(&s_lock);

    if (rtos_get_semaphore(&s_req_done_sem, NN_REQ_TIMEOUT_MS) != kNoErr) {
        rtos_lock_mutex(&s_lock);
        s_req.type = NN_REQ_NONE;
        rtos_unlock_mutex(&s_lock);
        LOGE("NN request timed out\r\n");
        return -3;
    }

    rtos_lock_mutex(&s_lock);
    *out_res = s_req;
    rtos_unlock_mutex(&s_lock);
    return 0;
}

static void cmd_face_status(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len; (void)argc; (void)argv;
    bk_face_engine_stats_t st;
    bk_face_engine_get_stats(&st);

    rtos_lock_mutex(&s_lock);
    const uint32_t prof_cnt = (s_face_db != NULL) ? s_face_db->profile_count : 0U;
    const bool has_det = s_has_last_det;
    const bk_face_detection_t det = s_last_det;
    rtos_unlock_mutex(&s_lock);

    LOGI("status: sd=%d det_model=%d(%uB) ver_model=%d(%uB) npu=%d\r\n",
         s_sd_mounted ? 1 : 0,
         s_det_file_ok ? 1 : 0, (unsigned)s_det_file_size,
         s_ver_file_ok ? 1 : 0, (unsigned)s_ver_file_size,
         st.initialized ? 1 : 0);
    LOGI("frames: preview=%u nn=%u nn_fps=%u.%u det_ms=%u ver_ms=%u psram_free=%uB profiles=%u\r\n",
         (unsigned)s_preview_frames,
         (unsigned)s_nn_frames,
         (unsigned)(s_nn_fps_x10 / 10U), (unsigned)(s_nn_fps_x10 % 10U),
         (unsigned)st.last_detect_ms,
         (unsigned)st.last_verify_ms,
         (unsigned)rtos_get_psram_free_heap_size(),
         (unsigned)prof_cnt);
    LOGI("verify_path: mp_ok=%u mp_fallback_sp=%u snap_valid=%d (SP detect + MP 720p swap)\r\n",
         (unsigned)s_mp_extract_ok,
         (unsigned)s_mp_extract_fallback,
         s_mp_snap_valid ? 1 : 0);
    LOGI("smart_lock: auto=%d ui_mode=%d tp=%d adc_keys=%d unlocks=%u denies=%u audio_min_psram=%uB\r\n",
         s_auto_lock_enabled ? 1 : 0,
         (int)s_ui.mode,
         s_tp_ok ? 1 : 0,
         s_adc_keys_ok ? 1 : 0,
         (unsigned)s_unlock_count,
         (unsigned)s_deny_count,
         (unsigned)s_audio_min_psram);
    if (has_det) {
        LOGI("last_box: score=%.2f [%.0f,%.0f,%.0f,%.0f]\r\n",
             (double)det.score,
             (double)det.x1, (double)det.y1,
             (double)det.x2, (double)det.y2);
    } else {
        LOGI("last_box: none\r\n");
    }

    face_wifi_stream_status_t wst;
    face_wifi_stream_get_status(&wst);
    LOGI("wifi_stream: ap=%d enc=%d http=%d stas=%u viewer=%d fps=%u.%u jpeg=%uB url=http://%s/ ssid=%s\r\n",
         wst.ap_started ? 1 : 0,
         wst.encoder_ready ? 1 : 0,
         wst.http_running ? 1 : 0,
         (unsigned)wst.sta_count,
         wst.viewer_connected ? 1 : 0,
         (unsigned)(wst.stream_fps_x10 / 10U), (unsigned)(wst.stream_fps_x10 % 10U),
         (unsigned)wst.last_jpeg_bytes,
         wst.ip, wst.ssid);
}

static void cmd_face_enroll(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len;
    uint32_t target_id = 0U;
    if (argc >= 2) {
        long parsed = strtol(argv[1], NULL, 10);
        if (parsed <= 0) {
            LOGW("usage: ap_cmd face_enroll [positive_id]\r\n");
            return;
        }
        target_id = (uint32_t)parsed;
    }

    nn_req_t res;
    if (submit_nn_request(NN_REQ_ENROLL, target_id, &res) != 0) {
        return;
    }

    if (res.status == 0) {
        bk_face_engine_stats_t st;
        bk_face_engine_get_stats(&st);
        LOGI("ENROLL OK: id=%u samples=%u/%u verify_ms=%u (persisted)\r\n",
             (unsigned)res.assigned_id,
             (unsigned)res.sample_count,
             (unsigned)BK_FACE_MAX_SAMPLES_PER_PROFILE,
             (unsigned)st.last_verify_ms);
    } else if (res.status == -100) {
        LOGW("ENROLL FAIL: no face detected in current frame\r\n");
    } else if (res.status == -103) {
        LOGW("ENROLL FAIL: multiple faces detected (require single face)\r\n");
    } else if (res.status == -104) {
        LOGW("ENROLL FAIL: face quality/size too low (need score>=%.2f box>=%.0fpx)\r\n",
             (double)BK_FACE_DEFAULT_QUALITY_SCORE, (double)BK_FACE_DEFAULT_MIN_BOX_PX);
    } else if (res.status == -102) {
        LOGE("ENROLL FAIL: SD-NAND persist failed (RAM rolled back)\r\n");
    } else {
        LOGE("ENROLL FAIL: status=%d\r\n", res.status);
    }
}

static void cmd_face_verify(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len; (void)argc; (void)argv;
    nn_req_t res;
    if (submit_nn_request(NN_REQ_VERIFY, 0U, &res) != 0) {
        return;
    }

    if (res.status == 0) {
        bk_face_engine_stats_t st;
        bk_face_engine_get_stats(&st);
        if (res.match.matched) {
            LOGI("VERIFY MATCH: id=%u score=%.4f avg=%.4f (th=%.2f/%.2f) verify_ms=%u\r\n",
                 (unsigned)res.match.profile_id,
                 (double)res.match.score,
                 (double)res.match.avg_score,
                 (double)BK_FACE_DEFAULT_MATCH_THRESHOLD,
                 (double)BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD,
                 (unsigned)st.last_verify_ms);
        } else {
            LOGI("VERIFY NO MATCH: best_id=%u score=%.4f avg=%.4f (th=%.2f/%.2f) verify_ms=%u\r\n",
                 (unsigned)res.match.profile_id,
                 (double)res.match.score,
                 (double)res.match.avg_score,
                 (double)BK_FACE_DEFAULT_MATCH_THRESHOLD,
                 (double)BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD,
                 (unsigned)st.last_verify_ms);
        }
    } else if (res.status == -100) {
        LOGW("VERIFY FAIL: no face detected in current frame\r\n");
    } else {
        LOGE("VERIFY FAIL: status=%d\r\n", res.status);
    }
}

static void cmd_face_list(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len; (void)argc; (void)argv;
    rtos_lock_mutex(&s_lock);
    if (s_face_db == NULL || s_face_db->profile_count == 0U) {
        LOGI("face DB empty (0/%u profiles)\r\n", (unsigned)BK_FACE_MAX_PROFILES);
    } else {
        LOGI("face DB (%u/%u profiles):\r\n",
             (unsigned)s_face_db->profile_count, (unsigned)BK_FACE_MAX_PROFILES);
        for (uint32_t i = 0U; i < s_face_db->profile_count; i++) {
            LOGI("  id=%u samples=%u\r\n",
                 (unsigned)s_face_db->profiles[i].profile_id,
                 (unsigned)s_face_db->profiles[i].sample_count);
        }
    }
    rtos_unlock_mutex(&s_lock);
}

static void cmd_face_delete(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len;
    if (argc < 2) {
        LOGW("usage: ap_cmd face_delete <id>\r\n");
        return;
    }
    long id = strtol(argv[1], NULL, 10);
    if (id <= 0) {
        LOGW("invalid profile id\r\n");
        return;
    }

    bk_face_db_t *backup = (bk_face_db_t *)bk_frame_buffer_malloc(
        MEM_SLAB_HEAP_UNCODED, sizeof(bk_face_db_t));

    rtos_lock_mutex(&s_lock);
    if (backup != NULL && s_face_db != NULL) {
        os_memcpy(backup, s_face_db, sizeof(bk_face_db_t));
    }
    int rc = (s_face_db != NULL) ? bk_face_db_delete(s_face_db, (uint32_t)id) : -1;
    int save_rc = 0;
    if (rc == 0) {
        save_rc = save_face_db_to_sd_locked();
        if (save_rc != 0 && backup != NULL) {
            os_memcpy(s_face_db, backup, sizeof(bk_face_db_t));
        } else if (save_rc == 0) {
            bk_face_lock_fsm_reset_streak(&s_lock_fsm);
        }
    }
    rtos_unlock_mutex(&s_lock);

    if (backup != NULL) {
        bk_frame_buffer_free(backup);
    }

    if (rc != 0) {
        LOGW("profile id=%ld not found\r\n", id);
    } else if (save_rc != 0) {
        LOGE("DELETE FAIL: SD-NAND persist failed rc=%d (RAM rolled back)\r\n", save_rc);
    } else {
        LOGI("DELETE OK: id=%ld (persisted)\r\n", id);
        play_lock_tone(LOCK_TONE_DELETE_OK);
    }
}

static void cmd_face_clear(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len; (void)argc; (void)argv;
    rtos_lock_mutex(&s_lock);
    if (s_face_db != NULL) {
        bk_face_db_clear(s_face_db);
    }
    if (s_sd_mounted) {
        (void)f_unlink(FACE_DB_PATH);
        (void)f_unlink(FACE_DB_TMP_PATH);
        (void)f_unlink(FACE_DB_BAK_PATH);
    }
    bk_face_lock_fsm_reset_streak(&s_lock_fsm);
    rtos_unlock_mutex(&s_lock);
    LOGI("CLEAR OK: removed all face profiles\r\n");
    play_lock_tone(LOCK_TONE_DELETE_OK);
}

static void cmd_face_auto(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len;
    if (argc >= 2) {
        if (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "1") == 0) {
            s_auto_lock_enabled = true;
            bk_face_lock_fsm_reset_streak(&s_lock_fsm);
        } else if (strcmp(argv[1], "off") == 0 || strcmp(argv[1], "0") == 0) {
            s_auto_lock_enabled = false;
            bk_face_lock_fsm_reset_streak(&s_lock_fsm);
        } else {
            LOGW("usage: ap_cmd face_auto [on|off]\r\n");
            return;
        }
    }
    LOGI("smart_lock auto=%s\r\n", s_auto_lock_enabled ? "on" : "off");
}

static void cmd_face_tone(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len;
    if (argc < 2) {
        LOGW("usage: ap_cmd face_tone <unlock|deny|enroll|delete>\r\n");
        return;
    }
    if (strcmp(argv[1], "unlock") == 0) {
        play_lock_tone(LOCK_TONE_UNLOCK);
    } else if (strcmp(argv[1], "deny") == 0) {
        play_lock_tone(LOCK_TONE_DENY);
    } else if (strcmp(argv[1], "enroll") == 0) {
        play_lock_tone(LOCK_TONE_ENROLL_OK);
    } else if (strcmp(argv[1], "delete") == 0) {
        play_lock_tone(LOCK_TONE_DELETE_OK);
    } else {
        LOGW("unknown tone: %s\r\n", argv[1]);
        return;
    }
    LOGI("tone '%s' played (psram_free=%uB audio_min_psram=%uB)\r\n",
         argv[1],
         (unsigned)rtos_get_psram_free_heap_size(),
         (unsigned)s_audio_min_psram);
}

static void cmd_face_key(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len;
    if (argc < 2) {
        LOGW("usage: ap_cmd face_key <s2|s2l|s3|s3l|s4|s5>\r\n");
        return;
    }
    bk_face_ui_key_t key = BK_UI_KEY_NONE;
    if (strcmp(argv[1], "s2") == 0) {
        key = BK_UI_KEY_S2_SHORT;
    } else if (strcmp(argv[1], "s2l") == 0) {
        key = BK_UI_KEY_S2_LONG;
    } else if (strcmp(argv[1], "s3") == 0) {
        key = BK_UI_KEY_S3_SHORT;
    } else if (strcmp(argv[1], "s3l") == 0) {
        key = BK_UI_KEY_S3_LONG;
    } else if (strcmp(argv[1], "s4") == 0) {
        key = BK_UI_KEY_S4_SHORT;
    } else if (strcmp(argv[1], "s5") == 0) {
        key = BK_UI_KEY_S5_SHORT;
    } else {
        LOGW("unknown key: %s\r\n", argv[1]);
        return;
    }
    push_ui_key(key);
    LOGI("simulated key '%s' queued\r\n", argv[1]);
}

static void fill_wifi_lock_info(face_wifi_lock_info_t *out_info)
{
    if (out_info == NULL) {
        return;
    }
    rtos_lock_mutex(&s_lock);
    out_info->profiles = (s_face_db != NULL) ? s_face_db->profile_count : 0U;
    out_info->unlocks = s_unlock_count;
    out_info->denies = s_deny_count;
    rtos_unlock_mutex(&s_lock);
    out_info->nn_fps_x10 = s_nn_fps_x10;
    out_info->psram_free_bytes = (uint32_t)rtos_get_psram_free_heap_size();
}

static void cmd_face_wifi(char *buf, int len, int argc, char **argv)
{
    (void)buf; (void)len; (void)argc; (void)argv;
    face_wifi_stream_status_t wst;
    face_wifi_stream_get_status(&wst);
    LOGI("Wi-Fi SoftAP: SSID=%s PASS=%s URL=http://%s/\r\n",
         wst.ssid, wst.password, wst.ip);
    LOGI("stream: ap=%d enc=%d http=%d stas=%u viewer=%d frames=%u fps=%u.%u last_jpeg=%uB\r\n",
         wst.ap_started ? 1 : 0,
         wst.encoder_ready ? 1 : 0,
         wst.http_running ? 1 : 0,
         (unsigned)wst.sta_count,
         wst.viewer_connected ? 1 : 0,
         (unsigned)wst.stream_frames,
         (unsigned)(wst.stream_fps_x10 / 10U), (unsigned)(wst.stream_fps_x10 % 10U),
         (unsigned)wst.last_jpeg_bytes);
}

static const struct cli_command s_face_cmds[] = {
    { "face_status", "show SD/NPU/camera/smart_lock/DB status", cmd_face_status },
    { "face_enroll", "enroll single face: face_enroll [id]", cmd_face_enroll },
    { "face_verify", "verify current face + play tone", cmd_face_verify },
    { "face_list",   "list enrolled face profile IDs", cmd_face_list },
    { "face_delete", "delete a face profile: face_delete <id>", cmd_face_delete },
    { "face_clear",  "clear all enrolled face profiles", cmd_face_clear },
    { "face_auto",   "toggle auto smart-lock mode: face_auto [on|off]", cmd_face_auto },
    { "face_tone",   "test speaker tone: face_tone <unlock|deny|enroll|delete>", cmd_face_tone },
    { "face_key",    "simulate UI key: face_key <s2|s2l|s3|s3l|s4|s5>", cmd_face_key },
    { "face_wifi",   "show SoftAP Wi-Fi MJPEG stream info", cmd_face_wifi },
};

static void face_app_task(void *arg)
{
    (void)arg;

    if (bk_board_init(BK_BOARD_PROFILE_ROBOT) != BK_OK ||
        bk_board_require_cap(BK_BOARD_CAP_CAMERA_DVP_CSI, false) != BK_OK) {
        LOGE("board init/camera cap check failed\r\n");
        goto out;
    }

    set_gpio_out(BOARD_PIN_PERIPH_3V3, true);
    media_service_init();
    bk_frame_buffer_init();

    if (rtos_init_mutex(&s_lock) != kNoErr ||
        rtos_init_mutex(&s_audio_lock) != kNoErr ||
        rtos_init_mutex(&s_mp_frame_lock) != kNoErr ||
        rtos_init_semaphore(&s_req_done_sem, 1) != kNoErr ||
        rtos_init_semaphore(&s_gpu_done_sem, 1) != kNoErr ||
        rtos_init_semaphore(&s_mp_snap_done_sem, 1) != kNoErr ||
        rtos_init_queue(&s_key_queue, "face_key_q", sizeof(uint8_t), 8) != kNoErr) {
        LOGE("RTOS sync init failed\r\n");
        goto out;
    }
    bk_face_lock_fsm_init(&s_lock_fsm);
    bk_face_ui_init(&s_ui);

    s_face_db = (bk_face_db_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, sizeof(bk_face_db_t));
    s_sp_frame = (uint8_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, BK_FACE_FRAME_BYTES);
    s_dets_buf = (bk_face_detection_t *)bk_frame_buffer_malloc(
        MEM_SLAB_HEAP_UNCODED, BK_FACE_MAX_DETECTIONS * sizeof(bk_face_detection_t));
    s_frozen_frame = (uint16_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, OSD_FRAME_BYTES);
    if (s_face_db == NULL || s_sp_frame == NULL || s_dets_buf == NULL) {
        LOGE("PSRAM buffer allocation failed\r\n");
        goto out;
    }
    if (s_frozen_frame == NULL) {
        LOGW("frozen snapshot buffer alloc failed (confirm will stay live)\r\n");
    }
    bk_face_db_init(s_face_db);

    (void)cli_register_commands(s_face_cmds, sizeof(s_face_cmds) / sizeof(s_face_cmds[0]));
    init_robot_adc_keys();

    if (mount_sd_nand_persistent()) {
        load_face_db_from_sd();
    }

    if (BOARD_CAM_I2C_SCL_GPIO < 0 || BOARD_CAM_I2C_SDA_GPIO < 0) {
        LOGW("SKIP camera: pins not mapped\r\n");
        goto out;
    }

    if (start_display_for_camera() != AVDK_ERR_OK) {
        LOGE("start_display_for_camera failed\r\n");
        goto out;
    }

#if CONFIG_TP
    rtos_delay_milliseconds(30);
    if (drv_tp_open(320, 385, TP_MIRROR_NONE) == kNoErr) {
        s_tp_ok = true;
        LOGI("CST9217 touch screen initialized (320x385 on I2C1)\r\n");
    } else {
        LOGW("drv_tp_open failed (touch disabled)\r\n");
    }
#endif

    if (camera_power_vote(true) != AVDK_ERR_OK) {
        LOGE("camera_power_vote failed\r\n");
        goto out;
    }

    bk_camera_bus_config_t bus_cfg = CSI_CAM_BUS_I2C1_8BIT_2000TIMEOUT();
    bus_cfg.i2c_id = (uint8_t)BOARD_CAM_I2C_ID;
    bus_cfg.pin_scl = (uint8_t)BOARD_CAM_I2C_SCL_GPIO;
    bus_cfg.pin_sda = (uint8_t)BOARD_CAM_I2C_SDA_GPIO;
    bus_cfg.pin_xclk = (uint8_t)BOARD_CAM_XCLK_GPIO;
    bk_camera_bus_t *bus = bk_camera_bus_new(&bus_cfg);
    if (bus == NULL || bk_camera_bus_enable(bus) != AVDK_ERR_OK) {
        LOGE("camera bus init/enable failed\r\n");
        goto out;
    }

    bk_camera_sensor_config_t scfg = {
        .bus = bus,
        .pin_reset = (int8_t)BOARD_CAM_RST_GPIO,
        .pin_pwdn = (int8_t)BOARD_CAM_PWDN_GPIO,
    };
    bk_camera_sensor_handle_t sensor = bk_camera_sensor_auto_detect(&scfg, CSI_CAMERA_PORT);
    bk_camera_sensor_format_array_t fmts = { 0 };
    if (sensor == NULL ||
        bk_camera_sensor_query_support_formats(sensor, &fmts) != AVDK_ERR_OK ||
        fmts.size == 0) {
        LOGE("sensor detect/formats failed\r\n");
        goto out;
    }

    size_t idx = 0U;
    for (size_t i = 0U; i < fmts.size; i++) {
        if (fmts.format_array[i].width == 1280U &&
            fmts.format_array[i].height == 720U &&
            fmts.format_array[i].fps == 20U) {
            idx = i;
            break;
        }
    }
    uint16_t sensor_w = fmts.format_array[idx].width;
    uint16_t sensor_h = fmts.format_array[idx].height;
    uint8_t sensor_fps = fmts.format_array[idx].fps;

    bk_isp_camera_ctlr_config_t isp_cfg = CAM_CSI_DEFAULT_RAW10_CONFIG(sensor_w, sensor_h, sensor_fps);
    isp_cfg.input_pixel_fmt = fmts.format_array[idx].output_pixel_fmt;
    isp_cfg.sensor_object = bk_camera_sensor_get_sensor_object(sensor);

    if (bk_camera_sensor_init(sensor) != AVDK_ERR_OK) {
        LOGE("bk_camera_sensor_init failed\r\n");
        goto out;
    }
    bk_camera_sensor_format_t fmt = { .width = sensor_w, .height = sensor_h, .fps = sensor_fps };
    if (bk_camera_sensor_set_format(sensor, &fmt) != AVDK_ERR_OK) {
        LOGE("bk_camera_sensor_set_format failed\r\n");
        goto out;
    }

    if (bk_camera_isp_ctlr_new(&s_isp_ctlr) != AVDK_ERR_OK ||
        bk_isp_camera_dev_init(s_isp_ctlr) != AVDK_ERR_OK ||
        bk_isp_camera_port_init(s_isp_ctlr, &isp_cfg) != AVDK_ERR_OK) {
        LOGE("bk_camera_isp_ctlr init failed\r\n");
        goto out;
    }

    /* Main Path (MP): 1280x720 NV12 Frame Mode -> GPU scale+rotate to 400x320 LCD + HD 720p Wi-Fi JPEG */
    bk_isp_camera_channel_config_t mp_cfg = CAM_MP_NV12_RB_INSTANCE_CONFIG(ISP_MP_W, ISP_MP_H);
    mp_cfg.port_id = ISP_MP_CHN_ID;
    mp_cfg.enable_flexa = 0;
    mp_cfg.work_mode = 0;
    mp_cfg.format = BK_PIXEL_FORMAT_NV12;
    mp_cfg.buf_cnt = 4;
    if (bk_isp_camera_channel_open(s_isp_ctlr, ISP_MP_CHN_ID, &mp_cfg) != AVDK_ERR_OK) {
        LOGE("bk_isp_camera_channel_open(MP 1280x720) failed\r\n");
        goto out;
    }

    bk_gpu_ctlr_config_t gpu_cfg = { 0 };
    gpu_cfg.rotate_degree = PREVIEW_ROTATE;
    gpu_cfg.src_width = ISP_MP_W;
    gpu_cfg.src_height = ISP_MP_H;
    gpu_cfg.dst_width = ISP_PREVIEW_W;
    gpu_cfg.dst_height = ISP_PREVIEW_H;
    gpu_cfg.src_format = BK_PIXEL_FORMAT_NV12;
    gpu_cfg.dst_format = BK_PIXEL_FORMAT_RGB565;
    gpu_cfg.compress = false;
    gpu_cfg.scale = true;
    gpu_cfg.src_buffer = NULL;
    gpu_cfg.flexa_lines = ISP_MP_FLEXA_LINES;
    gpu_cfg.flexa_buff_cnt = ISP_MP_FLEXA_BLOCKS;
    gpu_cfg.flexa = true;
    gpu_cfg.frame_malloc = gpu_frame_malloc;
    gpu_cfg.frame_free = gpu_frame_free;
    gpu_cfg.frame_done = on_gpu_frame_done;

    if (bk_gpu_ctlr_new(&s_gpu, &gpu_cfg) != BK_OK ||
        bk_gpu_init(s_gpu) != BK_OK ||
        bk_gpu_open(s_gpu) != BK_OK) {
        LOGE("GPU frame-scale preview pipeline start failed\r\n");
        goto out;
    }

    beken_thread_t mp_thread = NULL;
    if (rtos_create_thread(&mp_thread, BEKEN_DEFAULT_WORKER_PRIORITY - 1, "face_mp",
                           (beken_thread_function_t)face_mp_preview_worker_task,
                           4096, NULL) != BK_OK) {
        LOGE("create face_mp preview thread failed\r\n");
        goto out;
    }

    /* Self Path (SP): 320x320 RGB888 (ISP outputs 4B/px BGRX8888), frame mode for NPU */
    bk_isp_camera_channel_config_t sp_cfg = { 0 };
    sp_cfg.port_id = 0;
    sp_cfg.buf_cnt = 2;
    sp_cfg.enable_flexa = 0;
    sp_cfg.work_mode = 0;
    sp_cfg.width = BK_FACE_FRAME_W;
    sp_cfg.height = BK_FACE_FRAME_H;
    sp_cfg.format = BK_PIXEL_FORMAT_RGB888;
    if (bk_isp_camera_channel_open(s_isp_ctlr, ISP_SP_CHN_ID, &sp_cfg) != AVDK_ERR_OK) {
        LOGE("bk_isp_camera_channel_open(SP 320x320) failed\r\n");
        goto out;
    }

    if (s_sd_mounted && s_det_file_ok && s_ver_file_ok) {
        if (bk_face_engine_init(BK_FACE_DETECT_MODEL_PATH, BK_FACE_VERIFY_MODEL_PATH) == 0) {
            beken_thread_t nn_thread = NULL;
            if (rtos_create_thread(&nn_thread, BEKEN_APPLICATION_PRIORITY, "face_nn",
                                   (beken_thread_function_t)face_nn_worker_task,
                                   12288, NULL) != BK_OK) {
                LOGE("create face_nn worker thread failed\r\n");
            }
        } else {
            LOGE("bk_face_engine_init failed\r\n");
        }
    } else {
        LOGW("NPU engine skipped: place models on SD-NAND (%s, %s)\r\n",
             BK_FACE_DETECT_MODEL_PATH, BK_FACE_VERIFY_MODEL_PATH);
    }

    /* Start SoftAP + HW JPEG + HTTP MJPEG server (zero encode overhead until viewer connects) */
    if (face_wifi_stream_start("BK7259_LOCK", "12345678", fill_wifi_lock_info) != 0) {
        LOGW("Wi-Fi SoftAP MJPEG stream failed to start (local lock still active)\r\n");
    }

    rtos_delay_milliseconds(1000);
    LOGI("READY: example face_recognition (preview=%u nn=%u sd=%d models=%d/%d psram_free=%uB)\r\n",
         (unsigned)s_preview_frames,
         (unsigned)s_nn_frames,
         s_sd_mounted ? 1 : 0,
         s_det_file_ok ? 1 : 0,
         s_ver_file_ok ? 1 : 0,
         (unsigned)rtos_get_psram_free_heap_size());

    while (true) {
        rtos_delay_milliseconds(2000);
    }

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "face_app",
                           (beken_thread_function_t)face_app_task, 8192, NULL) != BK_OK) {
        LOGE("create face_app task failed\r\n");
        return -1;
    }
    return 0;
}
