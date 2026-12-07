/*
 * SPDX-License-Identifier: Apache-2.0
 */
#include "bk_at_modem.h"
#include "bk_at_uart.h"

#include "../../../tests/host_check.h"
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    bk_at_uart_t *uart;
    char cgmr_resp[64];
    int csq_val;
    int cereg_stat;
    bool sim_missing;
    bool expect_data_payload;
    char last_tx[256];
    uint32_t baud_rate;
    bool dtr_high;
    int urc_ind_count;
    int urc_ind_status;
    bool net_cb_called;
    bool net_cb_ready;
} mock_modem_ctx_t;

static void feed_str(bk_at_uart_t *uart, const char *s)
{
    bk_err_t err = bk_at_uart_feed_rx(uart, (const uint8_t *)s, strlen(s));
    CHECK(err == BK_OK);
}

static int mock_tx_fn(const uint8_t *data, size_t len, void *user_ctx)
{
    mock_modem_ctx_t *ctx = (mock_modem_ctx_t *)user_ctx;
    size_t copy = len < sizeof(ctx->last_tx) - 1 ? len : sizeof(ctx->last_tx) - 1;
    memcpy(ctx->last_tx, data, copy);
    ctx->last_tx[copy] = '\0';

    if (ctx->expect_data_payload && strcmp(ctx->last_tx, "HELLO_PAYLOAD") == 0) {
        ctx->expect_data_payload = false;
        feed_str(ctx->uart, "\r\nOK\r\n");
        return (int)len;
    }

    if (strcmp(ctx->last_tx, "AT") == 0 || strcmp(ctx->last_tx, "ATE0") == 0) {
        feed_str(ctx->uart, "OK\r\n");
    } else if (strcmp(ctx->last_tx, "AT+CGMR") == 0) {
        char buf[128];
        snprintf(buf, sizeof(buf), "%s\r\nOK\r\n", ctx->cgmr_resp);
        feed_str(ctx->uart, buf);
    } else if (strcmp(ctx->last_tx, "AT+QURCCFG=\"urcport\",\"uart1\"") == 0) {
        feed_str(ctx->uart, "OK\r\n");
    } else if (strcmp(ctx->last_tx, "AT+CPIN?") == 0) {
        if (ctx->sim_missing) {
            feed_str(ctx->uart, "+CME ERROR: 10\r\n");
        } else {
            feed_str(ctx->uart, "+CPIN: READY\r\nOK\r\n");
        }
    } else if (strcmp(ctx->last_tx, "AT+CEREG=2") == 0) {
        feed_str(ctx->uart, "OK\r\n");
    } else if (strcmp(ctx->last_tx, "AT+CEREG?") == 0) {
        char buf[128];
        snprintf(buf, sizeof(buf), "+CEREG: 2,%d,\"1A2B\",\"003C4D5E\",7\r\nOK\r\n", ctx->cereg_stat);
        feed_str(ctx->uart, buf);
    } else if (strcmp(ctx->last_tx, "AT+CSQ") == 0) {
        char buf[64];
        snprintf(buf, sizeof(buf), "+CSQ: %d,99\r\nOK\r\n", ctx->csq_val);
        feed_str(ctx->uart, buf);
    } else if (strcmp(ctx->last_tx, "AT+CGSN=1") == 0) {
        feed_str(ctx->uart, "+CGSN: \"860123456789012\"\r\nOK\r\n");
    } else if (strcmp(ctx->last_tx, "AT+MCCID") == 0) {
        feed_str(ctx->uart, "+MCCID: \"89860412345678901234\"\r\nOK\r\n");
    } else if (strcmp(ctx->last_tx, "AT+ECICCID") == 0) {
        feed_str(ctx->uart, "+ECICCID: \"89860499998888777766\"\r\nOK\r\n");
    } else if (strcmp(ctx->last_tx, "AT+COPS?") == 0) {
        feed_str(ctx->uart, "+COPS: 0,0,\"CHINA MOBILE\",7\r\nOK\r\n");
    } else if (strcmp(ctx->last_tx, "AT+MIPCALL?") == 0) {
        feed_str(ctx->uart, "+MIPCALL: 1,1,\"10.8.0.2\"\r\nOK\r\n");
    } else if (strcmp(ctx->last_tx, "AT+QISEND=0,13") == 0) {
        ctx->expect_data_payload = true;
        feed_str(ctx->uart, ">");
    } else if (strcmp(ctx->last_tx, "AT+BADCMD") == 0) {
        feed_str(ctx->uart, "ERROR\r\n");
    } else if (strncmp(ctx->last_tx, "AT+CFUN=", 8) == 0 ||
               strncmp(ctx->last_tx, "AT+MLPMCFG=", 11) == 0 ||
               strncmp(ctx->last_tx, "AT+QSCLK", 8) == 0) {
        feed_str(ctx->uart, "OK\r\n");
    }

    return (int)len;
}

static bk_err_t mock_set_baud(uint32_t baud_rate, void *user_ctx)
{
    mock_modem_ctx_t *ctx = (mock_modem_ctx_t *)user_ctx;
    ctx->baud_rate = baud_rate;
    return BK_OK;
}

static void mock_set_dtr(bool high, void *user_ctx)
{
    mock_modem_ctx_t *ctx = (mock_modem_ctx_t *)user_ctx;
    ctx->dtr_high = high;
}

static void on_net_state(bool ready, void *user_ctx)
{
    mock_modem_ctx_t *ctx = (mock_modem_ctx_t *)user_ctx;
    ctx->net_cb_called = true;
    ctx->net_cb_ready = ready;
}

static void on_test_urc(const char *command,
                        const bk_at_arg_t *args,
                        size_t arg_count,
                        void *user_ctx)
{
    mock_modem_ctx_t *ctx = (mock_modem_ctx_t *)user_ctx;
    if (strcmp(command, "MHTTPURC") == 0 && arg_count >= 3) {
        ctx->urc_ind_count++;
        ctx->urc_ind_status = (int)args[2].int_value;
    }
}

static bk_at_uart_t *create_mock_uart(mock_modem_ctx_t *ctx)
{
    bk_at_uart_config_t cfg = {
        .uart_port = BK_MODEM_UART_DEFAULT_PORT,
        .baud_rate = BK_MODEM_UART_DEFAULT_BAUD,
        .tx_pin = 43,
        .rx_pin = 42,
        .dtr_pin = 41,
        .ri_pin = 40,
        .power_pin = 21,
        .debug = false,
        .ops = {
            .tx_fn = mock_tx_fn,
            .set_baud_fn = mock_set_baud,
            .set_dtr_fn = mock_set_dtr,
            .user_ctx = ctx,
        },
    };
    bk_at_uart_t *uart = bk_at_uart_create(&cfg);
    CHECK(uart != NULL);
    ctx->uart = uart;
    CHECK(bk_at_uart_init(uart) == BK_OK);
    return uart;
}

static void test_handshake_and_models(void)
{
    mock_modem_ctx_t ctx = {0};
    snprintf(ctx.cgmr_resp, sizeof(ctx.cgmr_resp), "ML307R-DL-01");
    bk_at_uart_t *uart = create_mock_uart(&ctx);
    bk_at_modem_t *modem = bk_at_modem_create(uart);
    CHECK(modem != NULL);

    bk_modem_model_t model = BK_MODEM_MODEL_UNKNOWN;
    CHECK(bk_at_modem_detect(modem, 1000, &model) == BK_OK);
    CHECK(model == BK_MODEM_MODEL_ML307);
    CHECK(bk_at_modem_get_state(modem) == BK_MODEM_STATE_HANDSHAKE);

    char iccid[32] = {0};
    CHECK(bk_at_modem_get_iccid(modem, iccid, sizeof(iccid)) == BK_OK);
    CHECK(strcmp(iccid, "89860412345678901234") == 0);

    bk_at_modem_destroy(modem);
    bk_at_uart_destroy(uart);

    /* Test NT26K (Robot V2) detection */
    memset(&ctx, 0, sizeof(ctx));
    snprintf(ctx.cgmr_resp, sizeof(ctx.cgmr_resp), "NT26KCNB01");
    uart = create_mock_uart(&ctx);
    modem = bk_at_modem_create(uart);
    CHECK(bk_at_modem_detect(modem, 1000, &model) == BK_OK);
    CHECK(model == BK_MODEM_MODEL_NT26K);
    CHECK(bk_at_modem_get_iccid(modem, iccid, sizeof(iccid)) == BK_OK);
    CHECK(strcmp(iccid, "89860499998888777766") == 0);

    CHECK(bk_at_uart_set_baud_rate(uart, BK_MODEM_UART_NIC_BAUD_5M2) == BK_OK);
    CHECK(ctx.baud_rate == BK_MODEM_UART_NIC_BAUD_5M2);

    bk_at_modem_destroy(modem);
    bk_at_uart_destroy(uart);

    /* Test Air780 detection */
    memset(&ctx, 0, sizeof(ctx));
    snprintf(ctx.cgmr_resp, sizeof(ctx.cgmr_resp), "Air780E_V1.0");
    uart = create_mock_uart(&ctx);
    modem = bk_at_modem_create(uart);
    CHECK(bk_at_modem_detect(modem, 1000, &model) == BK_OK);
    CHECK(model == BK_MODEM_MODEL_AIR780);
    bk_at_modem_destroy(modem);
    bk_at_uart_destroy(uart);
}

static void test_csq_cereg_and_network_ready(void)
{
    mock_modem_ctx_t ctx = {0};
    snprintf(ctx.cgmr_resp, sizeof(ctx.cgmr_resp), "EC800MCNLE");
    ctx.csq_val = 24;
    ctx.cereg_stat = 1;

    bk_at_uart_t *uart = create_mock_uart(&ctx);
    bk_at_modem_t *modem = bk_at_modem_create(uart);
    bk_at_modem_on_network_state_changed(modem, on_net_state, &ctx);

    bk_modem_model_t model = BK_MODEM_MODEL_UNKNOWN;
    CHECK(bk_at_modem_detect(modem, 1000, &model) == BK_OK);
    CHECK(model == BK_MODEM_MODEL_EC800);

    CHECK(bk_at_modem_wait_network_ready(modem, 1000) == BK_MODEM_NET_READY);
    CHECK(bk_at_modem_is_network_ready(modem));
    CHECK(bk_at_modem_get_state(modem) == BK_MODEM_STATE_READY);
    CHECK(ctx.net_cb_called && ctx.net_cb_ready);

    int csq = -1;
    CHECK(bk_at_modem_get_csq(modem, &csq) == BK_OK);
    CHECK(csq == 24);

    bk_modem_cereg_state_t cereg = {0};
    CHECK(bk_at_modem_get_cereg(modem, &cereg) == BK_OK);
    CHECK(cereg.stat == 1);
    CHECK(strcmp(cereg.tac, "1A2B") == 0);
    CHECK(strcmp(cereg.ci, "003C4D5E") == 0);
    CHECK(cereg.act == 7);

    char imei[32] = {0};
    CHECK(bk_at_modem_get_imei(modem, imei, sizeof(imei)) == BK_OK);
    CHECK(strcmp(imei, "860123456789012") == 0);

    char carrier[64] = {0};
    CHECK(bk_at_modem_get_carrier(modem, carrier, sizeof(carrier)) == BK_OK);
    CHECK(strcmp(carrier, "CHINA MOBILE") == 0);

    CHECK(bk_at_modem_set_flight_mode(modem, true) == BK_OK);
    CHECK(ctx.dtr_high == true);
    CHECK(!bk_at_modem_is_network_ready(modem));

    bk_at_modem_destroy(modem);
    bk_at_uart_destroy(uart);
}

static void test_urc_and_error_parsing(void)
{
    mock_modem_ctx_t ctx = {0};
    snprintf(ctx.cgmr_resp, sizeof(ctx.cgmr_resp), "ML307R");
    ctx.sim_missing = true;

    bk_at_uart_t *uart = create_mock_uart(&ctx);
    int urc_h = bk_at_uart_register_urc(uart, on_test_urc, &ctx);
    CHECK(urc_h >= 0);

    bk_at_modem_t *modem = bk_at_modem_create(uart);
    CHECK(bk_at_modem_detect(modem, 1000, NULL) == BK_OK);

    /* +CME ERROR: 10 -> Insert PIN */
    CHECK(bk_at_modem_wait_network_ready(modem, 500) == BK_MODEM_NET_ERR_INSERT_PIN);
    CHECK(!bk_at_modem_is_pin_ready(modem));

    /* Generic ERROR command must also clear stale last_response from prior AT+CGMR */
    CHECK(bk_at_uart_send_command(uart, "AT+BADCMD", 500, true) != BK_OK);
    CHECK(bk_at_uart_get_last_error(uart).code == BK_AT_ERRC_COMMAND_ERROR);
    char stale_resp[64] = {0};
    CHECK(bk_at_uart_get_response(uart, stale_resp, sizeof(stale_resp)) == 0U);

    /* '>' prompt data send */
    const char payload[] = "HELLO_PAYLOAD";
    CHECK(bk_at_uart_send_command_with_data(uart, "AT+QISEND=0,13", 500, true,
                                             (const uint8_t *)payload, strlen(payload)) == BK_OK);

    /* 0xE0 wakeup byte ignored + +MHTTPURC without CRLF */
    const uint8_t wakeup_and_urc[] = "\xE0\r\n+MHTTPURC: \"ind\",0,200,128";
    CHECK(bk_at_uart_feed_rx(uart, wakeup_and_urc, sizeof(wakeup_and_urc) - 1) == BK_OK);
    CHECK(ctx.urc_ind_count == 1);
    CHECK(ctx.urc_ind_status == 200);

    /* +MATREADY drops network_ready */
    feed_str(uart, "+MIPCALL: 1,1,\"10.0.0.5\"\r\n");
    CHECK(bk_at_modem_is_network_ready(modem));
    feed_str(uart, "+MATREADY\r\n");
    CHECK(!bk_at_modem_is_network_ready(modem));

    bk_at_uart_unregister_urc(uart, urc_h);
    bk_at_modem_destroy(modem);
    bk_at_uart_destroy(uart);
}

static uint8_t nic_csum(uint8_t b0, uint8_t b1, uint8_t b2)
{
    uint32_t sum = (uint32_t)b0 + (uint32_t)b1 + (uint32_t)b2;
    return (uint8_t)(((sum >> 8) ^ sum ^ 0x3U) & 0xFFU);
}

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t off;
    size_t max_chunk;
} scripted_rx_t;

static int scripted_rx(uint8_t *buf, size_t max_len, uint32_t timeout_ms, void *user_ctx)
{
    scripted_rx_t *rx = (scripted_rx_t *)user_ctx;
    size_t n;
    (void)timeout_ms;
    if (rx->off >= rx->len || max_len == 0U) {
        return 0;
    }
    n = rx->len - rx->off;
    if (n > max_len) {
        n = max_len;
    }
    if (rx->max_chunk > 0U && n > rx->max_chunk) {
        n = rx->max_chunk;
    }
    memcpy(buf, rx->data + rx->off, n);
    rx->off += n;
    return (int)n;
}

static bk_at_uart_t *create_scripted_uart(scripted_rx_t *rx, bool nic_mode)
{
    bk_at_uart_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.baud_rate = 115200;
    cfg.uart_nic_mode = nic_mode;
    cfg.ops.rx_fn = scripted_rx;
    cfg.ops.user_ctx = rx;
    bk_at_uart_t *uart = bk_at_uart_create(&cfg);
    CHECK(uart != NULL);
    CHECK(bk_at_uart_init(uart) == BK_OK);
    return uart;
}

static size_t read_response(bk_at_uart_t *uart, char *buf, size_t cap)
{
    memset(buf, 0, cap);
    return bk_at_uart_get_response(uart, buf, cap);
}

/* N4: a query URC is delivered without the leading '+', and an already-enabled
 * NAT must not be configured again or reset. */
typedef struct {
    bk_at_uart_t *uart;
    char tx_log[512];
    size_t tx_len;
} ecnet_mock_t;

static int ecnet_tx(const uint8_t *data, size_t len, void *user_ctx)
{
    ecnet_mock_t *ctx = (ecnet_mock_t *)user_ctx;
    char cmd[160];
    size_t copy = len < sizeof(cmd) - 1U ? len : sizeof(cmd) - 1U;
    memcpy(cmd, data, copy);
    cmd[copy] = '\0';
    if (ctx->tx_len + copy + 1U < sizeof(ctx->tx_log)) {
        memcpy(ctx->tx_log + ctx->tx_len, cmd, copy);
        ctx->tx_len += copy;
        ctx->tx_log[ctx->tx_len++] = '\n';
        ctx->tx_log[ctx->tx_len] = '\0';
    }
    if (strcmp(cmd, "AT+ECNETCFG?") == 0) {
        feed_str(ctx->uart, "+ECNETCFG: \"nat\",1,\"192.168.10.2\"\r\nOK\r\n");
    } else if (strcmp(cmd, "\r\n") != 0) {
        feed_str(ctx->uart, "OK\r\n");
    }
    return (int)len;
}

static void test_ecnetcfg_query_does_not_reboot(void)
{
    ecnet_mock_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    bk_at_uart_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.baud_rate = 115200;
    cfg.ops.tx_fn = ecnet_tx;
    cfg.ops.user_ctx = &ctx;
    ctx.uart = bk_at_uart_create(&cfg);
    CHECK(ctx.uart != NULL);
    CHECK(bk_at_uart_init(ctx.uart) == BK_OK);

    bk_at_modem_t *modem = bk_at_modem_create(ctx.uart);
    CHECK(modem != NULL);
    bool rebooted = true;
    CHECK(bk_at_modem_ensure_uart_nic_nat(modem, "192.168.10.2", &rebooted) == BK_OK);
    CHECK(rebooted == false);
    CHECK(strstr(ctx.tx_log, "AT+ECRST") == NULL);
    CHECK(strstr(ctx.tx_log, "AT+ECPCFG") == NULL);
    CHECK(strstr(ctx.tx_log, "AT+ECNETCFG?") != NULL);

    bk_at_modem_destroy(modem);
    bk_at_uart_destroy(ctx.uart);
}

/* N5: a checksum-valid frame shorter than its declared payload stays out of the AT buffer. */
static void test_short_nic_frame_is_not_at_text(void)
{
    uint8_t partial[11];
    memset(partial, 0, sizeof(partial));
    partial[0] = 200;
    partial[1] = 0x10;
    partial[2] = 4;
    partial[3] = nic_csum(partial[0], partial[1], partial[2]);
    memcpy(partial + 4, "HELLO\r\n", 7);

    scripted_rx_t rx = {.data = partial, .len = sizeof(partial), .off = 0, .max_chunk = 0};
    bk_at_uart_t *uart = create_scripted_uart(&rx, true);
    CHECK(bk_at_uart_poll_rx(uart, 10) == BK_OK);
    char resp[64];
    size_t n = read_response(uart, resp, sizeof(resp));
    CHECK(n == 0U);
    CHECK(resp[0] != (char)200);
    bk_at_uart_destroy(uart);
}

/* N5: a 7-byte HELLO frame split across two reads yields only the payload. */
static void test_split_hello_frame(void)
{
    uint8_t frame[11];
    const char *payload = "HELLO\r\n";
    frame[0] = 7;
    frame[1] = 0;
    frame[2] = 4;
    frame[3] = nic_csum(frame[0], frame[1], frame[2]);
    memcpy(frame + 4, payload, 7);

    scripted_rx_t rx = {.data = frame, .len = sizeof(frame), .off = 0, .max_chunk = 4};
    bk_at_uart_t *uart = create_scripted_uart(&rx, true);
    CHECK(bk_at_uart_poll_rx(uart, 10) == BK_OK);
    char resp[64];
    CHECK(read_response(uart, resp, sizeof(resp)) == 0U);

    rx.max_chunk = sizeof(frame);
    CHECK(bk_at_uart_poll_rx(uart, 10) == BK_OK);
    CHECK(read_response(uart, resp, sizeof(resp)) == 5U);
    CHECK(strcmp(resp, "HELLO") == 0);
    bk_at_uart_destroy(uart);
}

/* N5: a NUL length byte must not swallow the payload. WORLD appears once the
 * declared 50-byte payload (X\\r\\nWORLD\\r\\n plus padding) is complete. */
static void test_nul_header_completes_as_payload(void)
{
    uint8_t seq[4U + 50U];
    memset(seq, 0x5A, sizeof(seq));
    seq[0] = 50;
    seq[1] = 0;
    seq[2] = 4;
    seq[3] = nic_csum(seq[0], seq[1], seq[2]);
    memcpy(seq + 4, "X\r\nWORLD\r\n", 10);

    scripted_rx_t rx = {.data = seq, .len = 14, .off = 0, .max_chunk = 0};
    bk_at_uart_t *uart = create_scripted_uart(&rx, true);
    CHECK(bk_at_uart_poll_rx(uart, 10) == BK_OK);
    char resp[64];
    CHECK(read_response(uart, resp, sizeof(resp)) == 0U);

    rx.data = seq;
    rx.len = sizeof(seq);
    rx.off = 14;
    rx.max_chunk = 0;
    CHECK(bk_at_uart_poll_rx(uart, 10) == BK_OK);
    CHECK(read_response(uart, resp, sizeof(resp)) == 5U);
    CHECK(strcmp(resp, "WORLD") == 0);
    bk_at_uart_destroy(uart);
}

/* N5: a byte that breaks the checksum is skipped and the following frame is kept. */
static void test_nic_bad_byte_resyncs(void)
{
    uint8_t frame[11];
    frame[0] = 7;
    frame[1] = 0;
    frame[2] = 4;
    frame[3] = nic_csum(frame[0], frame[1], frame[2]);
    memcpy(frame + 4, "HELLO\r\n", 7);

    uint8_t buf[12];
    uint8_t garbage = 0x00;
    while (nic_csum(garbage, frame[0], frame[1]) == frame[2]) {
        garbage++;
    }
    buf[0] = garbage;
    CHECK(nic_csum(buf[0], frame[0], frame[1]) != frame[2]);
    memcpy(buf + 1, frame, sizeof(frame));

    scripted_rx_t rx = {.data = buf, .len = sizeof(buf), .off = 0, .max_chunk = 0};
    bk_at_uart_t *uart = create_scripted_uart(&rx, true);
    CHECK(bk_at_uart_poll_rx(uart, 10) == BK_OK);
    char resp[64];
    CHECK(read_response(uart, resp, sizeof(resp)) == 5U);
    CHECK(strcmp(resp, "HELLO") == 0);
    bk_at_uart_destroy(uart);
}

typedef struct {
    bk_at_uart_t *uart;
    size_t sent;
} flood_rx_t;

static int flood_tx(const uint8_t *data, size_t len, void *user_ctx)
{
    (void)data;
    (void)user_ctx;
    return (int)len;
}

static int flood_rx(uint8_t *buf, size_t max_len, uint32_t timeout_ms, void *user_ctx)
{
    flood_rx_t *ctx = (flood_rx_t *)user_ctx;
    (void)timeout_ms;
    if (max_len == 0U) {
        return 0;
    }
    memset(buf, 'A', max_len);
    ctx->sent += max_len;
    return (int)max_len;
}

/* N5: a full AT buffer is BK_ERR_NO_MEM, and the command mutex is not left locked. */
static void test_poll_rx_no_mem_reaches_send_command(void)
{
    flood_rx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    bk_at_uart_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.baud_rate = 115200;
    cfg.uart_nic_mode = false;
    cfg.ops.tx_fn = flood_tx;
    cfg.ops.rx_fn = flood_rx;
    cfg.ops.user_ctx = &ctx;
    ctx.uart = bk_at_uart_create(&cfg);
    CHECK(ctx.uart != NULL);
    CHECK(bk_at_uart_init(ctx.uart) == BK_OK);

    bk_err_t err = bk_at_uart_send_command(ctx.uart, "AT", 80, true);
    CHECK(err == BK_ERR_NO_MEM);

    err = bk_at_uart_send_command(ctx.uart, "AT", 80, true);
    CHECK(err == BK_ERR_NO_MEM);
    bk_at_uart_destroy(ctx.uart);
}

typedef struct {
    uint8_t last_nic_rx[64];
    size_t last_nic_rx_len;
    int nic_rx_count;
} nic_cb_capture_t;

static void nic_capture_cb(const uint8_t *data, size_t len, void *user_ctx)
{
    nic_cb_capture_t *cap = (nic_cb_capture_t *)user_ctx;
    size_t copy = len < sizeof(cap->last_nic_rx) ? len : sizeof(cap->last_nic_rx);
    memcpy(cap->last_nic_rx, data, copy);
    cap->last_nic_rx_len = len;
    cap->nic_rx_count++;
}

static size_t build_nic_frame(uint8_t *out, uint8_t frame_type, uint8_t seq,
                              const uint8_t *payload, size_t payload_len)
{
    out[0] = (uint8_t)(payload_len & 0xFFU);
    out[1] = (uint8_t)(((payload_len >> 8) & 0x0FU) | ((seq & 0x0FU) << 4));
    out[2] = (uint8_t)((frame_type & 0x03U) << 2);
    out[3] = nic_csum(out[0], out[1], out[2]);
    memcpy(out + 4, payload, payload_len);
    return payload_len + 4U;
}

/* Verify AT_CMD_MODE (type=1) and NIC_DATA_MODE (type=0) demux cleanly in one stream. */
static void test_nic_mixed_at_and_data_demux(void)
{
    static const uint8_t k_eth[18] = {
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0x02, 0x42, 0x4B, 0x34, 0x47, 0x01,
        0x08, 0x06, 0xAA, 0xBB, 0xCC, 0xDD
    };
    uint8_t stream[128];
    size_t pos = 0U;
    pos += build_nic_frame(stream + pos, BK_UART_NIC_FRAME_DATA, 1, k_eth, sizeof(k_eth));
    pos += build_nic_frame(stream + pos, BK_UART_NIC_FRAME_AT, 2, (const uint8_t *)"PING\r\n", 6);
    pos += build_nic_frame(stream + pos, BK_UART_NIC_FRAME_DATA, 3, k_eth, sizeof(k_eth));

    scripted_rx_t rx = {.data = stream, .len = pos, .off = 0, .max_chunk = 9};
    bk_at_uart_t *uart = create_scripted_uart(&rx, true);
    nic_cb_capture_t cap;
    memset(&cap, 0, sizeof(cap));
    CHECK(bk_at_uart_set_nic_rx_cb(uart, nic_capture_cb, &cap) == BK_OK);

    while (rx.off < rx.len) {
        CHECK(bk_at_uart_poll_rx(uart, 10) == BK_OK);
    }

    CHECK(cap.nic_rx_count == 2);
    CHECK(cap.last_nic_rx_len == sizeof(k_eth));
    CHECK(memcmp(cap.last_nic_rx, k_eth, sizeof(k_eth)) == 0);

    char resp[64];
    CHECK(read_response(uart, resp, sizeof(resp)) == 4U);
    CHECK(strcmp(resp, "PING") == 0);

    bk_at_uart_destroy(uart);
}

#include "bk_port_os.h"

typedef struct {
    bk_port_mutex_t lock;
    uint8_t rx_buf[256];
    size_t rx_len;
    size_t rx_off;
    bool inject_bad_spic;
    int tx_at_count;
    int tx_data_count;
} nic_datapath_mock_t;

static void mock_queue_nic(nic_datapath_mock_t *m, uint8_t frame_type,
                           const uint8_t *payload, size_t len)
{
    bk_port_mutex_lock(m->lock, 0xFFFFFFFFU);
    CHECK(m->rx_len + len + 4U <= sizeof(m->rx_buf));
    m->rx_len += build_nic_frame(m->rx_buf + m->rx_len, frame_type, 0, payload, len);
    bk_port_mutex_unlock(m->lock);
}

static int nic_datapath_tx(const uint8_t *data, size_t len, void *user_ctx)
{
    nic_datapath_mock_t *m = (nic_datapath_mock_t *)user_ctx;
    CHECK(len >= 4U);
    CHECK(data[3] == nic_csum(data[0], data[1], data[2]));
    size_t plen = (size_t)data[0] | (((size_t)(data[1] & 0x0FU)) << 8);
    uint8_t ftype = (uint8_t)((data[2] >> 2) & 0x03U);
    CHECK(plen + 4U == len);

    if (ftype == BK_UART_NIC_FRAME_AT) {
        m->tx_at_count++;
        mock_queue_nic(m, BK_UART_NIC_FRAME_AT, (const uint8_t *)"\r\nOK\r\n", 6);
    } else if (ftype == BK_UART_NIC_FRAME_DATA) {
        static const uint8_t k_expected_req[12] = {
            0x53, 0x50, 0x49, 0x43, 0x02, 0x04, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00
        };
        m->tx_data_count++;
        CHECK(plen == sizeof(k_expected_req));
        CHECK(memcmp(data + 4, k_expected_req, sizeof(k_expected_req)) == 0);
        if (m->inject_bad_spic) {
            static const uint8_t k_bad[6] = {0x53, 0x50, 0x49, 0x43, 0x00, 0x00};
            mock_queue_nic(m, BK_UART_NIC_FRAME_DATA, k_bad, sizeof(k_bad));
        } else {
            uint8_t dummy32[32];
            memset(dummy32, 0xEE, sizeof(dummy32));
            mock_queue_nic(m, BK_UART_NIC_FRAME_DATA, dummy32, sizeof(dummy32));
            static const uint8_t k_ack[8] = {0x53, 0x50, 0x49, 0x43, 0x01, 0x80, 0x00, 0x00};
            mock_queue_nic(m, BK_UART_NIC_FRAME_DATA, k_ack, sizeof(k_ack));
        }
    }
    return (int)len;
}

static int nic_datapath_rx(uint8_t *buf, size_t max_len, uint32_t timeout_ms, void *user_ctx)
{
    nic_datapath_mock_t *m = (nic_datapath_mock_t *)user_ctx;
    bk_port_mutex_lock(m->lock, 0xFFFFFFFFU);
    if (m->rx_off >= m->rx_len) {
        bk_port_mutex_unlock(m->lock);
        if (timeout_ms > 0U) {
            bk_port_sleep_ms(timeout_ms > 5U ? 5U : timeout_ms);
        }
        return 0;
    }
    size_t avail = m->rx_len - m->rx_off;
    size_t n = avail < max_len ? avail : max_len;
    memcpy(buf, m->rx_buf + m->rx_off, n);
    m->rx_off += n;
    bk_port_mutex_unlock(m->lock);
    return (int)n;
}

static void test_uart_nic_datapath_handshake(void)
{
    /* Happy path: discards initial 32-byte frame and accepts 6-byte SPIC ack. */
    nic_datapath_mock_t m;
    memset(&m, 0, sizeof(m));
    CHECK(bk_port_mutex_create(false, &m.lock) == BK_OK);
    bk_at_uart_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.baud_rate = BK_MODEM_UART_NIC_BAUD_2M;
    cfg.uart_nic_mode = true;
    cfg.ops.tx_fn = nic_datapath_tx;
    cfg.ops.rx_fn = nic_datapath_rx;
    cfg.ops.user_ctx = &m;

    bk_at_uart_t *uart = bk_at_uart_create(&cfg);
    CHECK(uart != NULL);
    CHECK(bk_at_uart_init(uart) == BK_OK);
    bk_at_modem_t *modem = bk_at_modem_create(uart);
    CHECK(modem != NULL);

    CHECK(bk_at_modem_start_uart_nic_datapath(modem, 1000) == BK_OK);
    CHECK(m.tx_at_count == 1);
    CHECK(m.tx_data_count == 1);

    /* Concurrent RX thread: AT command still completes via background RX pump. */
    CHECK(bk_at_uart_start_rx_thread(uart) == BK_OK);
    CHECK(bk_at_uart_is_rx_thread_running(uart));
    CHECK(bk_at_uart_send_command(uart, "AT", 500, true) == BK_OK);
    CHECK(bk_at_uart_stop_rx_thread(uart) == BK_OK);
    CHECK(!bk_at_uart_is_rx_thread_running(uart));

    /* Error path: invalid SPIC reply returns BK_ERR_IO. */
    m.inject_bad_spic = true;
    CHECK(bk_at_modem_start_uart_nic_datapath(modem, 1000) == BK_ERR_IO);

    bk_at_modem_destroy(modem);
    bk_at_uart_destroy(uart);
    bk_port_mutex_destroy(m.lock);
}

int main(void)
{
    test_handshake_and_models();
    test_csq_cereg_and_network_ready();
    test_urc_and_error_parsing();
    test_short_nic_frame_is_not_at_text();
    test_split_hello_frame();
    test_nul_header_completes_as_payload();
    test_nic_bad_byte_resyncs();
    test_poll_rx_no_mem_reaches_send_command();
    test_ecnetcfg_query_does_not_reboot();
    test_nic_mixed_at_and_data_demux();
    test_uart_nic_datapath_handshake();
    printf("test_modem_uart: all tests passed!\n");
    return 0;
}
