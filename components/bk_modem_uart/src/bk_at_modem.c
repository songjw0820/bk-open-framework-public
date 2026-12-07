/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Adapted from 78/esp-ml307 (Apache License 2.0) for bk-open-framework.
 */
#include "bk_at_modem.h"
#include "bk_port_mem.h"
#include "bk_port_os.h"

#include <stdio.h>
#include <string.h>

struct bk_at_modem {
    bk_at_uart_t *uart;
    int urc_handle;

    bk_modem_model_t model;
    bk_modem_state_t state;

    bool pin_ready;
    bool network_ready;
    bool reg_denied;
    bool has_ip;
    int csq;
    bk_modem_cereg_state_t cereg;

    char imei[32];
    char iccid[32];
    char revision[128];
    char carrier[64];

    bk_modem_net_state_cb_t net_cb;
    void *net_cb_ctx;
    bk_port_mutex_t mutex;
};

static void copy_str_safe(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_size) {
        len = dst_size - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void notify_net_state(bk_at_modem_t *modem, bool ready)
{
    if (modem->net_cb != NULL) {
        modem->net_cb(ready, modem->net_cb_ctx);
    }
}

static void modem_urc_handler(const char *command,
                              const bk_at_arg_t *args,
                              size_t arg_count,
                              void *user_ctx)
{
    bk_at_modem_t *modem = (bk_at_modem_t *)user_ctx;
    if (modem == NULL || command == NULL) {
        return;
    }

    if (strcmp(command, "CGSN") == 0 && arg_count >= 1) {
        copy_str_safe(modem->imei, sizeof(modem->imei), args[0].string_value);
    } else if ((strcmp(command, "ICCID") == 0 ||
                strcmp(command, "MCCID") == 0 ||
                strcmp(command, "ECICCID") == 0) &&
               arg_count >= 1) {
        copy_str_safe(modem->iccid, sizeof(modem->iccid), args[0].string_value);
    } else if (strcmp(command, "COPS") == 0 && arg_count >= 3) {
        copy_str_safe(modem->carrier, sizeof(modem->carrier), args[2].string_value);
    } else if (strcmp(command, "CSQ") == 0 && arg_count >= 1) {
        modem->csq = (int)args[0].int_value;
    } else if (strcmp(command, "CEREG") == 0 && arg_count >= 1) {
        bk_modem_cereg_state_t next;
        memset(&next, 0, sizeof(next));
        next.act = -1;

        if (arg_count == 1) {
            next.stat = (int)args[0].int_value;
        } else {
            size_t stat_idx = (args[1].type == BK_AT_ARG_INT) ? 1 : 0;
            next.stat = (int)args[stat_idx].int_value;
            if (arg_count > stat_idx + 2) {
                copy_str_safe(next.tac, sizeof(next.tac), args[stat_idx + 1].string_value);
                copy_str_safe(next.ci, sizeof(next.ci), args[stat_idx + 2].string_value);
                if (arg_count > stat_idx + 3) {
                    next.act = (int)args[stat_idx + 3].int_value;
                }
            }
        }

        modem->cereg = next;
        modem->reg_denied = (next.stat == 3);

        bool new_ready = (next.stat == 1 || next.stat == 5);
        if (new_ready != modem->network_ready) {
            modem->network_ready = new_ready;
            if (new_ready) {
                modem->state = BK_MODEM_STATE_READY;
            }
            notify_net_state(modem, new_ready);
        }
    } else if (strcmp(command, "MIPCALL") == 0 && arg_count >= 3) {
        if (args[1].int_value == 1) {
            modem->has_ip = true;
            if (!modem->network_ready) {
                modem->network_ready = true;
                modem->state = BK_MODEM_STATE_READY;
                notify_net_state(modem, true);
            }
        }
    } else if (strcmp(command, "MATREADY") == 0) {
        modem->has_ip = false;
        if (modem->network_ready) {
            modem->network_ready = false;
            modem->state = BK_MODEM_STATE_HANDSHAKE;
            notify_net_state(modem, false);
        }
    }
}

bk_at_modem_t *bk_at_modem_create(bk_at_uart_t *uart)
{
    if (uart == NULL) {
        return NULL;
    }

    bk_at_modem_t *modem = (bk_at_modem_t *)bk_port_calloc(1, sizeof(bk_at_modem_t),
                                                           BK_MEM_CAP_DEFAULT, "bk_at_modem");
    if (modem == NULL) {
        return NULL;
    }

    modem->uart = uart;
    modem->model = BK_MODEM_MODEL_UNKNOWN;
    modem->state = BK_MODEM_STATE_UNINIT;
    modem->pin_ready = true;
    modem->csq = -1;
    modem->cereg.act = -1;

    if (bk_port_mutex_create(false, &modem->mutex) != BK_OK) {
        bk_port_free(modem);
        return NULL;
    }

    modem->urc_handle = bk_at_uart_register_urc(uart, modem_urc_handler, modem);
    if (modem->urc_handle < 0) {
        bk_port_mutex_destroy(modem->mutex);
        bk_port_free(modem);
        return NULL;
    }

    return modem;
}

void bk_at_modem_destroy(bk_at_modem_t *modem)
{
    if (modem == NULL) {
        return;
    }
    if (modem->uart != NULL && modem->urc_handle >= 0) {
        bk_at_uart_unregister_urc(modem->uart, modem->urc_handle);
    }
    if (modem->mutex != NULL) {
        bk_port_mutex_destroy(modem->mutex);
    }
    bk_port_free(modem);
}

bk_err_t bk_at_modem_handshake(bk_at_modem_t *modem, uint32_t timeout_ms)
{
    if (modem == NULL) {
        return BK_ERR_INVALID_ARG;
    }

    uint64_t deadline = bk_port_get_time_ms() + timeout_ms;
    bk_err_t err = BK_ERR_TIMEOUT;

    while (true) {
        err = bk_at_uart_send_command(modem->uart, "AT", 200, true);
        if (err == BK_OK) {
            break;
        }
        if (bk_port_get_time_ms() >= deadline) {
            modem->state = BK_MODEM_STATE_ERROR;
            return BK_ERR_TIMEOUT;
        }
        bk_port_sleep_ms(50);
    }

    (void)bk_at_uart_send_command(modem->uart, "ATE0", 500, true);
    modem->state = BK_MODEM_STATE_HANDSHAKE;
    return BK_OK;
}

static bk_modem_model_t classify_model(const char *rev)
{
    if (rev == NULL || rev[0] == '\0') {
        return BK_MODEM_MODEL_UNKNOWN;
    }
    if (strncmp(rev, "EC800", 5) == 0 || strncmp(rev, "EC801E", 6) == 0) {
        return BK_MODEM_MODEL_EC800;
    }
    if (strncmp(rev, "NT26K", 5) == 0 || strncmp(rev, "NT26", 4) == 0 ||
        strncmp(rev, "XJ_EC", 5) == 0) {
        return BK_MODEM_MODEL_NT26K;
    }
    if (strncmp(rev, "Air780", 6) == 0 || strncmp(rev, "AIR780", 6) == 0) {
        return BK_MODEM_MODEL_AIR780;
    }
    if (strncmp(rev, "ML307", 5) == 0) {
        return BK_MODEM_MODEL_ML307;
    }
    return BK_MODEM_MODEL_ML307;
}

bk_err_t bk_at_modem_detect(bk_at_modem_t *modem, uint32_t timeout_ms, bk_modem_model_t *out_model)
{
    if (modem == NULL) {
        return BK_ERR_INVALID_ARG;
    }

    modem->state = BK_MODEM_STATE_DETECTING;
    bk_err_t err = bk_at_modem_handshake(modem, timeout_ms);
    if (err != BK_OK) {
        return err;
    }

    err = bk_at_uart_send_command(modem->uart, "AT+CGMR", timeout_ms > 0 ? timeout_ms : 3000, true);
    if (err != BK_OK) {
        modem->state = BK_MODEM_STATE_ERROR;
        return err;
    }

    char rev[128] = {0};
    bk_at_uart_get_response(modem->uart, rev, sizeof(rev));
    copy_str_safe(modem->revision, sizeof(modem->revision), rev);

    modem->model = classify_model(rev);
    if (modem->model == BK_MODEM_MODEL_EC800 || modem->model == BK_MODEM_MODEL_NT26K) {
        (void)bk_at_uart_send_command(modem->uart, "AT+QURCCFG=\"urcport\",\"uart1\"", 1000, true);
    }

    if (out_model != NULL) {
        *out_model = modem->model;
    }
    modem->state = BK_MODEM_STATE_HANDSHAKE;
    return BK_OK;
}

bk_modem_net_status_t bk_at_modem_wait_network_ready(bk_at_modem_t *modem, uint32_t timeout_ms)
{
    if (modem == NULL) {
        return BK_MODEM_NET_ERROR;
    }

    modem->network_ready = false;
    modem->reg_denied = false;
    modem->has_ip = false;
    memset(&modem->cereg, 0, sizeof(modem->cereg));
    modem->cereg.act = -1;

    modem->state = BK_MODEM_STATE_SIM_CHECK;
    bool sim_ok = false;
    for (int i = 0; i < 10; i++) {
        bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+CPIN?", 1000, true);
        if (err == BK_OK) {
            modem->pin_ready = true;
            sim_ok = true;
            break;
        }
        bk_at_error_t at_err = bk_at_uart_get_last_error(modem->uart);
        if (at_err.code == BK_AT_ERRC_CME_ERROR && at_err.cme_code == 10) {
            modem->pin_ready = false;
            modem->state = BK_MODEM_STATE_ERROR;
            return BK_MODEM_NET_ERR_INSERT_PIN;
        }
        bk_port_sleep_ms(100);
    }

    if (!sim_ok) {
        modem->state = BK_MODEM_STATE_ERROR;
        return BK_MODEM_NET_ERR_TIMEOUT;
    }

    modem->state = BK_MODEM_STATE_REGISTERING;
    if (bk_at_uart_send_command(modem->uart, "AT+CEREG=2", 1000, true) != BK_OK) {
        modem->state = BK_MODEM_STATE_ERROR;
        return BK_MODEM_NET_ERROR;
    }
    if (bk_at_uart_send_command(modem->uart, "AT+CEREG?", 1000, true) != BK_OK) {
        modem->state = BK_MODEM_STATE_ERROR;
        return BK_MODEM_NET_ERROR;
    }

    uint64_t deadline = bk_port_get_time_ms() + timeout_ms;
    while (!modem->network_ready && !modem->reg_denied) {
        if (!bk_at_uart_is_rx_thread_running(modem->uart)) {
            (void)bk_at_uart_poll_rx(modem->uart, 10);
        }
        if (modem->network_ready || modem->reg_denied) {
            break;
        }
        if (bk_port_get_time_ms() >= deadline) {
            modem->state = BK_MODEM_STATE_ERROR;
            return BK_MODEM_NET_ERR_TIMEOUT;
        }
        bk_port_sleep_ms(20);
    }

    if (modem->reg_denied) {
        modem->state = BK_MODEM_STATE_ERROR;
        return BK_MODEM_NET_ERR_REG_DENIED;
    }

    if (modem->model == BK_MODEM_MODEL_ML307 && !modem->has_ip) {
        (void)bk_at_uart_send_command(modem->uart, "AT+MIPCALL?", 1000, true);
    }

    modem->state = BK_MODEM_STATE_READY;
    return BK_MODEM_NET_READY;
}

bk_err_t bk_at_modem_get_imei(bk_at_modem_t *modem, char *out_buf, size_t out_size)
{
    if (modem == NULL || out_buf == NULL || out_size == 0) {
        return BK_ERR_INVALID_ARG;
    }
    if (modem->imei[0] == '\0') {
        bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+CGSN=1", 1000, true);
        if (err != BK_OK) {
            return err;
        }
    }
    copy_str_safe(out_buf, out_size, modem->imei);
    return BK_OK;
}

bk_err_t bk_at_modem_get_iccid(bk_at_modem_t *modem, char *out_buf, size_t out_size)
{
    if (modem == NULL || out_buf == NULL || out_size == 0) {
        return BK_ERR_INVALID_ARG;
    }
    const char *cmd = "AT+ICCID";
    if (modem->model == BK_MODEM_MODEL_ML307) {
        cmd = "AT+MCCID";
    } else if (modem->model == BK_MODEM_MODEL_EC800 || modem->model == BK_MODEM_MODEL_NT26K) {
        cmd = "AT+ECICCID";
    }
    bk_err_t err = bk_at_uart_send_command(modem->uart, cmd, 1000, true);
    if (err != BK_OK) {
        return err;
    }
    copy_str_safe(out_buf, out_size, modem->iccid);
    return BK_OK;
}

bk_err_t bk_at_modem_get_revision(bk_at_modem_t *modem, char *out_buf, size_t out_size)
{
    if (modem == NULL || out_buf == NULL || out_size == 0) {
        return BK_ERR_INVALID_ARG;
    }
    if (modem->revision[0] == '\0') {
        bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+CGMR", 1000, true);
        if (err != BK_OK) {
            return err;
        }
        bk_at_uart_get_response(modem->uart, modem->revision, sizeof(modem->revision));
    }
    copy_str_safe(out_buf, out_size, modem->revision);
    return BK_OK;
}

bk_err_t bk_at_modem_get_carrier(bk_at_modem_t *modem, char *out_buf, size_t out_size)
{
    if (modem == NULL || out_buf == NULL || out_size == 0) {
        return BK_ERR_INVALID_ARG;
    }
    bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+COPS?", 1000, true);
    if (err != BK_OK) {
        return err;
    }
    copy_str_safe(out_buf, out_size, modem->carrier);
    return BK_OK;
}

bk_err_t bk_at_modem_get_csq(bk_at_modem_t *modem, int *out_csq)
{
    if (modem == NULL || out_csq == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+CSQ", 500, true);
    if (err != BK_OK) {
        return err;
    }
    *out_csq = modem->csq;
    return BK_OK;
}

bk_err_t bk_at_modem_get_cereg(bk_at_modem_t *modem, bk_modem_cereg_state_t *out_cereg)
{
    if (modem == NULL || out_cereg == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+CEREG?", 1000, true);
    if (err != BK_OK) {
        return err;
    }
    *out_cereg = modem->cereg;
    return BK_OK;
}

bk_err_t bk_at_modem_set_flight_mode(bk_at_modem_t *modem, bool enable)
{
    if (modem == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (enable) {
        bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+CFUN=4", 3000, true);
        bk_at_uart_set_dtr(modem->uart, true);
        modem->network_ready = false;
        return err;
    }
    bk_at_uart_set_dtr(modem->uart, false);
    return bk_at_uart_send_command(modem->uart, "AT+CFUN=1", 3000, true);
}

bk_err_t bk_at_modem_set_sleep_mode(bk_at_modem_t *modem, bool enable, int delay_seconds)
{
    if (modem == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    char cmd[64];
    if (modem->model == BK_MODEM_MODEL_ML307) {
        if (enable) {
            if (delay_seconds > 0) {
                snprintf(cmd, sizeof(cmd), "AT+MLPMCFG=\"delaysleep\",%d", delay_seconds);
                (void)bk_at_uart_send_command(modem->uart, cmd, 1000, true);
            }
            return bk_at_uart_send_command(modem->uart, "AT+MLPMCFG=\"sleepmode\",2,0", 1000, true);
        }
        return bk_at_uart_send_command(modem->uart, "AT+MLPMCFG=\"sleepmode\",0,0", 1000, true);
    }
    if (modem->model == BK_MODEM_MODEL_EC800 || modem->model == BK_MODEM_MODEL_NT26K) {
        if (enable) {
            if (delay_seconds > 0) {
                snprintf(cmd, sizeof(cmd), "AT+QSCLKEX=1,%d,30", delay_seconds);
                (void)bk_at_uart_send_command(modem->uart, cmd, 1000, true);
            }
            return bk_at_uart_send_command(modem->uart, "AT+QSCLK=1", 1000, true);
        }
        return bk_at_uart_send_command(modem->uart, "AT+QSCLK=0", 1000, true);
    }
    if (modem->model == BK_MODEM_MODEL_AIR780) {
        return bk_at_uart_send_command(modem->uart, enable ? "AT+CSCLK=1" : "AT+CSCLK=0", 1000, true);
    }
    return BK_ERR_NOT_SUPPORTED;
}

bk_err_t bk_at_modem_reboot(bk_at_modem_t *modem)
{
    if (modem == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (modem->model == BK_MODEM_MODEL_ML307) {
        return bk_at_uart_send_command(modem->uart, "AT+MREBOOT=0", 3000, true);
    }
    if (modem->model == BK_MODEM_MODEL_AIR780) {
        return bk_at_uart_send_command(modem->uart, "AT+RESET", 3000, true);
    }
    return bk_at_uart_send_command(modem->uart, "AT+CFUN=1,1", 3000, true);
}

typedef struct {
    bool nat_enabled;
} ecnetcfg_urc_ctx_t;

static void ecnetcfg_urc_cb(const char *cmd,
                            const bk_at_arg_t *args,
                            size_t arg_count,
                            void *user_ctx)
{
    ecnetcfg_urc_ctx_t *ctx = (ecnetcfg_urc_ctx_t *)user_ctx;
    if (ctx == NULL || cmd == NULL || strcmp(cmd, "ECNETCFG") != 0) {
        return;
    }
    if (arg_count >= 2 && args[0].type == BK_AT_ARG_STRING &&
        strcmp(args[0].string_value, "nat") == 0 &&
        args[1].type == BK_AT_ARG_INT && args[1].int_value == 1) {
        ctx->nat_enabled = true;
    }
}

bk_err_t bk_at_modem_ensure_uart_nic_nat(bk_at_modem_t *modem, const char *nat_ip, bool *out_rebooted)
{
    if (modem == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (out_rebooted != NULL) {
        *out_rebooted = false;
    }

    (void)bk_at_uart_send_command(modem->uart, "AT+CFUN=1", 3000, true);

    ecnetcfg_urc_ctx_t urc_ctx = { .nat_enabled = false };
    int urc_handle = bk_at_uart_register_urc(modem->uart, ecnetcfg_urc_cb, &urc_ctx);
    char resp[256] = {0};
    bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+ECNETCFG?", 3000, true);
    if (urc_handle >= 0) {
        bk_at_uart_unregister_urc(modem->uart, urc_handle);
    }
    (void)bk_at_uart_get_response(modem->uart, resp, sizeof(resp));
    if (err == BK_OK && (urc_ctx.nat_enabled || strstr(resp, "\"nat\",1,") != NULL)) {
        return BK_OK;
    }

    err = bk_at_uart_send_command(modem->uart, "AT+ECPCFG=\"usbCtrl\",1", 5000, true);
    if (err != BK_OK) {
        return err;
    }

    const char *ip = (nat_ip != NULL && nat_ip[0] != '\0') ? nat_ip : "192.168.10.2";
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "AT+ECNETCFG=\"nat\",1,\"%s\"", ip);
    err = bk_at_uart_send_command(modem->uart, cmd, 5000, true);
    if (err != BK_OK) {
        return err;
    }

    err = bk_at_uart_send_command(modem->uart, "AT+ECRST", 3000, true);
    if (err == BK_OK && out_rebooted != NULL) {
        *out_rebooted = true;
    }
    return err;
}

bk_err_t bk_at_modem_set_uart_nic_baud_5m2(bk_at_modem_t *modem)
{
    if (modem == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+XJCFG=netPortBaudRate,5200000", 3000, true);
    if (err != BK_OK) {
        return err;
    }
    bk_port_sleep_ms(200);
    err = bk_at_uart_send_command(modem->uart, "AT+ECRST", 3000, true);
    if (err != BK_OK) {
        return err;
    }
    return bk_at_uart_set_baud_rate(modem->uart, BK_MODEM_UART_NIC_BAUD_5M2);
}

typedef struct {
    volatile bool done;
    volatile bool ok;
} spic_hs_ctx_t;

static void spic_hs_rx_cb(const uint8_t *data, size_t len, void *user_ctx)
{
    static const uint8_t k_spic_resp[6] = {0x53, 0x50, 0x49, 0x43, 0x01, 0x80};
    spic_hs_ctx_t *ctx = (spic_hs_ctx_t *)user_ctx;
    if (ctx == NULL || data == NULL || ctx->done) {
        return;
    }
    /* Match EC/NT26 protocol: discard initial 32-byte notification before SPIC ack. */
    if (len == 32U) {
        return;
    }
    ctx->ok = (len >= sizeof(k_spic_resp) && memcmp(data, k_spic_resp, sizeof(k_spic_resp)) == 0);
    ctx->done = true;
}

bk_err_t bk_at_modem_start_uart_nic_datapath(bk_at_modem_t *modem, uint32_t timeout_ms)
{
    static const uint8_t k_spic_req[12] = {
        0x53, 0x50, 0x49, 0x43, 0x02, 0x04, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    if (modem == NULL) {
        return BK_ERR_INVALID_ARG;
    }

    bk_err_t err = bk_at_uart_send_command(modem->uart, "AT+ECNETDEVCTL=3,1,1", 5000, true);
    if (err != BK_OK) {
        return err;
    }

    spic_hs_ctx_t hs = { .done = false, .ok = false };
    err = bk_at_uart_set_nic_rx_cb(modem->uart, spic_hs_rx_cb, &hs);
    if (err != BK_OK) {
        return err;
    }

    err = bk_at_uart_send_nic_data(modem->uart, k_spic_req, sizeof(k_spic_req));
    if (err != BK_OK) {
        (void)bk_at_uart_set_nic_rx_cb(modem->uart, NULL, NULL);
        return err;
    }

    uint32_t wait_ms = (timeout_ms > 0U) ? timeout_ms : 2000U;
    uint64_t deadline = bk_port_get_time_ms() + wait_ms;
    while (!hs.done) {
        if (!bk_at_uart_is_rx_thread_running(modem->uart)) {
            (void)bk_at_uart_poll_rx(modem->uart, 10);
        }
        if (hs.done) {
            break;
        }
        if (bk_port_get_time_ms() >= deadline) {
            (void)bk_at_uart_set_nic_rx_cb(modem->uart, NULL, NULL);
            return BK_ERR_TIMEOUT;
        }
        bk_port_sleep_ms(bk_at_uart_is_rx_thread_running(modem->uart) ? 2 : 5);
    }

    (void)bk_at_uart_set_nic_rx_cb(modem->uart, NULL, NULL);
    return hs.ok ? BK_OK : BK_ERR_IO;
}

void bk_at_modem_on_network_state_changed(bk_at_modem_t *modem,
                                          bk_modem_net_state_cb_t cb,
                                          void *user_ctx)
{
    if (modem == NULL) {
        return;
    }
    modem->net_cb = cb;
    modem->net_cb_ctx = user_ctx;
}

bk_modem_model_t bk_at_modem_get_model(const bk_at_modem_t *modem)
{
    return (modem != NULL) ? modem->model : BK_MODEM_MODEL_UNKNOWN;
}

bk_modem_state_t bk_at_modem_get_state(const bk_at_modem_t *modem)
{
    return (modem != NULL) ? modem->state : BK_MODEM_STATE_UNINIT;
}

bool bk_at_modem_is_pin_ready(const bk_at_modem_t *modem)
{
    return modem != NULL && modem->pin_ready;
}

bool bk_at_modem_is_network_ready(const bk_at_modem_t *modem)
{
    return modem != NULL && modem->network_ready;
}

const char *bk_at_modem_model_name(bk_modem_model_t model)
{
    switch (model) {
    case BK_MODEM_MODEL_ML307:  return "ML307";
    case BK_MODEM_MODEL_EC800:  return "EC800/EC801E";
    case BK_MODEM_MODEL_AIR780: return "Air780";
    case BK_MODEM_MODEL_NT26K:  return "NT26-KCN-B";
    default:                    return "UNKNOWN";
    }
}
