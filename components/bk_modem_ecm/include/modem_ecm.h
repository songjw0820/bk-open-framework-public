/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_MODEM_ECM_H
#define BK_OPEN_FRAMEWORK_MODEM_ECM_H

#include <stdbool.h>
#include <stdint.h>
#include "bk_core_event.h"
#include "bk_err.h"
#include "bk_of_net.h"
#include "modem_at.h"
#include "modem_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BK_EVENT_FAMILY_MODEM 110

typedef enum {
    MODEM_EVENT_ENUMERATED = 1,
    MODEM_EVENT_AT_READY,
    MODEM_EVENT_DHCP_BOUND,
    MODEM_EVENT_ONLINE,
    MODEM_EVENT_OFFLINE,
    MODEM_EVENT_RECOVERING,
} modem_event_t;

typedef struct modem_signal {
    int rssi_raw;
    int ber;
    int rssi_dbm;
    bool valid;
} modem_signal_t;

typedef void (*modem_event_cb_t)(modem_event_t evt, void *user_ctx);

typedef struct {
    bk_event_loop_handle_t event_loop;
    bk_net_handle_t net_mgr;
    modem_event_cb_t event_cb;
    void *event_ctx;
    void (*vbus_set_fn)(uint8_t gpio_id, bool high, void *ctx);
    void *vbus_ctx;
} modem_ecm_hooks_t;

bk_err_t modem_ecm_init(const modem_profile_t *profile);
bk_err_t modem_ecm_configure_hooks(const modem_ecm_hooks_t *hooks);
bk_err_t modem_ecm_start(void);
bk_err_t modem_ecm_stop(void);
void modem_ecm_deinit(void);

bool modem_ecm_is_online(void);
bk_err_t modem_ecm_get_ip(uint32_t *ipv4_addr_be);
bk_err_t modem_ecm_get_signal(modem_signal_t *signal);

/* Lifecycle notifications from USB/DHCP/probe layers */
uint32_t modem_ecm_get_generation(void);
void modem_ecm_notify_enumerated(void);
void modem_ecm_notify_dhcp_bound(uint32_t ipv4_addr_be);
void modem_ecm_notify_dhcp_bound_gen(uint32_t ipv4_addr_be, uint32_t generation);
void modem_ecm_notify_link_lost(void);
void modem_ecm_notify_probe_result(bool ok);

/* Monitor & profile config helpers */
bk_err_t modem_ecm_cfg_apply(const modem_profile_t *profile, bool *out_needs_reset);
bk_err_t modem_monitor_poll_once(modem_signal_t *out_signal);

#ifdef __cplusplus
}
#endif

#endif /* BK_OPEN_FRAMEWORK_MODEM_ECM_H */
