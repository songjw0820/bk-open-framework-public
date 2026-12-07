/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <bk_private/bk_cli.h>
#include <driver/gpio.h>
#include "gpio_driver.h"

#include "bk_board.h"
#include "bk_button.h"
#include "bk_led_effect.h"

#include <string.h>
#if defined(__has_include)
#if __has_include("board_pins.h")
#include "board_pins.h"
#endif
#endif

#ifndef BOARD_LED1_GPIO
#define BOARD_LED1_GPIO (-1)
#endif
#ifndef BOARD_LED2_GPIO
#define BOARD_LED2_GPIO (-1)
#endif
#ifndef BOARD_KEY1_GPIO
#define BOARD_KEY1_GPIO (-1)
#endif

#define TAG "ex05_periph"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

static const bk_led_pattern_t s_normal_cycle[] = {
    BK_LED_PATTERN_SOLID,
    BK_LED_PATTERN_SLOW_BLINK,
    BK_LED_PATTERN_BREATHE,
    BK_LED_PATTERN_OFF,
};

static bk_led_handle_t s_led = NULL;
static beken_mutex_t s_led_lock = NULL;
static size_t s_normal_idx = 0;

static void led_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;

    if (argc < 2) {
        LOGI("usage: ap_cmd led <off|solid|slow|fast|breathe|alert>\r\n");
        return;
    }

    if (s_led == NULL || s_led_lock == NULL) {
        LOGE("led controller not ready\r\n");
        return;
    }

    const char *mode = argv[1];
    rtos_lock_mutex(&s_led_lock);
    if (strcmp(mode, "off") == 0) {
        (void)bk_led_clear_effect(s_led, BK_LED_PRIO_HIGH);
        (void)bk_led_clear_effect(s_led, BK_LED_PRIO_NORMAL);
        s_normal_idx = 3U;
    } else if (strcmp(mode, "solid") == 0) {
        (void)bk_led_clear_effect(s_led, BK_LED_PRIO_HIGH);
        (void)bk_led_set_effect(s_led, BK_LED_PRIO_NORMAL, BK_LED_PATTERN_SOLID);
        s_normal_idx = 0U;
    } else if (strcmp(mode, "slow") == 0) {
        (void)bk_led_clear_effect(s_led, BK_LED_PRIO_HIGH);
        (void)bk_led_set_effect(s_led, BK_LED_PRIO_NORMAL, BK_LED_PATTERN_SLOW_BLINK);
        s_normal_idx = 1U;
    } else if (strcmp(mode, "fast") == 0) {
        (void)bk_led_clear_effect(s_led, BK_LED_PRIO_HIGH);
        (void)bk_led_set_effect(s_led, BK_LED_PRIO_NORMAL, BK_LED_PATTERN_FAST_BLINK);
    } else if (strcmp(mode, "breathe") == 0) {
        (void)bk_led_clear_effect(s_led, BK_LED_PRIO_HIGH);
        (void)bk_led_set_effect(s_led, BK_LED_PRIO_NORMAL, BK_LED_PATTERN_BREATHE);
        s_normal_idx = 2U;
    } else if (strcmp(mode, "alert") == 0) {
        (void)bk_led_set_effect_timed(s_led,
                                      BK_LED_PRIO_HIGH,
                                      BK_LED_PATTERN_FAST_BLINK,
                                      (uint64_t)rtos_get_time(),
                                      3000U);
    } else {
        rtos_unlock_mutex(&s_led_lock);
        LOGI("usage: ap_cmd led <off|solid|slow|fast|breathe|alert>\r\n");
        return;
    }
    bk_led_pattern_t pat = bk_led_get_active_pattern(s_led);
    rtos_unlock_mutex(&s_led_lock);

    LOGI("cli led mode=%s active_pat=%d\r\n", mode, (int)pat);
}

static const struct cli_command s_periph_cmds[] = {
    {"led", "control LED effect: led <off|solid|slow|fast|breathe|alert>", led_cmd},
};

static void ex05_task(void *arg)
{
    (void)arg;

    if (bk_board_init(BK_BOARD_PROFILE_MINIMAL) != BK_OK ||
        bk_board_require_cap(BK_BOARD_CAP_BUTTON_GPIO, false) != BK_OK ||
        bk_board_require_cap(BK_BOARD_CAP_LED_GPIO, false) != BK_OK) {
        LOGE("board init/cap check failed\r\n");
        goto out;
    }

    /* Configure board LEDs & KEY1 when mapped by boards/<board>/pins.h */
    if (BOARD_LED1_GPIO >= 0) {
        gpio_dev_unmap((gpio_id_t)BOARD_LED1_GPIO);
        bk_gpio_enable_output((gpio_id_t)BOARD_LED1_GPIO);
    }
    if (BOARD_LED2_GPIO >= 0) {
        gpio_dev_unmap((gpio_id_t)BOARD_LED2_GPIO);
        bk_gpio_enable_output((gpio_id_t)BOARD_LED2_GPIO);
    }
    if (BOARD_KEY1_GPIO >= 0) {
        gpio_dev_unmap((gpio_id_t)BOARD_KEY1_GPIO);
        bk_gpio_enable_input((gpio_id_t)BOARD_KEY1_GPIO);
        bk_gpio_enable_pull((gpio_id_t)BOARD_KEY1_GPIO);
        bk_gpio_pull_up((gpio_id_t)BOARD_KEY1_GPIO);
    }

    if (rtos_init_mutex(&s_led_lock) != BK_OK) {
        LOGE("rtos_init_mutex failed\r\n");
        goto out;
    }

    bk_button_config_t bcfg = {
        .button_id = 0,
        .debounce_ms = 20,
        .double_click_window_ms = 200,
        .long_press_ms = 800,
    };
    bk_button_handle_t test_btn = NULL;
    bk_button_handle_t btn = NULL;
    if (bk_button_create(&bcfg, &test_btn) != BK_OK ||
        bk_button_create(&bcfg, &btn) != BK_OK ||
        bk_led_create(&s_led) != BK_OK) {
        LOGE("bk_button/bk_led_effect create failed\r\n");
        if (test_btn != NULL) {
            bk_button_destroy(test_btn);
        }
        if (btn != NULL) {
            bk_button_destroy(btn);
        }
        goto out;
    }

    /* Boot-time quick self-check */
    s_normal_idx = 0U;
    (void)bk_led_set_effect(s_led, BK_LED_PRIO_NORMAL, s_normal_cycle[s_normal_idx]);
    if (BOARD_LED1_GPIO >= 0) {
        bk_gpio_set_output_high((gpio_id_t)BOARD_LED1_GPIO);
    }
    if (BOARD_LED2_GPIO >= 0) {
        bk_gpio_set_output_low((gpio_id_t)BOARD_LED2_GPIO);
    }
    rtos_delay_milliseconds(200);
    if (BOARD_LED1_GPIO >= 0) {
        bk_gpio_set_output_low((gpio_id_t)BOARD_LED1_GPIO);
    }
    if (BOARD_LED2_GPIO >= 0) {
        bk_gpio_set_output_high((gpio_id_t)BOARD_LED2_GPIO);
    }

    bool key1_pressed = (BOARD_KEY1_GPIO >= 0) ? (bk_gpio_get_input((gpio_id_t)BOARD_KEY1_GPIO) == 0) : false;
    bk_button_event_t test_evt = BK_BUTTON_EVT_NONE;
    (void)bk_button_feed_sample(test_btn, true, 10, &test_evt);
    (void)bk_button_feed_sample(test_btn, true, 35, &test_evt);
    (void)bk_button_feed_sample(test_btn, false, 60, &test_evt);
    (void)bk_button_feed_sample(test_btn, false, 85, &test_evt);
    (void)bk_button_feed_sample(test_btn, false, 300, &test_evt);
    bk_button_destroy(test_btn);

    (void)cli_register_commands(s_periph_cmds, sizeof(s_periph_cmds) / sizeof(s_periph_cmds[0]));

    LOGI("PASS: example peripheral_control (LED1=%d LED2=%d KEY1=%d pressed=%d btn_evt=%d led_pat=%d)\r\n",
         BOARD_LED1_GPIO,
         BOARD_LED2_GPIO,
         BOARD_KEY1_GPIO,
         key1_pressed ? 1 : 0,
         (int)test_evt,
         (int)bk_led_get_active_pattern(s_led));

    /* Interactive 20ms polling loop */
    bool led2_alert_toggle = false;
    for (;;) {
        uint64_t now_ms = (uint64_t)rtos_get_time();
        bool pressed = (BOARD_KEY1_GPIO >= 0) ? (bk_gpio_get_input((gpio_id_t)BOARD_KEY1_GPIO) == 0) : false;
        bk_button_event_t evt = BK_BUTTON_EVT_NONE;
        (void)bk_button_feed_sample(btn, pressed, now_ms, &evt);

        uint16_t brightness_permille = 0U;
        bk_led_pattern_t active_pat = BK_LED_PATTERN_OFF;

        rtos_lock_mutex(&s_led_lock);
        if (evt == BK_BUTTON_EVT_SINGLE_CLICK) {
            s_normal_idx = (s_normal_idx + 1U) % (sizeof(s_normal_cycle) / sizeof(s_normal_cycle[0]));
            (void)bk_led_set_effect(s_led, BK_LED_PRIO_NORMAL, s_normal_cycle[s_normal_idx]);
            LOGI("KEY1 single click -> normal_pat=%d\r\n", (int)s_normal_cycle[s_normal_idx]);
        } else if (evt == BK_BUTTON_EVT_DOUBLE_CLICK) {
            (void)bk_led_set_effect_timed(s_led,
                                          BK_LED_PRIO_HIGH,
                                          BK_LED_PATTERN_FAST_BLINK,
                                          now_ms,
                                          3000U);
            LOGI("KEY1 double click -> high priority 3s alert\r\n");
        } else if (evt == BK_BUTTON_EVT_LONG_PRESS) {
            (void)bk_led_clear_effect(s_led, BK_LED_PRIO_HIGH);
            (void)bk_led_clear_effect(s_led, BK_LED_PRIO_NORMAL);
            s_normal_idx = 3U;
            LOGI("KEY1 long press -> LED off\r\n");
        }

        (void)bk_led_tick_ms(s_led, now_ms, &brightness_permille);
        active_pat = bk_led_get_active_pattern(s_led);
        rtos_unlock_mutex(&s_led_lock);

        if (BOARD_LED1_GPIO >= 0) {
            if (brightness_permille >= 500U) {
                bk_gpio_set_output_high((gpio_id_t)BOARD_LED1_GPIO);
            } else {
                bk_gpio_set_output_low((gpio_id_t)BOARD_LED1_GPIO);
            }
        }
        if (BOARD_LED2_GPIO >= 0) {
            if (active_pat == BK_LED_PATTERN_OFF) {
                bk_gpio_set_output_low((gpio_id_t)BOARD_LED2_GPIO);
            } else if (active_pat == BK_LED_PATTERN_FAST_BLINK) {
                led2_alert_toggle = !led2_alert_toggle;
                if (led2_alert_toggle) {
                    bk_gpio_set_output_high((gpio_id_t)BOARD_LED2_GPIO);
                } else {
                    bk_gpio_set_output_low((gpio_id_t)BOARD_LED2_GPIO);
                }
            } else {
                bk_gpio_set_output_high((gpio_id_t)BOARD_LED2_GPIO);
            }
        }

        rtos_delay_milliseconds(20);
    }

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex05_periph",
                           (beken_thread_function_t)ex05_task, 4096, NULL) != BK_OK) {
        LOGE("create ex05_periph task failed\r\n");
        return -1;
    }
    return 0;
}
