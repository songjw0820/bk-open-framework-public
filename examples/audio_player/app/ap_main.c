/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <driver/gpio.h>
#include "gpio_driver.h"

#include <components/bk_audio/audio_pipeline/audio_pipeline.h>
#include <components/bk_audio/audio_streams/raw_stream.h>
#include <components/bk_audio/audio_streams/onboard_speaker_stream_v2.h>
#include <components/bk_audio/audio_streams/onboard_mic_stream_v2.h>
#include "media_service.h"

#include "bk_audio_mixer.h"
#include "bk_audio_session.h"
#include "bk_board.h"

#if defined(__has_include)
#if __has_include("board_pins.h")
#include "board_pins.h"
#endif
#endif

#ifndef BOARD_PIN_PERIPH_3V3
#define BOARD_PIN_PERIPH_3V3 (-1)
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

#define TAG "ex03_audio"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define TONE_SAMPLES_PER_20MS 320U /* 16 kHz, 20 ms mono */
#define TONE_FRAMES           20U  /* 400 ms chime */
#define MIC_READ_BYTES        1280 /* 16 kHz, 20 ms, 2ch, 16-bit */
#define MIC_FRAMES            25U  /* 500 ms capture */

static int16_t s_voice[BK_AUDIO_PCM_20MS_SAMPLES];
static int16_t s_prompt[BK_AUDIO_PCM_20MS_SAMPLES];
static int16_t s_mixed[BK_AUDIO_PCM_20MS_SAMPLES];

/* 16-point 800 Hz sine LUT at 16 kHz (20 samples/cycle, scaled to ~-12 dBFS). */
static const int16_t k_sine_20[20] = {
       0,  1854,  3526,  4854,  5706,  6000,  5706,  4854,  3526,  1854,
       0, -1854, -3526, -4854, -5706, -6000, -5706, -4854, -3526, -1854,
};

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

static bk_err_t play_speaker_chime(void)
{
    if (BOARD_AUDIO_PA_GPIO < 0) {
        LOGW("SKIP speaker: BOARD_AUDIO_PA_GPIO not mapped\r\n");
        return BK_OK;
    }

    audio_pipeline_cfg_t pipe_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    audio_pipeline_handle_t pipe = audio_pipeline_init(&pipe_cfg);
    if (pipe == NULL) {
        return BK_FAIL;
    }

    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_cfg.type = AUDIO_STREAM_WRITER;
    raw_cfg.out_block_size = (int)(TONE_SAMPLES_PER_20MS * sizeof(int16_t));
    raw_cfg.out_block_num = 2;
    audio_element_handle_t raw_wr = raw_stream_init(&raw_cfg);

    onboard_speaker_stream_cfg_t spk_cfg = ONBOARD_SPEAKER_STREAM_CFG_DEFAULT();
    spk_cfg.chl_num = 1;
    for (uint32_t i = 0; i < AUD_DAC_SOURCE_MAX; i++) {
        spk_cfg.sample_rate[i] = 16000;
        spk_cfg.frame_size[i] = TONE_SAMPLES_PER_20MS * sizeof(int16_t);
    }
    spk_cfg.dig_gain = -6.0f;
    spk_cfg.pa_ctrl_en = true;
    spk_cfg.pa_ctrl_gpio = (uint16_t)BOARD_AUDIO_PA_GPIO;
    spk_cfg.pa_on_level = (uint8_t)BOARD_AUDIO_PA_ACTIVE_HIGH;
    spk_cfg.pa_on_delay = 10;
    spk_cfg.pa_off_delay = 10;
    audio_element_handle_t spk = onboard_speaker_stream_init(&spk_cfg);

    if (raw_wr == NULL || spk == NULL) {
        audio_pipeline_deinit(pipe);
        return BK_FAIL;
    }

    audio_pipeline_register(pipe, raw_wr, "raw_wr");
    audio_pipeline_register(pipe, spk, "spk");
    audio_pipeline_link(pipe, (const char *[]){"raw_wr", "spk"}, 2);
    audio_pipeline_run(pipe);

    int16_t frame[TONE_SAMPLES_PER_20MS];
    for (size_t i = 0; i < TONE_SAMPLES_PER_20MS; i++) {
        frame[i] = k_sine_20[i % 20U];
    }
    for (size_t f = 0; f < TONE_FRAMES; f++) {
        raw_stream_write(raw_wr, (char *)frame, sizeof(frame));
    }
    rtos_delay_milliseconds(60);

    audio_pipeline_stop(pipe);
    audio_pipeline_wait_for_stop(pipe);
    audio_pipeline_terminate(pipe);
    audio_pipeline_unlink(pipe);
    audio_pipeline_deinit(pipe);
    return BK_OK;
}

static bk_err_t capture_dual_dmic_and_doa(uint32_t *out_rms0, uint32_t *out_rms1, int *out_best_lag)
{
    *out_rms0 = 0;
    *out_rms1 = 0;
    *out_best_lag = 0;

    if (BOARD_AUDIO_DMIC_CLK_GPIO < 0 || BOARD_AUDIO_DMIC_DAT_GPIO < 0) {
        LOGW("SKIP DMIC: DMIC GPIOs not mapped\r\n");
        return BK_OK;
    }

    audio_pipeline_cfg_t pipe_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    audio_pipeline_handle_t pipe = audio_pipeline_init(&pipe_cfg);
    if (pipe == NULL) {
        return BK_FAIL;
    }

    onboard_mic_stream_cfg_t mic_cfg = ONBOARD_MIC_ADC_STREAM_CFG_DEFAULT();
    mic_cfg.adc_cfg.sample_rate = 16000;
    mic_cfg.adc_cfg.chl_num = 2;
    mic_cfg.adc_cfg.aec_en = 0;
    mic_cfg.ch_bitmap = BOARD_AUDIO_CH_BITMAP;
    mic_cfg.dmic_en = 1;
    mic_cfg.dmic_cfg.dmic_clk_gpio = (gpio_id_t)BOARD_AUDIO_DMIC_CLK_GPIO;
    mic_cfg.dmic_cfg.dmic_data_gpio = (gpio_id_t)BOARD_AUDIO_DMIC_DAT_GPIO;
    mic_cfg.dmic_cfg.dmic_mode = (aud_dmic_mode_t)BOARD_AUDIO_DMIC_MODE;
    mic_cfg.frame_size = 640;
    mic_cfg.out_block_size = MIC_READ_BYTES;
    mic_cfg.out_block_num = 2;
    audio_element_handle_t mic = onboard_mic_stream_init(&mic_cfg);

    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();
    raw_cfg.type = AUDIO_STREAM_READER;
    raw_cfg.out_block_size = MIC_READ_BYTES;
    raw_cfg.out_block_num = 2;
    audio_element_handle_t raw_rd = raw_stream_init(&raw_cfg);

    if (mic == NULL || raw_rd == NULL) {
        audio_pipeline_deinit(pipe);
        return BK_FAIL;
    }

    audio_pipeline_register(pipe, mic, "mic");
    audio_pipeline_register(pipe, raw_rd, "raw_rd");
    audio_pipeline_link(pipe, (const char *[]){"mic", "raw_rd"}, 2);
    audio_pipeline_run(pipe);

    int16_t pcm[MIC_READ_BYTES / sizeof(int16_t)];
    uint64_t sum_sq0 = 0;
    uint64_t sum_sq1 = 0;
    uint32_t total_pairs = 0;
    int64_t xcorr[17] = {0}; /* lag -8 .. +8 */

    for (size_t f = 0; f < MIC_FRAMES; f++) {
        int rd = raw_stream_read(raw_rd, (char *)pcm, sizeof(pcm));
        if (rd <= 0) {
            continue;
        }
        size_t pairs = (size_t)rd / (2U * sizeof(int16_t));
        for (size_t i = 0; i < pairs; i++) {
            int32_t s0 = pcm[2U * i];
            int32_t s1 = pcm[2U * i + 1U];
            sum_sq0 += (uint64_t)(s0 * s0);
            sum_sq1 += (uint64_t)(s1 * s1);
            if (i >= 8U && (i + 8U) < pairs) {
                for (int lag = -8; lag <= 8; lag++) {
                    xcorr[lag + 8] += (int64_t)s0 * (int64_t)pcm[2U * (size_t)((int)i + lag) + 1U];
                }
            }
        }
        total_pairs += (uint32_t)pairs;
    }

    audio_pipeline_stop(pipe);
    audio_pipeline_wait_for_stop(pipe);
    audio_pipeline_terminate(pipe);
    audio_pipeline_unlink(pipe);
    audio_pipeline_deinit(pipe);

    if (total_pairs > 0U) {
        uint64_t mean0 = sum_sq0 / total_pairs;
        uint64_t mean1 = sum_sq1 / total_pairs;
        /* Integer sqrt */
        uint32_t r0 = 0, r1 = 0;
        while ((uint64_t)(r0 + 1U) * (r0 + 1U) <= mean0) r0++;
        while ((uint64_t)(r1 + 1U) * (r1 + 1U) <= mean1) r1++;
        *out_rms0 = r0;
        *out_rms1 = r1;
    }

    int best_lag = 0;
    int64_t best_val = xcorr[8];
    for (int lag = -8; lag <= 8; lag++) {
        if (xcorr[lag + 8] > best_val) {
            best_val = xcorr[lag + 8];
            best_lag = lag;
        }
    }
    *out_best_lag = best_lag;
    return (total_pairs > 0U) ? BK_OK : BK_FAIL;
}

static void ex03_task(void *arg)
{
    (void)arg;

    if (bk_board_init(BK_BOARD_PROFILE_ROBOT) != BK_OK) {
        LOGE("bk_board_init failed\r\n");
        goto out;
    }

    set_gpio_out(BOARD_PIN_PERIPH_3V3, true);
    media_service_init();

    bk_audio_session_config_t cfg = {
        .downlink_ring_frames = 4,
        .enable_aec = true,
    };
    bk_audio_session_handle_t sess = NULL;
    if (bk_audio_session_create(&cfg, &sess) != BK_OK) {
        LOGE("bk_audio_session_create failed\r\n");
        goto out;
    }

    s_voice[0] = 1000;
    s_prompt[0] = 2000;

    if (bk_audio_mixer_mix_20ms(BK_AUDIO_MIX_MODE_DUCKING,
                                s_voice, s_prompt, 64U, 256U, s_mixed) != BK_OK ||
        bk_audio_session_write_downlink_20ms(sess, s_mixed, 10) != BK_OK ||
        bk_audio_session_read_downlink_20ms(sess, s_mixed) != BK_OK) {
        LOGE("audio session/mixer verify failed\r\n");
        bk_audio_session_destroy(sess);
        goto out;
    }

    bk_err_t spk_ret = play_speaker_chime();
    uint32_t rms0 = 0, rms1 = 0;
    int best_lag = 0;
    bk_err_t mic_ret = capture_dual_dmic_and_doa(&rms0, &rms1, &best_lag);

    if (spk_ret != BK_OK || mic_ret != BK_OK) {
        LOGE("hardware audio failed (spk=%d mic=%d)\r\n", spk_ret, mic_ret);
        bk_audio_session_destroy(sess);
        goto out;
    }

    LOGI("PASS: example audio_player (mixer=%d PA=%d ch0_rms=%u ch1_rms=%u doa_lag=%d)\r\n",
         (int)s_mixed[0], BOARD_AUDIO_PA_GPIO, (unsigned)rms0, (unsigned)rms1, best_lag);

    bk_audio_session_destroy(sess);
    bk_board_deinit();

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex03_audio",
                           (beken_thread_function_t)ex03_task, 8192, NULL) != BK_OK) {
        LOGE("create ex03_audio task failed\r\n");
        return -1;
    }
    return 0;
}
