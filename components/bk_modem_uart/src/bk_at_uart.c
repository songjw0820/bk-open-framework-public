/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Adapted from 78/esp-ml307 (Apache License 2.0) for bk-open-framework.
 */
#include "bk_at_uart.h"
#include "bk_port_mem.h"
#include "bk_port_os.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef BEKEN_PLATFORM
#include <driver/gpio.h>
#include "gpio_driver.h"
#include <driver/uart.h>
#include <driver/uart_types.h>
#endif

typedef struct {
    bool active;
    bk_at_urc_cb_t cb;
    void *user_ctx;
} bk_at_urc_slot_t;

struct bk_at_uart {
    bk_at_uart_config_t cfg;
    bool initialized;
    bool dtr_state;
    bool wait_for_response;
    bool wait_for_prompt;
    volatile bool cmd_done;
    volatile bool cmd_error;
    bk_at_error_t last_error;

    char rx_buf[BK_MODEM_AT_RX_BUF_SIZE];
    size_t rx_len;

    char last_response[BK_MODEM_AT_MAX_RESP_LEN];

    /* One maximum UART-NIC frame (4-byte header + 4095-byte payload). */
    uint8_t nic_acc[4U + BK_UART_NIC_MAX_PAYLOAD];
    size_t nic_acc_len;
    uint8_t nic_tx_buf[4U + 2048U];
    uint8_t nic_rx_tmp[2048U];
    uint8_t nic_tx_seq;

    bk_uart_nic_rx_cb_t nic_rx_cb;
    void *nic_rx_ctx;

    bk_at_urc_slot_t urc_slots[BK_MODEM_AT_MAX_URC_CBS];

    bk_port_mutex_t cmd_mutex;
    bk_port_mutex_t tx_mutex;
    bk_port_mutex_t rx_mutex;
    bk_port_mutex_t urc_mutex;
    bk_port_mutex_t nic_cb_mutex;
    bk_port_thread_t rx_thread;
    volatile bool rx_thread_stop;
    volatile bool rx_thread_running;
#ifdef BEKEN_PLATFORM
    beken_semaphore_t rx_sema;
    beken_semaphore_t srdy_sema;
    volatile bool srdy_pulse_flag;
#endif
};

static bool is_int_token(const char *s, size_t len)
{
    if (len == 0 || len >= 10) {
        return false;
    }
    size_t start = 0;
    if (s[0] == '-' || s[0] == '+') {
        if (len == 1) {
            return false;
        }
        start = 1;
    }
    for (size_t i = start; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

static bool has_dot(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '.') {
            return true;
        }
    }
    return false;
}

static size_t trim_span(const char *s, size_t len, size_t *out_start)
{
    size_t start = 0;
    while (start < len && (s[start] == ' ' || s[start] == '\t')) {
        start++;
    }
    while (len > start && (s[len - 1] == ' ' || s[len - 1] == '\t')) {
        len--;
    }
    *out_start = start;
    return len - start;
}

static void parse_urc_arguments(const char *values,
                                size_t values_len,
                                bk_at_arg_t *out_args,
                                size_t *out_count)
{
    size_t count = 0;
    size_t pos = 0;

    while (pos < values_len && count < BK_MODEM_AT_MAX_ARGS) {
        bool in_quotes = false;
        size_t end = pos;
        while (end < values_len) {
            if (values[end] == '"') {
                in_quotes = !in_quotes;
            } else if (values[end] == ',' && !in_quotes) {
                break;
            }
            end++;
        }

        size_t tok_start = 0;
        size_t tok_len = trim_span(values + pos, end - pos, &tok_start);
        const char *tok = values + pos + tok_start;

        bk_at_arg_t *arg = &out_args[count];
        memset(arg, 0, sizeof(*arg));

        if (tok_len >= 2 && tok[0] == '"' && tok[tok_len - 1] == '"') {
            arg->type = BK_AT_ARG_STRING;
            size_t copy_len = tok_len - 2;
            if (copy_len >= BK_MODEM_AT_MAX_ARG_LEN) {
                copy_len = BK_MODEM_AT_MAX_ARG_LEN - 1;
            }
            memcpy(arg->string_value, tok + 1, copy_len);
            arg->string_value[copy_len] = '\0';
        } else if (has_dot(tok, tok_len) && tok_len > 0 &&
                   (isdigit((unsigned char)tok[0]) || tok[0] == '-')) {
            char tmp[64];
            size_t copy_len = tok_len < sizeof(tmp) - 1 ? tok_len : sizeof(tmp) - 1;
            memcpy(tmp, tok, copy_len);
            tmp[copy_len] = '\0';
            arg->type = BK_AT_ARG_DOUBLE;
            arg->double_value = strtod(tmp, NULL);
            size_t str_len = tok_len < BK_MODEM_AT_MAX_ARG_LEN - 1 ? tok_len : BK_MODEM_AT_MAX_ARG_LEN - 1;
            memcpy(arg->string_value, tok, str_len);
            arg->string_value[str_len] = '\0';
        } else if (is_int_token(tok, tok_len)) {
            char tmp[32];
            memcpy(tmp, tok, tok_len);
            tmp[tok_len] = '\0';
            arg->type = BK_AT_ARG_INT;
            arg->int_value = (int32_t)strtol(tmp, NULL, 10);
            size_t str_len = tok_len < BK_MODEM_AT_MAX_ARG_LEN - 1 ? tok_len : BK_MODEM_AT_MAX_ARG_LEN - 1;
            memcpy(arg->string_value, tok, str_len);
            arg->string_value[str_len] = '\0';
        } else {
            arg->type = BK_AT_ARG_STRING;
            size_t copy_len = tok_len < BK_MODEM_AT_MAX_ARG_LEN - 1 ? tok_len : BK_MODEM_AT_MAX_ARG_LEN - 1;
            memcpy(arg->string_value, tok, copy_len);
            arg->string_value[copy_len] = '\0';
        }

        count++;
        if (end >= values_len) {
            break;
        }
        pos = end + 1;
    }

    *out_count = count;
}

static void dispatch_urc(bk_at_uart_t *uart,
                         const char *command,
                         const bk_at_arg_t *args,
                         size_t arg_count)
{
    if (strcmp(command, "CME ERROR") == 0) {
        uart->last_error.code = BK_AT_ERRC_CME_ERROR;
        uart->last_error.cme_code = (arg_count > 0) ? (int)args[0].int_value : -1;
        uart->last_error.hal_err = BK_ERR_IO;
        uart->cmd_error = true;
        return;
    }

    bk_at_urc_slot_t snapshot[BK_MODEM_AT_MAX_URC_CBS];
    bk_port_mutex_lock(uart->urc_mutex, 0xFFFFFFFFU);
    memcpy(snapshot, uart->urc_slots, sizeof(snapshot));
    bk_port_mutex_unlock(uart->urc_mutex);

    for (size_t i = 0; i < BK_MODEM_AT_MAX_URC_CBS; i++) {
        if (snapshot[i].active && snapshot[i].cb != NULL) {
            snapshot[i].cb(command, args, arg_count, snapshot[i].user_ctx);
        }
    }
}

static void rx_consume(bk_at_uart_t *uart, size_t count)
{
    if (count >= uart->rx_len) {
        uart->rx_len = 0;
        uart->rx_buf[0] = '\0';
        return;
    }
    memmove(uart->rx_buf, uart->rx_buf + count, uart->rx_len - count);
    uart->rx_len -= count;
    uart->rx_buf[uart->rx_len] = '\0';
}

static bool parse_one_line(bk_at_uart_t *uart)
{
    char urc_cmd[BK_MODEM_AT_MAX_CMD_LEN] = {0};
    char urc_vals[BK_MODEM_AT_MAX_RESP_LEN] = {0};
    size_t urc_vals_len = 0;
    bool has_urc = false;

    bk_port_mutex_lock(uart->rx_mutex, 0xFFFFFFFFU);

    if (uart->rx_len == 0) {
        bk_port_mutex_unlock(uart->rx_mutex);
        return false;
    }

    if (uart->wait_for_prompt && uart->rx_buf[0] == '>') {
        rx_consume(uart, 1);
        uart->cmd_done = true;
        bk_port_mutex_unlock(uart->rx_mutex);
        return true;
    }

    const char *crlf = strstr(uart->rx_buf, "\r\n");
    size_t line_len = 0;

    if (crlf == NULL) {
        /* Workaround from esp-ml307: +MHTTPURC: "ind",... may omit trailing \r\n */
        if (uart->rx_len >= 16 && memcmp(uart->rx_buf, "+MHTTPURC: \"ind\"", 16) == 0) {
            const char *next_plus = strchr(uart->rx_buf + 1, '+');
            if (next_plus != NULL) {
                line_len = (size_t)(next_plus - uart->rx_buf);
            } else {
                line_len = uart->rx_len;
            }
            /* Parse without CRLF by consuming line_len below */
            size_t cmd_copy = 0;
            const char *colon = memchr(uart->rx_buf, ':', line_len);
            if (colon != NULL) {
                cmd_copy = (size_t)(colon - uart->rx_buf - 1);
                if (cmd_copy >= sizeof(urc_cmd)) {
                    cmd_copy = sizeof(urc_cmd) - 1;
                }
                memcpy(urc_cmd, uart->rx_buf + 1, cmd_copy);
                urc_cmd[cmd_copy] = '\0';

                const char *val_start = colon + 1;
                size_t rem = line_len - (size_t)(val_start - uart->rx_buf);
                while (rem > 0 && *val_start == ' ') {
                    val_start++;
                    rem--;
                }
                urc_vals_len = rem < sizeof(urc_vals) - 1 ? rem : sizeof(urc_vals) - 1;
                memcpy(urc_vals, val_start, urc_vals_len);
                urc_vals[urc_vals_len] = '\0';
                has_urc = true;
            }
            rx_consume(uart, line_len);
            bk_port_mutex_unlock(uart->rx_mutex);
            if (has_urc) {
                bk_at_arg_t args[BK_MODEM_AT_MAX_ARGS];
                size_t arg_count = 0;
                parse_urc_arguments(urc_vals, urc_vals_len, args, &arg_count);
                dispatch_urc(uart, urc_cmd, args, arg_count);
            }
            return true;
        }
        bk_port_mutex_unlock(uart->rx_mutex);
        return false;
    }

    line_len = (size_t)(crlf - uart->rx_buf);

    if (line_len == 0) {
        rx_consume(uart, 2);
        bk_port_mutex_unlock(uart->rx_mutex);
        return true;
    }

    if (uart->rx_buf[0] == '+') {
        const char *colon = memchr(uart->rx_buf, ':', line_len);
        if (colon == NULL) {
            size_t cmd_copy = line_len - 1;
            if (cmd_copy >= sizeof(urc_cmd)) {
                cmd_copy = sizeof(urc_cmd) - 1;
            }
            memcpy(urc_cmd, uart->rx_buf + 1, cmd_copy);
            urc_cmd[cmd_copy] = '\0';
        } else {
            size_t cmd_copy = (size_t)(colon - uart->rx_buf - 1);
            if (cmd_copy >= sizeof(urc_cmd)) {
                cmd_copy = sizeof(urc_cmd) - 1;
            }
            memcpy(urc_cmd, uart->rx_buf + 1, cmd_copy);
            urc_cmd[cmd_copy] = '\0';

            const char *val_start = colon + 1;
            size_t rem = line_len - (size_t)(val_start - uart->rx_buf);
            while (rem > 0 && *val_start == ' ') {
                val_start++;
                rem--;
            }
            urc_vals_len = rem < sizeof(urc_vals) - 1 ? rem : sizeof(urc_vals) - 1;
            memcpy(urc_vals, val_start, urc_vals_len);
            urc_vals[urc_vals_len] = '\0';
        }
        has_urc = true;
        rx_consume(uart, line_len + 2);
    } else if (line_len == 2 && memcmp(uart->rx_buf, "OK", 2) == 0) {
        rx_consume(uart, 4);
        uart->cmd_done = true;
    } else if (line_len == 5 && memcmp(uart->rx_buf, "ERROR", 5) == 0) {
        rx_consume(uart, 7);
        uart->last_error.code = BK_AT_ERRC_COMMAND_ERROR;
        uart->last_error.cme_code = 0;
        uart->last_error.hal_err = BK_ERR_IO;
        uart->cmd_error = true;
    } else if ((uint8_t)uart->rx_buf[0] == 0xE0U) {
        /* 4G wakeup byte, ignore */
        rx_consume(uart, line_len + 2);
    } else {
        size_t copy_len = line_len < sizeof(uart->last_response) - 1
                              ? line_len
                              : sizeof(uart->last_response) - 1;
        memcpy(uart->last_response, uart->rx_buf, copy_len);
        uart->last_response[copy_len] = '\0';
        rx_consume(uart, line_len + 2);
    }

    bk_port_mutex_unlock(uart->rx_mutex);

    if (has_urc && urc_cmd[0] != '\0') {
        bk_at_arg_t args[BK_MODEM_AT_MAX_ARGS];
        size_t arg_count = 0;
        parse_urc_arguments(urc_vals, urc_vals_len, args, &arg_count);
        dispatch_urc(uart, urc_cmd, args, arg_count);
    }

    return true;
}

#ifdef BEKEN_PLATFORM
static bk_at_uart_t *s_srdy_uart = NULL;

static uart_src_clk_t uart_src_clk_for_baud(uint32_t baud_rate)
{
    /* 26 MHz XTAL divides 2M (div=13) and 5.2M (div=5) exactly; 3M/6M need 120 MHz APLL. */
    if (baud_rate == 3000000U || baud_rate == 6000000U) {
        return UART_SCLK_APLL;
    }
    return UART_SCLK_XTAL_26M;
}

static void bk_at_uart_srdy_isr_cb(gpio_id_t gpio_id)
{
    bk_gpio_clear_interrupt(gpio_id);
    bk_at_uart_t *uart = s_srdy_uart;
    if (uart != NULL && (gpio_id_t)uart->cfg.ri_pin == gpio_id) {
        uart->srdy_pulse_flag = true;
        if (uart->srdy_sema != NULL) {
            (void)rtos_set_semaphore(&uart->srdy_sema);
        }
    }
}
#endif

static uint8_t uart_nic_checksum(uint8_t b0, uint8_t b1, uint8_t b2)
{
    uint32_t sum = (uint32_t)b0 + (uint32_t)b1 + (uint32_t)b2;
    return (uint8_t)(((sum >> 8) ^ sum ^ 0x3U) & 0xFFU);
}

static int platform_tx_frame(bk_at_uart_t *uart, const uint8_t *data, size_t len, uint8_t frame_type)
{
    if (uart == NULL || data == NULL || len == 0U) {
        return -1;
    }

    bk_port_mutex_lock(uart->tx_mutex, 0xFFFFFFFFU);
    int ret = -1;

    if (uart->cfg.uart_nic_mode) {
        if (len > BK_UART_NIC_MAX_PAYLOAD) {
            bk_port_mutex_unlock(uart->tx_mutex);
            return -1;
        }
        uint8_t *frame = uart->nic_tx_buf;
        bool heap_buf = false;
        if (len > 2048U) {
            frame = (uint8_t *)bk_port_malloc(len + 4U, BK_MEM_CAP_DEFAULT, "uart_nic");
            if (frame == NULL) {
                bk_port_mutex_unlock(uart->tx_mutex);
                return -1;
            }
            heap_buf = true;
        }

        uint8_t seq = (uint8_t)(uart->nic_tx_seq++ & 0x0FU);
        frame[0] = (uint8_t)(len & 0xFFU);
        frame[1] = (uint8_t)(((len >> 8) & 0x0FU) | (seq << 4));
        frame[2] = (uint8_t)((frame_type & 0x03U) << 2);
        frame[3] = uart_nic_checksum(frame[0], frame[1], frame[2]);
        memcpy(frame + 4, data, len);

        if (uart->cfg.ops.tx_fn != NULL) {
            ret = uart->cfg.ops.tx_fn(frame, len + 4U, uart->cfg.ops.user_ctx);
        }
#ifdef BEKEN_PLATFORM
        else {
            if (uart->cfg.dtr_pin >= 0) {
                bk_gpio_set_output_low((gpio_id_t)uart->cfg.dtr_pin);
            }
            if (uart->cfg.ri_pin >= 0) {
                for (int i = 0; i < 3; ++i) {
                    if (bk_gpio_get_input((gpio_id_t)uart->cfg.ri_pin) == 0) {
                        break;
                    }
                    rtos_delay_milliseconds(10);
                }
                uart->srdy_pulse_flag = false;
                if (uart->srdy_sema != NULL) {
                    (void)rtos_get_semaphore(&uart->srdy_sema, 0);
                }
            }
            bk_err_t werr = bk_uart_write_bytes((uart_id_t)uart->cfg.uart_port, frame, (uint32_t)(len + 4U));
            if (werr == BK_OK) {
                if (uart->cfg.ri_pin >= 0) {
                    if (uart->srdy_sema != NULL) {
                        (void)rtos_get_semaphore(&uart->srdy_sema, 10);
                    } else {
                        for (int i = 0; i < 5 && !uart->srdy_pulse_flag; ++i) {
                            rtos_delay_milliseconds(2);
                        }
                    }
                }
                ret = (int)(len + 4U);
            } else {
                ret = -1;
            }
        }
#endif
        if (heap_buf) {
            bk_port_free(frame);
        }
        bk_port_mutex_unlock(uart->tx_mutex);
        return (ret >= 4) ? (ret - 4) : ret;
    }

    if (uart->cfg.ops.tx_fn != NULL) {
        ret = uart->cfg.ops.tx_fn(data, len, uart->cfg.ops.user_ctx);
    }
#ifdef BEKEN_PLATFORM
    else {
        bk_err_t werr = bk_uart_write_bytes((uart_id_t)uart->cfg.uart_port, data, (uint32_t)len);
        ret = (werr == BK_OK) ? (int)len : -1;
    }
#endif
    bk_port_mutex_unlock(uart->tx_mutex);
    return ret;
}

static int platform_tx(bk_at_uart_t *uart, const uint8_t *data, size_t len)
{
    return platform_tx_frame(uart, data, len, BK_UART_NIC_FRAME_AT);
}

#ifdef BEKEN_PLATFORM
static void bk_at_uart_rx_isr_cb(uart_id_t id, void *param)
{
    (void)id;
    bk_at_uart_t *uart = (bk_at_uart_t *)param;
    if (uart != NULL && uart->rx_sema != NULL) {
        (void)rtos_set_semaphore(&uart->rx_sema);
    }
}
#endif

static int platform_rx(bk_at_uart_t *uart, uint8_t *buf, size_t max_len, uint32_t timeout_ms)
{
    if (uart->cfg.ops.rx_fn != NULL) {
        return uart->cfg.ops.rx_fn(buf, max_len, timeout_ms, uart->cfg.ops.user_ctx);
    }
#ifdef BEKEN_PLATFORM
    if (uart->rx_sema != NULL) {
        if (rtos_get_semaphore(&uart->rx_sema, timeout_ms) != kNoErr) {
            return 0;
        }
        int n = bk_uart_read_bytes((uart_id_t)uart->cfg.uart_port, buf, (uint32_t)max_len, 0);
        if (n == (int)max_len) {
            (void)rtos_set_semaphore(&uart->rx_sema);
        }
        return n;
    }
    return bk_uart_read_bytes((uart_id_t)uart->cfg.uart_port, buf, (uint32_t)max_len, timeout_ms);
#else
    (void)buf;
    (void)max_len;
    (void)timeout_ms;
    return 0;
#endif
}

bk_at_uart_t *bk_at_uart_create(const bk_at_uart_config_t *config)
{
    if (config == NULL) {
        return NULL;
    }

    bk_at_uart_t *uart = (bk_at_uart_t *)bk_port_calloc(1, sizeof(bk_at_uart_t),
                                                        BK_MEM_CAP_DEFAULT, "bk_at_uart");
    if (uart == NULL) {
        return NULL;
    }

    uart->cfg = *config;
    if (uart->cfg.baud_rate == 0) {
        uart->cfg.baud_rate = BK_MODEM_UART_DEFAULT_BAUD;
    }

    if (bk_port_mutex_create(false, &uart->cmd_mutex) != BK_OK ||
        bk_port_mutex_create(false, &uart->tx_mutex) != BK_OK ||
        bk_port_mutex_create(false, &uart->rx_mutex) != BK_OK ||
        bk_port_mutex_create(false, &uart->urc_mutex) != BK_OK ||
        bk_port_mutex_create(false, &uart->nic_cb_mutex) != BK_OK) {
        bk_at_uart_destroy(uart);
        return NULL;
    }

    return uart;
}

void bk_at_uart_destroy(bk_at_uart_t *uart)
{
    if (uart == NULL) {
        return;
    }
    if (uart->initialized) {
        bk_at_uart_deinit(uart);
    }
    if (uart->cmd_mutex != NULL) {
        bk_port_mutex_destroy(uart->cmd_mutex);
    }
    if (uart->tx_mutex != NULL) {
        bk_port_mutex_destroy(uart->tx_mutex);
    }
    if (uart->rx_mutex != NULL) {
        bk_port_mutex_destroy(uart->rx_mutex);
    }
    if (uart->urc_mutex != NULL) {
        bk_port_mutex_destroy(uart->urc_mutex);
    }
    if (uart->nic_cb_mutex != NULL) {
        bk_port_mutex_destroy(uart->nic_cb_mutex);
    }
    bk_port_free(uart);
}

bk_err_t bk_at_uart_init(bk_at_uart_t *uart)
{
    if (uart == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (uart->initialized) {
        return BK_OK;
    }

#ifdef BEKEN_PLATFORM
    if (uart->cfg.ops.tx_fn == NULL) {
        gpio_dev_t txd_dev = GPIO_DEV_NONE;
        gpio_dev_t rxd_dev = GPIO_DEV_NONE;
        if (uart->cfg.uart_port == UART_ID_0) {
            txd_dev = GPIO_DEV_UART0_TXD;
            rxd_dev = GPIO_DEV_UART0_RXD;
        } else if (uart->cfg.uart_port == UART_ID_1) {
            txd_dev = GPIO_DEV_UART1_TXD;
            rxd_dev = GPIO_DEV_UART1_RXD;
        } else if (uart->cfg.uart_port == UART_ID_2) {
            txd_dev = GPIO_DEV_UART2_TXD;
            rxd_dev = GPIO_DEV_UART2_RXD;
        }
        if (uart->cfg.tx_pin >= 0 && txd_dev != GPIO_DEV_NONE) {
            gpio_dev_unmap((gpio_id_t)uart->cfg.tx_pin);
            gpio_dev_map((gpio_id_t)uart->cfg.tx_pin, txd_dev);
        }
        if (uart->cfg.rx_pin >= 0 && rxd_dev != GPIO_DEV_NONE) {
            gpio_dev_unmap((gpio_id_t)uart->cfg.rx_pin);
            gpio_dev_map((gpio_id_t)uart->cfg.rx_pin, rxd_dev);
            bk_gpio_enable_pull((gpio_id_t)uart->cfg.rx_pin);
            bk_gpio_pull_up((gpio_id_t)uart->cfg.rx_pin);
        }
        if (uart->cfg.power_pin >= 0) {
            gpio_dev_unmap((gpio_id_t)uart->cfg.power_pin);
            bk_gpio_enable_output((gpio_id_t)uart->cfg.power_pin);
        }
        if (uart->cfg.dtr_pin >= 0) {
            gpio_dev_unmap((gpio_id_t)uart->cfg.dtr_pin);
            bk_gpio_enable_output((gpio_id_t)uart->cfg.dtr_pin);
            bk_gpio_set_output_low((gpio_id_t)uart->cfg.dtr_pin);
        }
        if (uart->cfg.ri_pin >= 0) {
            gpio_dev_unmap((gpio_id_t)uart->cfg.ri_pin);
            bk_gpio_enable_input((gpio_id_t)uart->cfg.ri_pin);
            bk_gpio_enable_pull((gpio_id_t)uart->cfg.ri_pin);
            bk_gpio_pull_up((gpio_id_t)uart->cfg.ri_pin);
        }
        uart_config_t ucfg = {
            .baud_rate = uart->cfg.baud_rate,
            .data_bits = UART_DATA_8_BITS,
            .parity = UART_PARITY_NONE,
            .stop_bits = UART_STOP_BITS_1,
            .flow_ctrl = UART_FLOWCTRL_DISABLE,
            .src_clk = uart_src_clk_for_baud(uart->cfg.baud_rate),
#if CONFIG_UART_RX_DMA
            .rx_dma_rewind_when_fifo_empty = 0,
            .rx_dma_en = UART_DMA_ENABLE,
#endif
        };
        bk_err_t err = bk_uart_init((uart_id_t)uart->cfg.uart_port, &ucfg);
        if (err != BK_OK) {
            return err;
        }
        if (uart->rx_sema == NULL) {
            (void)rtos_init_semaphore(&uart->rx_sema, 1);
        }
        if (uart->cfg.uart_nic_mode && uart->cfg.ri_pin >= 0) {
            if (uart->srdy_sema == NULL) {
                (void)rtos_init_semaphore(&uart->srdy_sema, 1);
            }
            s_srdy_uart = uart;
            (void)bk_gpio_set_interrupt_type((gpio_id_t)uart->cfg.ri_pin, GPIO_INT_TYPE_FALLING_EDGE);
            (void)bk_gpio_register_isr((gpio_id_t)uart->cfg.ri_pin, bk_at_uart_srdy_isr_cb);
            (void)bk_gpio_enable_interrupt((gpio_id_t)uart->cfg.ri_pin);
        }
        (void)bk_uart_register_rx_isr((uart_id_t)uart->cfg.uart_port, bk_at_uart_rx_isr_cb, uart);
        bk_uart_enable_rx_interrupt((uart_id_t)uart->cfg.uart_port);
    }
#endif

    uart->initialized = true;
    return BK_OK;
}

bk_err_t bk_at_uart_deinit(bk_at_uart_t *uart)
{
    if (uart == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (!uart->initialized) {
        return BK_OK;
    }

    (void)bk_at_uart_stop_rx_thread(uart);

#ifdef BEKEN_PLATFORM
    if (uart->cfg.ops.tx_fn == NULL) {
        bk_uart_disable_rx_interrupt((uart_id_t)uart->cfg.uart_port);
        (void)bk_uart_register_rx_isr((uart_id_t)uart->cfg.uart_port, NULL, NULL);
        if (uart->cfg.uart_nic_mode && uart->cfg.ri_pin >= 0) {
            (void)bk_gpio_disable_interrupt((gpio_id_t)uart->cfg.ri_pin);
            (void)bk_gpio_register_isr((gpio_id_t)uart->cfg.ri_pin, NULL);
            if (s_srdy_uart == uart) {
                s_srdy_uart = NULL;
            }
            if (uart->srdy_sema != NULL) {
                (void)rtos_deinit_semaphore(&uart->srdy_sema);
                uart->srdy_sema = NULL;
            }
        }
        bk_uart_deinit((uart_id_t)uart->cfg.uart_port);
        if (uart->rx_sema != NULL) {
            (void)rtos_deinit_semaphore(&uart->rx_sema);
            uart->rx_sema = NULL;
        }
    }
#endif

    uart->initialized = false;
    return BK_OK;
}

bool bk_at_uart_is_initialized(const bk_at_uart_t *uart)
{
    return uart != NULL && uart->initialized;
}

bk_err_t bk_at_uart_set_baud_rate(bk_at_uart_t *uart, uint32_t baud_rate)
{
    if (uart == NULL || baud_rate == 0) {
        return BK_ERR_INVALID_ARG;
    }

    if (uart->cfg.ops.set_baud_fn != NULL) {
        bk_err_t err = uart->cfg.ops.set_baud_fn(baud_rate, uart->cfg.ops.user_ctx);
        if (err == BK_OK) {
            uart->cfg.baud_rate = baud_rate;
        }
        return err;
    }

#ifdef BEKEN_PLATFORM
    if (uart->initialized) {
        uart_config_t ucfg = {
            .baud_rate = baud_rate,
            .data_bits = UART_DATA_8_BITS,
            .parity = UART_PARITY_NONE,
            .stop_bits = UART_STOP_BITS_1,
            .flow_ctrl = UART_FLOWCTRL_DISABLE,
            .src_clk = uart_src_clk_for_baud(baud_rate),
#if CONFIG_UART_RX_DMA
            .rx_dma_rewind_when_fifo_empty = 0,
            .rx_dma_en = UART_DMA_ENABLE,
#endif
        };
        bk_uart_disable_rx_interrupt((uart_id_t)uart->cfg.uart_port);
        bk_uart_deinit((uart_id_t)uart->cfg.uart_port);
        bk_err_t err = bk_uart_init((uart_id_t)uart->cfg.uart_port, &ucfg);
        if (err == BK_OK) {
            (void)bk_uart_register_rx_isr((uart_id_t)uart->cfg.uart_port, bk_at_uart_rx_isr_cb, uart);
            bk_uart_enable_rx_interrupt((uart_id_t)uart->cfg.uart_port);
            uart->cfg.baud_rate = baud_rate;
        }
        return err;
    }
    uart->cfg.baud_rate = baud_rate;
    return BK_OK;
#else
    uart->cfg.baud_rate = baud_rate;
    return BK_OK;
#endif
}

uint32_t bk_at_uart_get_baud_rate(const bk_at_uart_t *uart)
{
    return (uart != NULL) ? uart->cfg.baud_rate : 0;
}

bk_err_t bk_at_uart_feed_rx(bk_at_uart_t *uart, const uint8_t *data, size_t len)
{
    if (uart == NULL || (data == NULL && len > 0)) {
        return BK_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return BK_OK;
    }

    bk_port_mutex_lock(uart->rx_mutex, 0xFFFFFFFFU);
    size_t avail = (BK_MODEM_AT_RX_BUF_SIZE - 1) - uart->rx_len;
    size_t to_copy = len < avail ? len : avail;
    if (to_copy > 0) {
        memcpy(uart->rx_buf + uart->rx_len, data, to_copy);
        uart->rx_len += to_copy;
        uart->rx_buf[uart->rx_len] = '\0';
    }
    bk_port_mutex_unlock(uart->rx_mutex);

    while (parse_one_line(uart)) {
    }

    return (to_copy < len) ? BK_ERR_NO_MEM : BK_OK;
}

static void nic_acc_drop(bk_at_uart_t *uart, size_t count)
{
    if (count >= uart->nic_acc_len) {
        uart->nic_acc_len = 0U;
        return;
    }
    memmove(uart->nic_acc, uart->nic_acc + count, uart->nic_acc_len - count);
    uart->nic_acc_len -= count;
}

/* Drain every complete NIC frame. A valid short frame stays in nic_acc.
 * A bad header or an over-long length drops one byte and retries. */
static bk_err_t nic_drain(bk_at_uart_t *uart)
{
    for (;;) {
        if (uart->nic_acc_len < 4U) {
            return BK_OK;
        }
        uint8_t b0 = uart->nic_acc[0];
        uint8_t b1 = uart->nic_acc[1];
        uint8_t b2 = uart->nic_acc[2];
        uint8_t b3 = uart->nic_acc[3];
        size_t payload_len = (size_t)b0 | (((size_t)(b1 & 0x0FU)) << 8);
        uint8_t frame_type = (uint8_t)((b2 >> 2) & 0x03U);
        if (b3 != uart_nic_checksum(b0, b1, b2) || payload_len > 4095U) {
            nic_acc_drop(uart, 1U);
            continue;
        }
        size_t total = payload_len + 4U;
        if (uart->nic_acc_len < total) {
            return BK_OK;
        }
#ifdef BEKEN_PLATFORM
        if (uart->cfg.dtr_pin >= 0) {
            extern void bk_delay_us(uint32_t num);
            bk_gpio_set_output_high((gpio_id_t)uart->cfg.dtr_pin);
            bk_delay_us(50);
            bk_gpio_set_output_low((gpio_id_t)uart->cfg.dtr_pin);
        }
#endif
        bk_err_t err = BK_OK;
        if (frame_type == BK_UART_NIC_FRAME_AT && payload_len > 0U) {
            err = bk_at_uart_feed_rx(uart, uart->nic_acc + 4, payload_len);
        } else if (frame_type == BK_UART_NIC_FRAME_DATA && payload_len > 0U) {
            bk_uart_nic_rx_cb_t cb = NULL;
            void *cb_ctx = NULL;
            bk_port_mutex_lock(uart->nic_cb_mutex, 0xFFFFFFFFU);
            cb = uart->nic_rx_cb;
            cb_ctx = uart->nic_rx_ctx;
            bk_port_mutex_unlock(uart->nic_cb_mutex);
            if (cb != NULL) {
                cb(uart->nic_acc + 4, payload_len, cb_ctx);
            }
        }
        nic_acc_drop(uart, total);
        if (err != BK_OK) {
            return err;
        }
    }
}

static bk_err_t nic_append_and_drain(bk_at_uart_t *uart, const uint8_t *data, size_t len)
{
    size_t off = 0U;
    while (off < len) {
        bk_err_t err = nic_drain(uart);
        if (err != BK_OK) {
            return err;
        }
        if (uart->nic_acc_len == sizeof(uart->nic_acc)) {
            /* A legal frame fits. A full buffer still holding no frame is desynced. */
            nic_acc_drop(uart, 1U);
            continue;
        }
        size_t room = sizeof(uart->nic_acc) - uart->nic_acc_len;
        size_t take = len - off;
        if (take > room) {
            take = room;
        }
        memcpy(uart->nic_acc + uart->nic_acc_len, data + off, take);
        uart->nic_acc_len += take;
        off += take;
    }
    return nic_drain(uart);
}

bk_err_t bk_at_uart_poll_rx(bk_at_uart_t *uart, uint32_t timeout_ms)
{
    if (uart == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (!uart->initialized) {
        return BK_ERR_INVALID_STATE;
    }

    int n = platform_rx(uart, uart->nic_rx_tmp, sizeof(uart->nic_rx_tmp), timeout_ms);
    if (n > 0) {
        if (uart->cfg.uart_nic_mode) {
            return nic_append_and_drain(uart, uart->nic_rx_tmp, (size_t)n);
        }
        return bk_at_uart_feed_rx(uart, uart->nic_rx_tmp, (size_t)n);
    }
    return BK_OK;
}

static bk_err_t send_command_internal(bk_at_uart_t *uart,
                                      const char *command,
                                      uint32_t timeout_ms,
                                      bool add_crlf,
                                      const uint8_t *data,
                                      size_t data_len)
{
    if (uart == NULL || command == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (!uart->initialized) {
        uart->last_error.code = BK_AT_ERRC_NOT_INITIALIZED;
        return BK_ERR_INVALID_STATE;
    }

    bk_port_mutex_lock(uart->cmd_mutex, 0xFFFFFFFFU);

    uart->cmd_done = false;
    uart->cmd_error = false;
    uart->wait_for_response = true;
    uart->wait_for_prompt = (data != NULL && data_len > 0);
    bk_port_mutex_lock(uart->rx_mutex, 0xFFFFFFFFU);
    uart->last_response[0] = '\0';
    bk_port_mutex_unlock(uart->rx_mutex);
    memset(&uart->last_error, 0, sizeof(uart->last_error));

    size_t cmd_len = strlen(command);
    if (add_crlf && uart->cfg.uart_nic_mode) {
        uint8_t *full_cmd = (uint8_t *)bk_port_malloc(cmd_len + 1U, BK_MEM_CAP_DEFAULT, "at_cmd");
        if (full_cmd == NULL) {
            uart->wait_for_response = false;
            uart->wait_for_prompt = false;
            uart->last_error.code = BK_AT_ERRC_TRANSMIT_FAILED;
            bk_port_mutex_unlock(uart->cmd_mutex);
            return BK_ERR_NO_MEM;
        }
        memcpy(full_cmd, command, cmd_len);
        full_cmd[cmd_len] = '\r';
        int tx_ret = platform_tx(uart, full_cmd, cmd_len + 1U);
        bk_port_free(full_cmd);
        if (tx_ret < 0) {
            uart->wait_for_response = false;
            uart->wait_for_prompt = false;
            uart->last_error.code = BK_AT_ERRC_TRANSMIT_FAILED;
            bk_port_mutex_unlock(uart->cmd_mutex);
            return BK_ERR_IO;
        }
    } else {
        if (platform_tx(uart, (const uint8_t *)command, cmd_len) < 0) {
            uart->wait_for_response = false;
            uart->wait_for_prompt = false;
            uart->last_error.code = BK_AT_ERRC_TRANSMIT_FAILED;
            bk_port_mutex_unlock(uart->cmd_mutex);
            return BK_ERR_IO;
        }
        if (add_crlf) {
            static const uint8_t crlf[2] = {'\r', '\n'};
            if (platform_tx(uart, crlf, 2) < 0) {
                uart->wait_for_response = false;
                uart->wait_for_prompt = false;
                uart->last_error.code = BK_AT_ERRC_TRANSMIT_FAILED;
                bk_port_mutex_unlock(uart->cmd_mutex);
                return BK_ERR_IO;
            }
        }
    }

    uint64_t deadline = bk_port_get_time_ms() + timeout_ms;
    while (!uart->cmd_done && !uart->cmd_error) {
        if (!uart->rx_thread_running) {
            bk_err_t rx_err = bk_at_uart_poll_rx(uart, 5);
            if (rx_err == BK_ERR_NO_MEM) {
                uart->wait_for_response = false;
                uart->wait_for_prompt = false;
                bk_port_mutex_unlock(uart->cmd_mutex);
                return BK_ERR_NO_MEM;
            }
        }
        if (uart->cmd_done || uart->cmd_error) {
            break;
        }
        if (bk_port_get_time_ms() >= deadline) {
            uart->wait_for_response = false;
            uart->wait_for_prompt = false;
            uart->last_error.code = BK_AT_ERRC_TIMEOUT;
            bk_port_mutex_unlock(uart->cmd_mutex);
            return BK_ERR_TIMEOUT;
        }
        bk_port_sleep_ms(uart->rx_thread_running ? 2 : 1);
    }

    if (uart->cmd_error) {
        uart->wait_for_response = false;
        uart->wait_for_prompt = false;
        bk_port_mutex_unlock(uart->cmd_mutex);
        return BK_ERR_IO;
    }

    if (data != NULL && data_len > 0) {
        uart->cmd_done = false;
        uart->wait_for_prompt = false;
        if (platform_tx(uart, data, data_len) < 0) {
            uart->wait_for_response = false;
            uart->last_error.code = BK_AT_ERRC_TRANSMIT_FAILED;
            bk_port_mutex_unlock(uart->cmd_mutex);
            return BK_ERR_IO;
        }

        deadline = bk_port_get_time_ms() + timeout_ms;
        while (!uart->cmd_done && !uart->cmd_error) {
            if (!uart->rx_thread_running) {
                bk_err_t rx_err = bk_at_uart_poll_rx(uart, 5);
                if (rx_err == BK_ERR_NO_MEM) {
                    uart->wait_for_response = false;
                    uart->wait_for_prompt = false;
                    bk_port_mutex_unlock(uart->cmd_mutex);
                    return BK_ERR_NO_MEM;
                }
            }
            if (uart->cmd_done || uart->cmd_error) {
                break;
            }
            if (bk_port_get_time_ms() >= deadline) {
                uart->wait_for_response = false;
                uart->last_error.code = BK_AT_ERRC_TIMEOUT;
                bk_port_mutex_unlock(uart->cmd_mutex);
                return BK_ERR_TIMEOUT;
            }
            bk_port_sleep_ms(uart->rx_thread_running ? 2 : 1);
        }

        if (uart->cmd_error) {
            uart->wait_for_response = false;
            bk_port_mutex_unlock(uart->cmd_mutex);
            return BK_ERR_IO;
        }
    }

    uart->wait_for_response = false;
    uart->wait_for_prompt = false;
    bk_port_mutex_unlock(uart->cmd_mutex);
    return BK_OK;
}

bk_err_t bk_at_uart_send_command(bk_at_uart_t *uart,
                                 const char *command,
                                 uint32_t timeout_ms,
                                 bool add_crlf)
{
    return send_command_internal(uart, command, timeout_ms, add_crlf, NULL, 0);
}

bk_err_t bk_at_uart_send_command_with_data(bk_at_uart_t *uart,
                                           const char *command,
                                           uint32_t timeout_ms,
                                           bool add_crlf,
                                           const uint8_t *data,
                                           size_t data_len)
{
    return send_command_internal(uart, command, timeout_ms, add_crlf, data, data_len);
}

size_t bk_at_uart_get_response(const bk_at_uart_t *uart, char *out_buf, size_t out_size)
{
    if (uart == NULL || out_buf == NULL || out_size == 0) {
        return 0;
    }
    size_t len = strlen(uart->last_response);
    if (len >= out_size) {
        len = out_size - 1;
    }
    memcpy(out_buf, uart->last_response, len);
    out_buf[len] = '\0';
    return len;
}

bk_at_error_t bk_at_uart_get_last_error(const bk_at_uart_t *uart)
{
    if (uart == NULL) {
        bk_at_error_t err = {BK_AT_ERRC_INVALID_ARG, 0, BK_ERR_INVALID_ARG};
        return err;
    }
    return uart->last_error;
}

int bk_at_uart_register_urc(bk_at_uart_t *uart, bk_at_urc_cb_t cb, void *user_ctx)
{
    if (uart == NULL || cb == NULL) {
        return -1;
    }
    bk_port_mutex_lock(uart->urc_mutex, 0xFFFFFFFFU);
    int handle = -1;
    for (int i = 0; i < BK_MODEM_AT_MAX_URC_CBS; i++) {
        if (!uart->urc_slots[i].active) {
            uart->urc_slots[i].active = true;
            uart->urc_slots[i].cb = cb;
            uart->urc_slots[i].user_ctx = user_ctx;
            handle = i;
            break;
        }
    }
    bk_port_mutex_unlock(uart->urc_mutex);
    return handle;
}

void bk_at_uart_unregister_urc(bk_at_uart_t *uart, int handle)
{
    if (uart == NULL || handle < 0 || handle >= BK_MODEM_AT_MAX_URC_CBS) {
        return;
    }
    bk_port_mutex_lock(uart->urc_mutex, 0xFFFFFFFFU);
    uart->urc_slots[handle].active = false;
    uart->urc_slots[handle].cb = NULL;
    uart->urc_slots[handle].user_ctx = NULL;
    bk_port_mutex_unlock(uart->urc_mutex);
}

bk_err_t bk_at_uart_set_nic_rx_cb(bk_at_uart_t *uart,
                                  bk_uart_nic_rx_cb_t cb,
                                  void *user_ctx)
{
    if (uart == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    bk_port_mutex_lock(uart->nic_cb_mutex, 0xFFFFFFFFU);
    uart->nic_rx_cb = cb;
    uart->nic_rx_ctx = user_ctx;
    bk_port_mutex_unlock(uart->nic_cb_mutex);
    return BK_OK;
}

bk_err_t bk_at_uart_send_nic_data(bk_at_uart_t *uart,
                                  const uint8_t *data,
                                  size_t len)
{
    if (uart == NULL || data == NULL || len == 0U || len > BK_UART_NIC_MAX_PAYLOAD) {
        return BK_ERR_INVALID_ARG;
    }
    if (!uart->initialized || !uart->cfg.uart_nic_mode) {
        return BK_ERR_INVALID_STATE;
    }
    int ret = platform_tx_frame(uart, data, len, BK_UART_NIC_FRAME_DATA);
    return (ret == (int)len) ? BK_OK : BK_ERR_IO;
}

static void uart_rx_thread_fn(void *arg)
{
    bk_at_uart_t *uart = (bk_at_uart_t *)arg;
    while (!uart->rx_thread_stop) {
        (void)bk_at_uart_poll_rx(uart, 50);
    }
}

bk_err_t bk_at_uart_start_rx_thread(bk_at_uart_t *uart)
{
    if (uart == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (!uart->initialized) {
        return BK_ERR_INVALID_STATE;
    }
    if (uart->rx_thread_running) {
        return BK_OK;
    }
    uart->rx_thread_stop = false;
    uart->rx_thread_running = true;
    bk_err_t err = bk_port_thread_create("uart_nic_rx", 4096, uart_rx_thread_fn, uart, &uart->rx_thread);
    if (err != BK_OK) {
        uart->rx_thread_running = false;
        uart->rx_thread = NULL;
        return err;
    }
    return BK_OK;
}

bk_err_t bk_at_uart_stop_rx_thread(bk_at_uart_t *uart)
{
    if (uart == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (!uart->rx_thread_running) {
        return BK_OK;
    }
    uart->rx_thread_stop = true;
#ifdef BEKEN_PLATFORM
    if (uart->rx_sema != NULL) {
        (void)rtos_set_semaphore(&uart->rx_sema);
    }
#endif
    if (uart->rx_thread != NULL) {
        (void)bk_port_thread_join(uart->rx_thread);
        uart->rx_thread = NULL;
    }
    uart->rx_thread_running = false;
    return BK_OK;
}

bool bk_at_uart_is_rx_thread_running(const bk_at_uart_t *uart)
{
    return uart != NULL && uart->rx_thread_running;
}

void bk_at_uart_set_dtr(bk_at_uart_t *uart, bool high)
{
    if (uart == NULL) {
        return;
    }
    uart->dtr_state = high;
    if (uart->cfg.ops.set_dtr_fn != NULL) {
        uart->cfg.ops.set_dtr_fn(high, uart->cfg.ops.user_ctx);
        return;
    }
#ifdef BEKEN_PLATFORM
    if (uart->cfg.dtr_pin >= 0) {
        if (high) {
            bk_gpio_set_output_high((gpio_id_t)uart->cfg.dtr_pin);
        } else {
            bk_gpio_set_output_low((gpio_id_t)uart->cfg.dtr_pin);
        }
    }
#endif
}

bool bk_at_uart_get_dtr(const bk_at_uart_t *uart)
{
    return uart != NULL && uart->dtr_state;
}

void bk_at_uart_set_power(bk_at_uart_t *uart, bool on)
{
    if (uart == NULL) {
        return;
    }
    if (uart->cfg.ops.set_power_fn != NULL) {
        uart->cfg.ops.set_power_fn(on, uart->cfg.ops.user_ctx);
        return;
    }
#ifdef BEKEN_PLATFORM
    if (uart->cfg.power_pin >= 0) {
        if (on) {
            bk_gpio_set_output_high((gpio_id_t)uart->cfg.power_pin);
        } else {
            bk_gpio_set_output_low((gpio_id_t)uart->cfg.power_pin);
        }
    }
#endif
}

void bk_at_uart_set_debug(bk_at_uart_t *uart, bool enable)
{
    if (uart != NULL) {
        uart->cfg.debug = enable;
    }
}

size_t bk_at_uart_encode_hex(const uint8_t *src, size_t src_len, char *dst, size_t dst_size)
{
    static const char hex[] = "0123456789ABCDEF";
    if (src == NULL || dst == NULL || dst_size == 0) {
        return 0;
    }
    size_t max_bytes = (dst_size - 1) / 2;
    size_t n = src_len < max_bytes ? src_len : max_bytes;
    for (size_t i = 0; i < n; i++) {
        dst[i * 2] = hex[(src[i] >> 4) & 0x0F];
        dst[i * 2 + 1] = hex[src[i] & 0x0F];
    }
    dst[n * 2] = '\0';
    return n * 2;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

size_t bk_at_uart_decode_hex(const char *src, size_t src_len, uint8_t *dst, size_t dst_size)
{
    if (src == NULL || dst == NULL || dst_size == 0) {
        return 0;
    }
    size_t out_len = 0;
    for (size_t i = 0; i + 1 < src_len && out_len < dst_size; i += 2) {
        int hi = hex_nibble(src[i]);
        int lo = hex_nibble(src[i + 1]);
        if (hi < 0 || lo < 0) {
            break;
        }
        dst[out_len++] = (uint8_t)((hi << 4) | lo);
    }
    return out_len;
}
