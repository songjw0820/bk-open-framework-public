/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <bk_private/bk_cli.h>
#include <components/log.h>
#include <components/system.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <os/os.h>
#include <stdio.h>
#include <string.h>

#include "bk_at_modem.h"
#include "bk_at_uart.h"
#include "bk_board.h"
#include "bk_net_diag.h"
#include "bk_uart_nic_netif.h"
#if defined(__has_include)
#if __has_include("board_pins.h")
#include "board_pins.h"
#endif
#endif

#ifndef BOARD_MODEM_UART_ID
#define BOARD_MODEM_UART_ID (-1)
#endif
#ifndef BOARD_MODEM_UART_TX_GPIO
#define BOARD_MODEM_UART_TX_GPIO (-1)
#endif
#ifndef BOARD_MODEM_UART_RX_GPIO
#define BOARD_MODEM_UART_RX_GPIO (-1)
#endif
#ifndef BOARD_MODEM_POWER_ON_GPIO
#define BOARD_MODEM_POWER_ON_GPIO (-1)
#endif
#ifndef BOARD_MODEM_MASTER_READY_GPIO
#define BOARD_MODEM_MASTER_READY_GPIO (-1)
#endif
#ifndef BOARD_MODEM_SLAVE_READY_GPIO
#define BOARD_MODEM_SLAVE_READY_GPIO (-1)
#endif

#define TAG "ex_uart4g"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

extern void net_ipv4stack_init(void);

static bk_at_uart_t *s_uart = NULL;
static bk_at_modem_t *s_modem = NULL;
static bk_uart_nic_netif_t *s_nic = NULL;

static void format_ipv4_u32(uint32_t ip, char *buf, size_t size)
{
    snprintf(buf, size, "%u.%u.%u.%u",
             (unsigned)(ip & 0xFFU),
             (unsigned)((ip >> 8) & 0xFFU),
             (unsigned)((ip >> 16) & 0xFFU),
             (unsigned)((ip >> 24) & 0xFFU));
}

static bk_err_t probe_at_handshake(bk_at_uart_t *uart, bk_at_modem_t *modem, int rounds)
{
    static const uint32_t k_bauds[] = {
        BK_MODEM_UART_NIC_BAUD_5M2,
        BK_MODEM_UART_NIC_BAUD_2M,
        BK_MODEM_UART_DEFAULT_BAUD,
    };
    bk_err_t err = BK_ERR_TIMEOUT;
    for (int round = 0; round < rounds && err != BK_OK; ++round) {
        for (size_t i = 0; i < sizeof(k_bauds) / sizeof(k_bauds[0]); ++i) {
            bk_err_t berr = bk_at_uart_set_baud_rate(uart, k_bauds[i]);
            LOGI("Trying AT handshake at %lu bps (round=%d set_baud=%d)...\r\n",
                 (unsigned long)k_bauds[i], round + 1, (int)berr);
            err = bk_at_modem_handshake(modem, 2000);
            if (err == BK_OK) {
                LOGI("AT handshake OK at %lu bps\r\n", (unsigned long)k_bauds[i]);
                return BK_OK;
            }
        }
    }
    return err;
}

static bk_err_t bring_up_uart_nic_data(void)
{
    bk_err_t err = bk_at_modem_start_uart_nic_datapath(s_modem, 3000);
    if (err != BK_OK) {
        LOGE("bk_at_modem_start_uart_nic_datapath failed (%d)\r\n", (int)err);
        return err;
    }
    LOGI("UART NIC datapath (AT+ECNETDEVCTL + SPIC) ready\r\n");

    bk_uart_nic_netif_config_t ncfg = {
        .set_default = true,
        .use_custom_mac = false,
        .mac = {0},
    };
    err = bk_uart_nic_netif_start(s_uart, &ncfg, &s_nic);
    if (err != BK_OK) {
        LOGE("bk_uart_nic_netif_start failed (%d)\r\n", (int)err);
        return err;
    }

    err = bk_uart_nic_netif_wait_ip(s_nic, 30000);
    if (err != BK_OK) {
        LOGW("DHCP IPv4 wait timed out (%d); check SIM data plan or retry\r\n", (int)err);
        return err;
    }

    bk_uart_nic_netif_stats_t st;
    if (bk_uart_nic_netif_get_stats(s_nic, &st) == BK_OK) {
        char ip_s[20], mask_s[20], gw_s[20];
        format_ipv4_u32(st.ipv4_addr, ip_s, sizeof(ip_s));
        format_ipv4_u32(st.netmask, mask_s, sizeof(mask_s));
        format_ipv4_u32(st.gateway, gw_s, sizeof(gw_s));
        LOGI("UART 4G IPv4 READY: ip=%s mask=%s gw=%s baud=%lu\r\n",
             ip_s, mask_s, gw_s, (unsigned long)bk_at_uart_get_baud_rate(s_uart));
    }
    return BK_OK;
}

static void cli_urc_log_cb(const char *cmd,
                           const bk_at_arg_t *args,
                           size_t arg_count,
                           void *user_ctx)
{
    (void)user_ctx;
    char line[192];
    size_t pos = (size_t)snprintf(line, sizeof(line), "+%s:", cmd ? cmd : "");
    for (size_t i = 0; i < arg_count && pos + 2U < sizeof(line); ++i) {
        int w = snprintf(line + pos, sizeof(line) - pos, "%s%s",
                         (i == 0U) ? " " : ",",
                         args[i].string_value);
        if (w <= 0) {
            break;
        }
        pos += (size_t)w;
        if (pos >= sizeof(line)) {
            pos = sizeof(line) - 1U;
            break;
        }
    }
    LOGI("  %s\r\n", line);
}

static void cli_modem_at_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    if (s_uart == NULL) {
        LOGE("modem not ready\r\n");
        return;
    }
    if (argc < 2) {
        LOGI("usage: modem_at <AT_CMD>\r\n");
        return;
    }

    char cmd[128];
    size_t pos = 0U;
    for (int i = 1; i < argc; ++i) {
        size_t n = strlen(argv[i]);
        if (pos + n + (i > 1 ? 1U : 0U) >= sizeof(cmd)) {
            LOGE("command too long\r\n");
            return;
        }
        if (i > 1) {
            cmd[pos++] = ' ';
        }
        memcpy(cmd + pos, argv[i], n);
        pos += n;
    }
    cmd[pos] = '\0';

    int urc_h = bk_at_uart_register_urc(s_uart, cli_urc_log_cb, NULL);
    bk_err_t err = bk_at_uart_send_command(s_uart, cmd, 3000, true);
    if (urc_h >= 0) {
        bk_at_uart_unregister_urc(s_uart, urc_h);
    }
    char resp[256] = {0};
    (void)bk_at_uart_get_response(s_uart, resp, sizeof(resp));
    if (err == BK_OK) {
        if (resp[0] != '\0') {
            LOGI("%s -> OK: %s\r\n", cmd, resp);
        } else {
            LOGI("%s -> OK\r\n", cmd);
        }
    } else {
        LOGI("%s -> ERROR (%d)\r\n", cmd, (int)err);
    }
}

static void cli_uart4g_status_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    if (s_uart == NULL || s_modem == NULL) {
        LOGE("modem not initialized\r\n");
        return;
    }

    int csq = -1;
    bk_modem_cereg_state_t cereg = {0};
    (void)bk_at_modem_get_csq(s_modem, &csq);
    (void)bk_at_modem_get_cereg(s_modem, &cereg);
    LOGI("model=%s baud=%lu csq=%d cereg=%d net_ready=%d rx_thread=%d\r\n",
         bk_at_modem_model_name(bk_at_modem_get_model(s_modem)),
         (unsigned long)bk_at_uart_get_baud_rate(s_uart),
         csq,
         cereg.stat,
         bk_at_modem_is_network_ready(s_modem) ? 1 : 0,
         bk_at_uart_is_rx_thread_running(s_uart) ? 1 : 0);

    if (s_nic != NULL) {
        bk_uart_nic_netif_stats_t st;
        if (bk_uart_nic_netif_get_stats(s_nic, &st) == BK_OK) {
            char ip_s[20], gw_s[20];
            format_ipv4_u32(st.ipv4_addr, ip_s, sizeof(ip_s));
            format_ipv4_u32(st.gateway, gw_s, sizeof(gw_s));
            LOGI("netif: link=%d ip=%s gw=%s rx=%u (%llu B, drop=%u) tx=%u (%llu B, err=%u)\r\n",
                 st.link_up ? 1 : 0, ip_s, gw_s,
                 (unsigned)st.rx_frames, (unsigned long long)st.rx_bytes, (unsigned)st.rx_drops,
                 (unsigned)st.tx_frames, (unsigned long long)st.tx_bytes, (unsigned)st.tx_errors);
        }
    } else {
        LOGI("netif: not started\r\n");
    }
}

static void baud5m2_task(void *arg)
{
    (void)arg;
    if (s_nic != NULL) {
        bk_uart_nic_netif_stop(s_nic);
        s_nic = NULL;
    }
    (void)bk_at_uart_stop_rx_thread(s_uart);

    LOGI("Switching modem UART NIC baud to 5.2 Mbps (AT+XJCFG + AT+ECRST)...\r\n");
    bk_err_t err = bk_at_modem_set_uart_nic_baud_5m2(s_modem);
    if (err != BK_OK) {
        LOGE("set 5.2M failed (%d)\r\n", (int)err);
        rtos_delete_thread(NULL);
        return;
    }

    rtos_delay_milliseconds(4000);
    err = bk_at_modem_handshake(s_modem, 5000);
    if (err != BK_OK) {
        LOGE("post-5.2M handshake failed (%d); reboot board to re-probe\r\n", (int)err);
        rtos_delete_thread(NULL);
        return;
    }
    LOGI("5.2M handshake OK, waiting LTE registration...\r\n");
    if (bk_at_modem_wait_network_ready(s_modem, 30000) == BK_MODEM_NET_READY) {
        (void)bring_up_uart_nic_data();
    } else {
        LOGW("network not ready after 5.2M reboot\r\n");
    }
    rtos_delete_thread(NULL);
}

static void cli_uart4g_5m2_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    if (s_uart == NULL || s_modem == NULL) {
        LOGE("modem not initialized\r\n");
        return;
    }
    if (bk_at_uart_get_baud_rate(s_uart) == BK_MODEM_UART_NIC_BAUD_5M2) {
        LOGI("already running at 5.2 Mbps\r\n");
        return;
    }
    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "u4g_5m2",
                           (beken_thread_function_t)baud5m2_task, 8192, NULL) != BK_OK) {
        LOGE("create u4g_5m2 task failed\r\n");
    }
}

static const struct cli_command s_uart4g_cmds[] = {
    { "modem_at", "modem_at <AT_CMD> - send raw AT command", cli_modem_at_cmd },
    { "uart4g_status", "show UART 4G modem/IP/RX/TX status", cli_uart4g_status_cmd },
    { "uart4g_5m2", "switch UART NIC baud to 5.2 Mbps and reconnect", cli_uart4g_5m2_cmd },
};

static void uart4g_cli_init(void)
{
    (void)cli_register_commands(s_uart4g_cmds,
                                sizeof(s_uart4g_cmds) / sizeof(s_uart4g_cmds[0]));
    (void)bk_net_diag_cli_init();
}

static void uart_4g_task(void *arg)
{
    (void)arg;

    if (bk_board_init(BK_BOARD_PROFILE_MINIMAL) != BK_OK) {
        LOGE("bk_board_init failed\r\n");
        goto out;
    }

    net_ipv4stack_init();
    LOGI("tcpip stack ready\r\n");

    if (BOARD_MODEM_UART_ID < 0) {
        LOGW("SKIP: BOARD_MODEM_UART_ID not mapped on this board\r\n");
        goto out;
    }

    bk_at_uart_config_t ucfg = {
        .uart_port = BOARD_MODEM_UART_ID,
        .baud_rate = BK_MODEM_UART_NIC_BAUD_5M2,
        .tx_pin = BOARD_MODEM_UART_TX_GPIO,
        .rx_pin = BOARD_MODEM_UART_RX_GPIO,
        .dtr_pin = BOARD_MODEM_MASTER_READY_GPIO,
        .ri_pin = BOARD_MODEM_SLAVE_READY_GPIO,
        .power_pin = BOARD_MODEM_POWER_ON_GPIO,
        .debug = true,
        .uart_nic_mode = true,
    };

    s_uart = bk_at_uart_create(&ucfg);
    if (!s_uart || bk_at_uart_init(s_uart) != BK_OK) {
        LOGE("bk_at_uart_init failed (port=%d)\r\n", BOARD_MODEM_UART_ID);
        if (s_uart) {
            bk_at_uart_destroy(s_uart);
            s_uart = NULL;
        }
        goto out;
    }

    LOGI("Powering on 4G modem (uart=%d tx=%d rx=%d pwr=%d mrdy=%d srdy=%d)...\r\n",
         BOARD_MODEM_UART_ID, BOARD_MODEM_UART_TX_GPIO, BOARD_MODEM_UART_RX_GPIO,
         BOARD_MODEM_POWER_ON_GPIO, BOARD_MODEM_MASTER_READY_GPIO, BOARD_MODEM_SLAVE_READY_GPIO);
    int srdy_before = (BOARD_MODEM_SLAVE_READY_GPIO >= 0) ? bk_gpio_get_input((gpio_id_t)BOARD_MODEM_SLAVE_READY_GPIO) : -1;
    bk_at_uart_set_power(s_uart, true);
    /* MRDY (GPIO41) LOW = awake/active; HIGH = sleep in UART NIC mode */
    bk_at_uart_set_dtr(s_uart, false);
    rtos_delay_milliseconds(6000);
    int srdy_after = (BOARD_MODEM_SLAVE_READY_GPIO >= 0) ? bk_gpio_get_input((gpio_id_t)BOARD_MODEM_SLAVE_READY_GPIO) : -1;
    LOGI("Modem SRDY(GPIO%d): before=%d after=%d\r\n",
         BOARD_MODEM_SLAVE_READY_GPIO, srdy_before, srdy_after);

    s_modem = bk_at_modem_create(s_uart);
    if (!s_modem) {
        LOGE("bk_at_modem_create failed\r\n");
        bk_at_uart_deinit(s_uart);
        bk_at_uart_destroy(s_uart);
        s_uart = NULL;
        goto out;
    }

    bk_err_t err = probe_at_handshake(s_uart, s_modem, 2);
    if (err != BK_OK) {
        (void)bk_at_uart_set_baud_rate(s_uart, 115200);
        bk_uart_write_bytes((uart_id_t)BOARD_MODEM_UART_ID, "AT\r\n", 4);
        uint8_t raw[64] = {0};
        int rn = bk_uart_read_bytes((uart_id_t)BOARD_MODEM_UART_ID, raw, sizeof(raw), 500);
        LOGI("Raw AT probe at 115200 rx_len=%d (b0=0x%02x b1=0x%02x b2=0x%02x b3=0x%02x)\r\n",
             rn, raw[0], raw[1], raw[2], raw[3]);
        LOGE("AT handshake failed (err=%d)\r\n", (int)err);
        bk_at_modem_destroy(s_modem);
        s_modem = NULL;
        bk_at_uart_deinit(s_uart);
        bk_at_uart_destroy(s_uart);
        s_uart = NULL;
        goto out;
    }

    bk_modem_model_t model = BK_MODEM_MODEL_UNKNOWN;
    (void)bk_at_modem_detect(s_modem, 2000, &model);

    char imei[32] = {0};
    char iccid[32] = {0};
    int csq = -1;
    (void)bk_at_modem_get_imei(s_modem, imei, sizeof(imei));
    (void)bk_at_modem_get_iccid(s_modem, iccid, sizeof(iccid));
    (void)bk_at_modem_get_csq(s_modem, &csq);

    bool nat_rebooted = false;
    bk_err_t nat_err = bk_at_modem_ensure_uart_nic_nat(s_modem, "192.168.10.2", &nat_rebooted);
    LOGI("UART NIC NAT check: err=%d rebooted=%d\r\n", (int)nat_err, nat_rebooted ? 1 : 0);
    if (nat_rebooted) {
        for (int i = 0; i < 200; ++i) {
            (void)bk_at_uart_poll_rx(s_uart, 0);
            rtos_delay_milliseconds(20);
        }
        err = bk_at_modem_handshake(s_modem, 5000);
        LOGI("Post-NAT handshake: err=%d\r\n", (int)err);
    }

    uart4g_cli_init();

    bk_modem_net_status_t net_st = bk_at_modem_wait_network_ready(s_modem, 30000);
    LOGI("Modem summary: model=%s baud=%lu imei=%s iccid=%s csq=%d net_status=%d nat_err=%d\r\n",
         bk_at_modem_model_name(model),
         (unsigned long)bk_at_uart_get_baud_rate(s_uart),
         imei[0] ? imei : "N/A",
         iccid[0] ? iccid : "N/A",
         csq,
         (int)net_st,
         (int)nat_err);

    if (net_st == BK_MODEM_NET_READY && nat_err == BK_OK) {
        bk_err_t data_err = bring_up_uart_nic_data();
        LOGI("PASS: example uart_4g_modem (datapath=%d)\r\n", (int)data_err);
    } else {
        LOGW("UART NIC datapath skipped (net_status=%d nat_err=%d); CLI remains active\r\n",
             (int)net_st, (int)nat_err);
    }

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex_uart4g",
                           (beken_thread_function_t)uart_4g_task, 8192, NULL) != BK_OK) {
        LOGE("create ex_uart4g task failed\r\n");
        return -1;
    }
    return 0;
}
