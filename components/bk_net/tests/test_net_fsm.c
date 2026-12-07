/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_of_net.h"
#include "bk_port_mem.h"

#include "../../../tests/host_check.h"
#include <stdio.h>
#include <string.h>

static int flash_has_text(const uint8_t *flash, size_t n, const char *text)
{
    size_t nlen = strlen(text);
    if (nlen == 0U || n < nlen) {
        return 0;
    }
    for (size_t i = 0; i + nlen <= n; ++i) {
        if (memcmp(flash + i, text, nlen) == 0) {
            return 1;
        }
    }
    return 0;
}

static void test_multi_ap_mru_and_factory_reset_wipe(void)
{
    uint8_t flash_buf[8192];
    memset(flash_buf, 0, sizeof(flash_buf));
    bk_storage_config_t st_cfg = {
        .flash_sim_buf = flash_buf,
        .flash_sim_size = sizeof(flash_buf),
    };
    bk_storage_handle_t st = NULL;
    CHECK(bk_storage_open(&st_cfg, &st) == BK_OK);

    bk_event_loop_config_t ev_cfg = {
        .queue_depth = 16,
        .worker_stack_size = 4096,
        .worker_name = "net_evt",
    };
    bk_event_loop_handle_t loop = NULL;
    CHECK(bk_event_loop_create(&ev_cfg, &loop) == BK_OK);

    bk_net_config_t net_cfg = {
        .event_loop = loop,
        .storage = st,
        .sntp_timeout_ms = 5000,
    };
    bk_net_handle_t net = NULL;
    CHECK(bk_net_create(&net_cfg, &net) == BK_OK);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_UNPROVISIONED);

    /* Save 6 APs: table caps at 5 and keeps MRU at index 0 */
    for (int i = 1; i <= 6; ++i) {
        char ssid[16];
        char psk[16];
        snprintf(ssid, sizeof(ssid), "Office_AP_%d", i);
        snprintf(psk, sizeof(psk), "Pass_%d_Secret", i);
        CHECK(bk_net_save_credential(net, ssid, psk) == BK_OK);
    }
    CHECK(bk_net_get_saved_credential_count(net) == BK_NET_MAX_SAVED_APS);

    bk_net_credential_t mru = {0};
    CHECK(bk_net_get_credential_by_index(net, 0, &mru) == BK_OK);
    CHECK(strcmp(mru.ssid, "Office_AP_6") == 0);

    /* Factory reset drops the wifi namespace. A tombstone remains, so the
     * image is not all zeros; credential plaintext must still be absent. */
    CHECK(bk_net_factory_reset(net) == BK_OK);
    CHECK(bk_net_get_saved_credential_count(net) == 0U);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_UNPROVISIONED);
    for (int i = 1; i <= 6; ++i) {
        char ssid[16];
        char psk[16];
        snprintf(ssid, sizeof(ssid), "Office_AP_%d", i);
        snprintf(psk, sizeof(psk), "Pass_%d_Secret", i);
        CHECK(!flash_has_text(flash_buf, sizeof(flash_buf), ssid));
        CHECK(!flash_has_text(flash_buf, sizeof(flash_buf), psk));
    }

    bk_net_destroy(net);
    bk_event_loop_deinit(loop);
    bk_storage_close(st);
    st = NULL;
    CHECK(bk_storage_open(&st_cfg, &st) == BK_OK);
    uint8_t cred[64];
    size_t cred_len = sizeof(cred);
    CHECK(bk_storage_get_blob(st, "wifi", "cred_table", cred, &cred_len, NULL) == BK_ERR_NOT_FOUND);
    bk_storage_close(st);
}

static void test_fsm_backoff_and_sntp_tls_gate(void)
{
    bk_net_config_t net_cfg = {0};
    bk_net_handle_t net = NULL;
    CHECK(bk_net_create(&net_cfg, &net) == BK_OK);

    CHECK(bk_net_start_provisioning(net) == BK_OK);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_PROVISIONING);

    CHECK(bk_net_complete_provisioning(net, "RobotLab_5G", "wpa2_secret") == BK_OK);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_CONNECTING);

    /* DHCP bound -> IP_READY, but SNTP not yet synced -> TLS gate must reject */
    CHECK(bk_net_notify_dhcp_bound(net, 0xC0A80164U) == BK_OK);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_IP_READY);
    CHECK(bk_net_require_tls_ready(net, true, true) == BK_ERR_NET_TIME_UNSYNCED);

    /* SNTP synced -> TIME_SYNCED -> TLS gate passes ONLY when cert_chain & SNI are enabled */
    CHECK(bk_net_notify_sntp_synced(net, 1763080000ULL) == BK_OK);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_TIME_SYNCED);
    CHECK(bk_net_require_tls_ready(net, false, true) == BK_ERR_NET_TLS_VERIFY_FAILED);
    CHECK(bk_net_require_tls_ready(net, true, false) == BK_ERR_NET_TLS_VERIFY_FAILED);
    CHECK(bk_net_require_tls_ready(net, true, true) == BK_OK);

    /* SNTP timeout demotes state back to IP_READY */
    CHECK(bk_net_notify_sntp_timeout(net) == BK_ERR_NET_TIME_UNSYNCED);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_IP_READY);

    /* Disconnect exponential backoff progression: 1s..30s */
    uint32_t prev_b = 0;
    for (int i = 0; i < 6; ++i) {
        CHECK(bk_net_notify_link_lost(net, false) == BK_OK);
        CHECK(bk_net_get_state(net) == BK_NET_STATE_DISCONNECTED_BACKOFF);
        uint32_t b = bk_net_get_next_backoff_ms(net);
        CHECK(b >= BK_NET_BACKOFF_MIN_MS && b <= BK_NET_BACKOFF_MAX_MS);
        CHECK(b >= prev_b);
        prev_b = b;
    }

    /* Auth failure transitions to AUTH_FAILED */
    CHECK(bk_net_notify_link_lost(net, true) == BK_OK);
    CHECK(bk_net_get_state(net) == BK_NET_STATE_AUTH_FAILED);

    char announce[128] = {0};
    CHECK(bk_lan_format_announce("bk7259-dev-01", 0xC0A80164U, announce, sizeof(announce)) == BK_OK);
    CHECK(strstr(announce, "192.168.1.100") != NULL);

    char esc_announce[160] = {0};
    CHECK(bk_lan_format_announce("dev\"a\\b", 0xC0A80164U, esc_announce, sizeof(esc_announce)) == BK_OK);
    CHECK(strstr(esc_announce, "\"dev\\\"a\\\\b\"") != NULL);

    bk_net_destroy(net);
}

#include "bk_softap_prov.h"

static void test_softap_form_parser(void)
{
    char ssid[33] = {0};
    char psk[65] = {0};
    const char *form = "ssid=My+Home%20WiFi&password=p%40ss%2B123";
    CHECK(bk_softap_prov_parse_form(form, strlen(form), ssid, sizeof(ssid), psk, sizeof(psk)) == BK_OK);
    CHECK(strcmp(ssid, "My Home WiFi") == 0);
    CHECK(strcmp(psk, "p@ss+123") == 0);
    CHECK(bk_softap_prov_parse_form("password=abc", 12, ssid, sizeof(ssid), psk, sizeof(psk)) == BK_ERR_INVALID_ARG);
}

int main(void)
{
    bk_port_reset_mem_stats();
    test_multi_ap_mru_and_factory_reset_wipe();
    test_fsm_backoff_and_sntp_tls_gate();
    test_softap_form_parser();

    bk_port_mem_stats_t mstats;
    bk_port_get_mem_stats(&mstats);
    CHECK(mstats.current_allocated_bytes == 0U);
    CHECK(mstats.active_allocations == 0U);

    printf("PASS: test_net_fsm (MRU 5-AP storage, backoff 1s..30s, SNTP/TLS gate, factory reset wipe)\n");
    return 0;
}
