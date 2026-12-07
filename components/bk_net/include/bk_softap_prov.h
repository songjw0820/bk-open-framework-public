/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_BK_SOFTAP_PROV_H
#define BK_OPEN_FRAMEWORK_BK_SOFTAP_PROV_H

#include <stdbool.h>
#include <stddef.h>
#include "bk_err.h"
#include "bk_of_net.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*bk_softap_prov_done_cb_t)(const char *ssid, const char *password, void *user_ctx);

typedef struct {
    bk_net_handle_t net;
    const char *ap_ssid_prefix; /* Defaults to "Xiaozhi" -> "Xiaozhi-XXXX" */
    bk_softap_prov_done_cb_t on_configured;
    void *user_ctx;
} bk_softap_prov_config_t;

bk_err_t bk_softap_prov_parse_form(const char *body,
                                   size_t len,
                                   char *out_ssid,
                                   size_t ssid_cap,
                                   char *out_psk,
                                   size_t psk_cap);

bk_err_t bk_softap_prov_start(const bk_softap_prov_config_t *cfg,
                              char *out_ap_ssid,
                              size_t out_ap_ssid_cap,
                              char *out_ap_ip,
                              size_t out_ap_ip_cap);

void bk_softap_prov_stop(void);
bool bk_softap_prov_is_running(void);

#ifdef __cplusplus
}
#endif

#endif /* BK_OPEN_FRAMEWORK_BK_SOFTAP_PROV_H */
