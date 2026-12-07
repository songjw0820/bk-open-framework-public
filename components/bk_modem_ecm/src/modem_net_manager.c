/* SPDX-License-Identifier: Apache-2.0 */
#include "modem_ecm.h"
#include "bk_port_os.h"
#include <string.h>

typedef struct {
    bool initialized;
    bool started;
    bool online;
    bool recovering;
    uint32_t generation;
    uint32_t ipv4_addr_be;
    uint32_t consecutive_failures;
    uint32_t recovery_count;
    modem_profile_t profile;
    modem_signal_t last_signal;
    modem_ecm_hooks_t hooks;
    bk_port_mutex_t lock;
} modem_mgr_state_t;

static modem_mgr_state_t s_mgr;

static void mgr_emit_event(modem_event_t evt)
{
    modem_event_cb_t cb = NULL;
    void *cb_ctx = NULL;
    bk_event_loop_handle_t loop = NULL;
    bk_net_handle_t net = NULL;
    uint32_t ip = 0U;

    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    cb = s_mgr.hooks.event_cb;
    cb_ctx = s_mgr.hooks.event_ctx;
    loop = s_mgr.hooks.event_loop;
    net = s_mgr.hooks.net_mgr;
    ip = s_mgr.ipv4_addr_be;
    bk_port_mutex_unlock(s_mgr.lock);

    if (cb != NULL) {
        cb(evt, cb_ctx);
    }
    if (loop != NULL) {
        uint32_t payload = ip;
        (void)bk_of_event_post(loop, BK_EVENT_FAMILY_MODEM, (int32_t)evt,
                            &payload, sizeof(payload), 0U);
    }
    if (net != NULL) {
        if (evt == MODEM_EVENT_DHCP_BOUND && ip != 0U) {
            (void)bk_net_notify_dhcp_bound(net, ip);
        } else if (evt == MODEM_EVENT_OFFLINE) {
            (void)bk_net_notify_link_lost(net, false);
        }
    }
}

static void mgr_set_vbus(bool high)
{
    if (s_mgr.hooks.vbus_set_fn != NULL) {
        bool level = (s_mgr.profile.vbus_active_level != 0U) ? high : !high;
        s_mgr.hooks.vbus_set_fn(s_mgr.profile.vbus_gpio_id, level, s_mgr.hooks.vbus_ctx);
    }
}

static void mgr_on_at_link(bool online, void *ctx)
{
    (void)ctx;
    if (online) {
        mgr_emit_event(MODEM_EVENT_AT_READY);
    } else {
        bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
        bool was_online = s_mgr.online;
        s_mgr.online = false;
        s_mgr.ipv4_addr_be = 0U;
        bk_port_mutex_unlock(s_mgr.lock);
        if (was_online) {
            mgr_emit_event(MODEM_EVENT_OFFLINE);
        }
    }
}

bk_err_t modem_ecm_init(const modem_profile_t *profile)
{
    const modem_profile_t *chosen = (profile != NULL) ? profile : modem_profile_get_default_lierda();
    if (!modem_profile_is_valid(chosen)) {
        return BK_ERR_INVALID_ARG;
    }

    if (s_mgr.initialized) {
        return BK_OK;
    }
    memset(&s_mgr, 0, sizeof(s_mgr));
    s_mgr.profile = *chosen;

    if (bk_port_mutex_create(false, &s_mgr.lock) != BK_OK) {
        return BK_ERR_NO_MEM;
    }
    if (modem_at_init(NULL, NULL) != BK_OK) {
        bk_port_mutex_destroy(s_mgr.lock);
        s_mgr.lock = NULL;
        return BK_ERR_NO_MEM;
    }
    modem_at_set_link_hook(mgr_on_at_link, NULL);
    s_mgr.initialized = true;
    return BK_OK;
}

bk_err_t modem_ecm_configure_hooks(const modem_ecm_hooks_t *hooks)
{
    if (!s_mgr.initialized || hooks == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    s_mgr.hooks = *hooks;
    bk_port_mutex_unlock(s_mgr.lock);
    return BK_OK;
}

bk_err_t modem_ecm_start(void)
{
    if (!s_mgr.initialized) {
        return BK_ERR_INVALID_STATE;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    s_mgr.generation++;
    s_mgr.started = true;
    s_mgr.recovering = false;
    s_mgr.consecutive_failures = 0U;
    bk_port_mutex_unlock(s_mgr.lock);

    /* Ensure clean VBUS power-on edge before USB host enumeration */
    mgr_set_vbus(false);
    mgr_set_vbus(true);
    return BK_OK;
}

bk_err_t modem_ecm_stop(void)
{
    if (!s_mgr.initialized) {
        return BK_ERR_INVALID_STATE;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    bool was_online = s_mgr.online;
    s_mgr.generation++;
    s_mgr.started = false;
    s_mgr.online = false;
    s_mgr.recovering = false;
    s_mgr.ipv4_addr_be = 0U;
    bk_port_mutex_unlock(s_mgr.lock);

    mgr_set_vbus(false);
    if (was_online) {
        mgr_emit_event(MODEM_EVENT_OFFLINE);
    }
    return BK_OK;
}

void modem_ecm_deinit(void)
{
    if (!s_mgr.initialized) {
        return;
    }
    (void)modem_ecm_stop();
    modem_at_set_link_hook(NULL, NULL);
    modem_at_deinit();
    s_mgr.initialized = false;
    if (s_mgr.lock != NULL) {
        bk_port_mutex_destroy(s_mgr.lock);
        s_mgr.lock = NULL;
    }
}

bool modem_ecm_is_online(void)
{
    if (!s_mgr.initialized) {
        return false;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    bool on = s_mgr.online;
    bk_port_mutex_unlock(s_mgr.lock);
    return on;
}

bk_err_t modem_ecm_get_ip(uint32_t *ipv4_addr_be)
{
    if (ipv4_addr_be == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (!s_mgr.initialized) {
        return BK_ERR_INVALID_STATE;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    uint32_t ip = s_mgr.ipv4_addr_be;
    bool on = s_mgr.online;
    bk_port_mutex_unlock(s_mgr.lock);

    if (!on || ip == 0U) {
        *ipv4_addr_be = 0U;
        return BK_ERR_INVALID_STATE;
    }
    *ipv4_addr_be = ip;
    return BK_OK;
}

bk_err_t modem_ecm_get_signal(modem_signal_t *signal)
{
    if (signal == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (!s_mgr.initialized) {
        return BK_ERR_INVALID_STATE;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    *signal = s_mgr.last_signal;
    bk_port_mutex_unlock(s_mgr.lock);
    return signal->valid ? BK_OK : BK_ERR_INVALID_STATE;
}

uint32_t modem_ecm_get_generation(void)
{
    if (!s_mgr.initialized) {
        return 0U;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    uint32_t gen = s_mgr.generation;
    bk_port_mutex_unlock(s_mgr.lock);
    return gen;
}

void modem_ecm_notify_enumerated(void)
{
    if (!s_mgr.initialized) {
        return;
    }
    mgr_emit_event(MODEM_EVENT_ENUMERATED);
}

void modem_ecm_notify_dhcp_bound_gen(uint32_t ipv4_addr_be, uint32_t generation)
{
    if (!s_mgr.initialized || ipv4_addr_be == 0U) {
        return;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    if (!s_mgr.started || (generation != 0U && s_mgr.generation != generation)) {
        bk_port_mutex_unlock(s_mgr.lock);
        return;
    }
    s_mgr.ipv4_addr_be = ipv4_addr_be;
    s_mgr.online = true;
    s_mgr.recovering = false;
    s_mgr.consecutive_failures = 0U;
    bk_port_mutex_unlock(s_mgr.lock);

    mgr_emit_event(MODEM_EVENT_DHCP_BOUND);
    mgr_emit_event(MODEM_EVENT_ONLINE);
}

void modem_ecm_notify_dhcp_bound(uint32_t ipv4_addr_be)
{
    modem_ecm_notify_dhcp_bound_gen(ipv4_addr_be, 0U);
}

void modem_ecm_notify_link_lost(void)
{
    if (!s_mgr.initialized) {
        return;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    bool was_online = s_mgr.online;
    bool should_recover = s_mgr.started && !s_mgr.recovering;
    s_mgr.online = false;
    s_mgr.ipv4_addr_be = 0U;
    if (should_recover) {
        s_mgr.recovering = true;
        s_mgr.recovery_count++;
    }
    bk_port_mutex_unlock(s_mgr.lock);

    if (was_online) {
        mgr_emit_event(MODEM_EVENT_OFFLINE);
    }
    if (should_recover) {
        mgr_emit_event(MODEM_EVENT_RECOVERING);
    }
}

void modem_ecm_notify_probe_result(bool ok)
{
    if (!s_mgr.initialized) {
        return;
    }
    bool trigger_recovery = false;
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    if (ok) {
        s_mgr.consecutive_failures = 0U;
    } else if (s_mgr.started) {
        s_mgr.consecutive_failures++;
        if (s_mgr.consecutive_failures >= s_mgr.profile.at_max_consecutive_timeouts &&
            !s_mgr.recovering) {
            s_mgr.recovering = true;
            s_mgr.online = false;
            s_mgr.ipv4_addr_be = 0U;
            s_mgr.recovery_count++;
            trigger_recovery = true;
        }
    }
    bk_port_mutex_unlock(s_mgr.lock);

    if (trigger_recovery) {
        mgr_emit_event(MODEM_EVENT_OFFLINE);
        mgr_emit_event(MODEM_EVENT_RECOVERING);
    }
}

void modem_ecm_internal_update_signal(const modem_signal_t *sig)
{
    if (!s_mgr.initialized || sig == NULL) {
        return;
    }
    bk_port_mutex_lock(s_mgr.lock, UINT32_MAX);
    s_mgr.last_signal = *sig;
    bk_port_mutex_unlock(s_mgr.lock);
}
