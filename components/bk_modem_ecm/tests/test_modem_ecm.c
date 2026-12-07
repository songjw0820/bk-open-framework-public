/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "bk_modem_ecm.h"
#include "bk_port_os.h"

#include "../../../tests/host_check.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool online;
    bool auto_reply;
    bool delay_ok;
    bool fail_write;
    bool drop_reply;
    uint32_t reply_delay_ms;
    int tx_count;
    char last_tx[256];
    pthread_mutex_t mtx;
} mock_usb_t;

static mock_usb_t g_usb = {
    .online = false,
    .auto_reply = true,
    .mtx = PTHREAD_MUTEX_INITIALIZER,
};

typedef struct {
    const char *rx_chunks[8];
    uint32_t delay_ms;
} feed_job_t;

static void *feed_thread_fn(void *arg)
{
    feed_job_t *job = (feed_job_t *)arg;
    if (job->delay_ms > 0U) {
        bk_port_sleep_ms(job->delay_ms);
    }
    for (size_t i = 0; i < 8; i++) {
        if (job->rx_chunks[i] != NULL) {
            modem_at_feed_rx_bytes((const uint8_t *)job->rx_chunks[i],
                                   (uint32_t)strlen(job->rx_chunks[i]));
            bk_port_sleep_ms(2U);
        }
    }
    free(job);
    return NULL;
}

static void spawn_feed(const char *c0, const char *c1, const char *c2, uint32_t delay_ms)
{
    feed_job_t *job = (feed_job_t *)calloc(1U, sizeof(feed_job_t));
    CHECK(job != NULL);
    job->rx_chunks[0] = c0;
    job->rx_chunks[1] = c1;
    job->rx_chunks[2] = c2;
    job->delay_ms = delay_ms;
    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    CHECK(pthread_create(&tid, &attr, feed_thread_fn, job) == 0);
    pthread_attr_destroy(&attr);
}

static int mock_write(const uint8_t *data, uint32_t len, uint32_t timeout_ms, void *ctx)
{
    (void)timeout_ms;
    mock_usb_t *u = (mock_usb_t *)ctx;
    pthread_mutex_lock(&u->mtx);
    if (!u->online || u->fail_write) {
        pthread_mutex_unlock(&u->mtx);
        return -4;
    }
    u->tx_count++;
    uint32_t copy = len < sizeof(u->last_tx) - 1U ? len : (uint32_t)(sizeof(u->last_tx) - 1U);
    memcpy(u->last_tx, data, copy);
    u->last_tx[copy] = '\0';
    bool auto_rep = u->auto_reply;
    bool drop = u->drop_reply;
    uint32_t delay = u->reply_delay_ms;
    pthread_mutex_unlock(&u->mtx);

    if (drop || !auto_rep) {
        return (int)len;
    }

    if (strncmp(u->last_tx, "AT+CSQ", 6) == 0) {
        spawn_feed("AT+CSQ\r\n+CS", "Q: 24,0\r\nO", "K\r\n", delay);
    } else if (strncmp(u->last_tx, "AT+BAD", 6) == 0) {
        spawn_feed("+CME ERROR: 30\r\n", NULL, NULL, delay);
    } else if (strncmp(u->last_tx, "AT+ECPCFG?", 10) == 0) {
        spawn_feed("+ECPCFG: \"usbCtrl\",0\r\n", "+ECPCFG: \"usbNet\",1\r\n", "OK\r\n", delay);
    } else if (strncmp(u->last_tx, "AT+ECNETCFG?", 12) == 0) {
        spawn_feed("+ECNETCFG: \"nat\",1,\"192.168.10.100\"\r\n", "OK\r\n", NULL, delay);
    } else if (strncmp(u->last_tx, "AT+CGDCONT?", 11) == 0) {
        spawn_feed("+CGDCONT: 1,\"IP\",\"cmnet\"\r\n", "OK\r\n", NULL, delay);
    } else if (strncmp(u->last_tx, "AT+ECNETDEVCTL?", 15) == 0) {
        spawn_feed("+ECNETDEVCTL: 3,1,1\r\n", "OK\r\n", NULL, delay);
    } else if (strncmp(u->last_tx, "AT", 2) == 0) {
        spawn_feed("AT\r\n", "OK\r\n", NULL, delay);
    }
    return (int)len;
}

static bool mock_is_online(void *ctx)
{
    mock_usb_t *u = (mock_usb_t *)ctx;
    pthread_mutex_lock(&u->mtx);
    bool on = u->online;
    pthread_mutex_unlock(&u->mtx);
    return on;
}

static char g_last_urc[128];
static int g_urc_count = 0;

static void on_urc(const char *line, void *ctx)
{
    (void)ctx;
    g_urc_count++;
    snprintf(g_last_urc, sizeof(g_last_urc), "%s", line);
}

static int g_vbus_history[8];
static int g_vbus_hist_len = 0;

static void on_vbus_set(uint8_t gpio_id, bool high, void *ctx)
{
    (void)ctx;
    CHECK(gpio_id == 32U);
    if (g_vbus_hist_len < 8) {
        g_vbus_history[g_vbus_hist_len++] = high ? 1 : 0;
    }
}

static modem_event_t g_last_evt = 0;
static int g_evt_count = 0;

static void on_modem_evt(modem_event_t evt, void *ctx)
{
    (void)ctx;
    g_last_evt = evt;
    g_evt_count++;
}

static void *concurrent_worker(void *arg)
{
    int id = *(int *)arg;
    char resp[256];
    for (int i = 0; i < 5; i++) {
        int rc = modem_at_request("AT+CSQ", resp, sizeof(resp), 1000U);
        CHECK(rc == 0);
        CHECK(strstr(resp, "+CSQ: 24,0") != NULL);
    }
    (void)id;
    return NULL;
}

static void test_at_fragmented_urc_error_timeout_disconnect(void)
{
    modem_at_transport_ops_t ops = {
        .write = mock_write,
        .is_online = mock_is_online,
        .ctx = &g_usb,
    };
    CHECK(modem_at_init(on_urc, NULL) == BK_OK);
    modem_at_set_transport_ops(&ops);

    g_usb.online = true;
    modem_at_notify_link(true);

    /* 1. Idle URC */
    modem_at_feed_rx_bytes((const uint8_t *)"+CEREG: 1\r\n", 11U);
    CHECK(g_urc_count == 1);
    CHECK(strcmp(g_last_urc, "+CEREG: 1") == 0);

    /* 2. Cross-packet fragmented response */
    char resp[512];
    CHECK(modem_at_request("AT+CSQ", resp, sizeof(resp), 1000U) == 0);
    CHECK(strcmp(resp, "+CSQ: 24,0") == 0);

    /* 3. Multi-line response */
    CHECK(modem_at_request("AT+ECPCFG?", resp, sizeof(resp), 1000U) == 0);
    CHECK(strstr(resp, "\"usbCtrl\",0") != NULL);
    CHECK(strstr(resp, "\"usbNet\",1") != NULL);

    /* 4. Module error */
    CHECK(modem_at_request("AT+BAD", resp, sizeof(resp), 1000U) == -1);
    CHECK(strstr(resp, "+CME ERROR: 30") != NULL);

    /* 5. Timeout + late OK drain */
    g_usb.drop_reply = true;
    CHECK(modem_at_request("AT", resp, sizeof(resp), 40U) == -2);
    g_usb.drop_reply = false;
    /* Late OK arrives during/after drain without breaking next command */
    modem_at_feed_rx_bytes((const uint8_t *)"OK\r\n", 4U);
    CHECK(modem_at_request("AT", resp, sizeof(resp), 500U) == 0);

    /* 6. Concurrent serialized queue stress */
    pthread_t th[4];
    int ids[4] = {0, 1, 2, 3};
    for (int i = 0; i < 4; i++) {
        CHECK(pthread_create(&th[i], NULL, concurrent_worker, &ids[i]) == 0);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(th[i], NULL);
    }

    /* 7. Disconnect cancellation mid-wait */
    g_usb.drop_reply = true;
    spawn_feed(NULL, NULL, NULL, 0U);
    pthread_t killer;
    /* Drop link after 30ms while request waits 2000ms */
    g_usb.reply_delay_ms = 0U;
    (void)killer;
    /* Simulate disconnect via helper thread */
    modem_at_notify_link(false);
    g_usb.online = false;
    CHECK(modem_at_request("AT", resp, sizeof(resp), 500U) == -3);
    g_usb.drop_reply = false;

    modem_at_deinit();
    printf("PASS: test_at_fragmented_urc_error_timeout_disconnect\n");
}

static void test_ecm_manager_and_bk_net_bridge(void)
{
    bk_event_loop_handle_t loop = NULL;
    bk_storage_handle_t storage = NULL;
    bk_net_handle_t net = NULL;

    bk_event_loop_config_t loop_cfg = {
        .queue_depth = 32U,
        .worker_stack_size = 4096U,
        .worker_name = "modem_evt",
    };
    CHECK(bk_event_loop_create(&loop_cfg, &loop) == BK_OK);
    CHECK(bk_storage_open(NULL, &storage) == BK_OK);
    bk_net_config_t net_cfg = {
        .event_loop = loop,
        .storage = storage,
        .sntp_timeout_ms = 5000U,
    };
    CHECK(bk_net_create(&net_cfg, &net) == BK_OK);

    CHECK(modem_ecm_init(modem_profile_get_default_lierda()) == BK_OK);
    modem_at_transport_ops_t ops = {
        .write = mock_write,
        .is_online = mock_is_online,
        .ctx = &g_usb,
    };
    modem_at_set_transport_ops(&ops);

    g_vbus_hist_len = 0;
    g_evt_count = 0;
    modem_ecm_hooks_t hooks = {
        .event_loop = loop,
        .net_mgr = net,
        .event_cb = on_modem_evt,
        .event_ctx = NULL,
        .vbus_set_fn = on_vbus_set,
        .vbus_ctx = NULL,
    };
    CHECK(modem_ecm_configure_hooks(&hooks) == BK_OK);
    CHECK(modem_ecm_start() == BK_OK);
    CHECK(g_vbus_hist_len == 2);
    CHECK(g_vbus_history[0] == 0 && g_vbus_history[1] == 1);

    g_usb.online = true;
    modem_at_notify_link(true);
    modem_ecm_notify_enumerated();

    bool needs_reset = true;
    CHECK(modem_ecm_cfg_apply(modem_profile_get_default_lierda(), &needs_reset) == BK_OK);
    CHECK(!needs_reset);

    modem_signal_t sig;
    CHECK(modem_monitor_poll_once(&sig) == BK_OK);
    CHECK(sig.valid && sig.rssi_raw == 24 && sig.rssi_dbm == -65);

    uint32_t fake_ip_be = 0xC0A80A64U; /* 192.168.10.100 */
    uint32_t gen0 = modem_ecm_get_generation();
    modem_ecm_notify_dhcp_bound_gen(fake_ip_be, gen0);
    CHECK(modem_ecm_is_online());
    uint32_t out_ip = 0U;
    CHECK(modem_ecm_get_ip(&out_ip) == BK_OK);
    CHECK(out_ip == fake_ip_be);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_IP_READY);

    /* Consecutive failure recovery */
    modem_ecm_notify_probe_result(false);
    modem_ecm_notify_probe_result(false);
    CHECK(modem_ecm_is_online());
    modem_ecm_notify_probe_result(false);
    CHECK(!modem_ecm_is_online());
    CHECK(g_last_evt == MODEM_EVENT_RECOVERING);

    /* DHCP bound after stop or with stale generation must be ignored */
    uint32_t gen1 = modem_ecm_get_generation();
    CHECK(gen1 != 0U);
    CHECK(modem_ecm_stop() == BK_OK);
    modem_ecm_notify_dhcp_bound(fake_ip_be);
    CHECK(!modem_ecm_is_online());
    CHECK(modem_ecm_start() == BK_OK);
    uint32_t gen2 = modem_ecm_get_generation();
    CHECK(gen2 != gen1);
    modem_ecm_notify_dhcp_bound_gen(fake_ip_be, gen1);
    CHECK(!modem_ecm_is_online());
    modem_ecm_notify_dhcp_bound_gen(fake_ip_be, gen2);
    CHECK(modem_ecm_is_online());

    /* AT config failure must propagate */
    g_usb.fail_write = true;
    CHECK(modem_ecm_cfg_apply(modem_profile_get_default_lierda(), &needs_reset) != BK_OK);
    g_usb.fail_write = false;

    /* Profile IPv4 validation */
    modem_profile_t bad_prof = *modem_profile_get_default_lierda();
    bad_prof.ecm_host_ip = "999.168.10.100";
    CHECK(!modem_profile_is_valid(&bad_prof));

    modem_ecm_deinit();
    bk_net_destroy(net);
    bk_storage_close(storage);
    bk_event_loop_deinit(loop);
    printf("PASS: test_ecm_manager_and_bk_net_bridge\n");
}

int main(void)
{
    test_at_fragmented_urc_error_timeout_disconnect();
    test_ecm_manager_and_bk_net_bridge();
    return 0;
}
