/* SPDX-License-Identifier: Apache-2.0 */
#include "modem_ecm.h"
#include <stdio.h>
#include <string.h>

/* Lierda EC618 AT configuration commands (AT+ECPCFG / AT+ECNETCFG / AT+LRST)
 * typically reply within 200-800 ms, up to ~3 s when NVRAM is flushed. */
#define MODEM_CFG_TIMEOUT_MS 5000U

static bk_err_t map_at_err(int ret)
{
    switch (ret) {
    case -2:
        return BK_ERR_TIMEOUT;
    case -3:
        return BK_ERR_INVALID_STATE;
    default:
        return BK_ERR_IO;
    }
}

static int field_digit(const char *resp, const char *key)
{
    const char *p = strstr(resp, key);
    if (p == NULL) {
        return -1;
    }
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '"' || *p == ',') {
        p++;
    }
    if (*p < '0' || *p > '9' || (p[1] >= '0' && p[1] <= '9')) {
        return -1;
    }
    return *p - '0';
}

static bool nat_is_nic(const char *resp, const char *host_ip)
{
    char pat1[64];
    char pat2[64];
    const char *p = strstr(resp, "\"nat\"");
    if (p == NULL || host_ip == NULL) {
        return false;
    }
    if (snprintf(pat1, sizeof(pat1), ",1,\"%s\"", host_ip) >= (int)sizeof(pat1) ||
        snprintf(pat2, sizeof(pat2), ",1, \"%s\"", host_ip) >= (int)sizeof(pat2)) {
        return false;
    }
    return strstr(p, pat1) != NULL || strstr(p, pat2) != NULL;
}

bk_err_t modem_ecm_cfg_apply(const modem_profile_t *profile, bool *out_needs_reset)
{
    char resp[MODEM_AT_RESP_MAX];
    char cmd[128];
    bool restart = false;
    int ret = -2;

    if (out_needs_reset != NULL) {
        *out_needs_reset = false;
    }
    if (!modem_profile_is_valid(profile)) {
        return BK_ERR_INVALID_ARG;
    }

    for (int i = 0; i < 8; i++) {
        if (!modem_at_is_online()) {
            return BK_ERR_INVALID_STATE;
        }
        ret = modem_at_request("AT", resp, sizeof(resp), 1000U);
        if (ret == 0) {
            break;
        }
    }
    if (ret != 0) {
        return map_at_err(ret);
    }

    ret = modem_at_request("AT+ECPCFG?", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
    if (ret != 0) {
        return map_at_err(ret);
    }
    if (strstr(resp, "+ECPCFG:") == NULL) {
        return BK_ERR_CORRUPTED;
    }
    {
        int usb_ctrl = field_digit(resp, "\"usbCtrl\"");
        int usb_net = field_digit(resp, "\"usbNet\"");
        if (usb_ctrl >= 0 && usb_ctrl != 0) {
            ret = modem_at_request("AT+ECPCFG=\"usbCtrl\",0", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
            if (ret != 0) {
                return map_at_err(ret);
            }
            restart = true;
        }
        if (usb_net >= 0 && usb_net != 1) {
            ret = modem_at_request("AT+ECPCFG=\"usbNet\",1", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
            if (ret != 0) {
                return map_at_err(ret);
            }
            restart = true;
        }
    }

    ret = modem_at_request("AT+ECNETCFG?", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
    if (ret != 0) {
        return map_at_err(ret);
    }
    if (strstr(resp, "\"nat\"") == NULL) {
        return BK_ERR_CORRUPTED;
    }
    if (!nat_is_nic(resp, profile->ecm_host_ip)) {
        int n = snprintf(cmd, sizeof(cmd), "AT+ECNETCFG=\"nat\",1,\"%s\"",
                         profile->ecm_host_ip != NULL ? profile->ecm_host_ip : "192.168.10.100");
        if (n < 0 || (size_t)n >= sizeof(cmd)) {
            return BK_ERR_INVALID_ARG;
        }
        ret = modem_at_request(cmd, resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
        if (ret != 0) {
            return map_at_err(ret);
        }
        restart = true;
    }

    ret = modem_at_request("AT+CGDCONT?", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
    if (ret != 0) {
        return map_at_err(ret);
    }
    if (strstr(resp, "+CGDCONT:") == NULL) {
        return BK_ERR_CORRUPTED;
    }
    if (strstr(resp, "+CGDCONT: 1,") == NULL) {
        ret = modem_at_request("AT+CGDCONT=1,\"IP\"", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
        if (ret != 0) {
            return map_at_err(ret);
        }
    }

    ret = modem_at_request("AT+ECNETDEVCTL?", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
    if (ret != 0) {
        return map_at_err(ret);
    }
    if (strstr(resp, "+ECNETDEVCTL:") == NULL) {
        return BK_ERR_CORRUPTED;
    }
    if (strstr(resp, "+ECNETDEVCTL: 3,1,1") == NULL) {
        ret = modem_at_request("AT+ECNETDEVCTL=3,1,1", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
        if (ret != 0) {
            return map_at_err(ret);
        }
    }

    if (out_needs_reset != NULL) {
        *out_needs_reset = restart;
    }
    if (restart) {
        if (!modem_at_is_online()) {
            return BK_ERR_INVALID_STATE;
        }
        ret = modem_at_request("AT+LRST", resp, sizeof(resp), MODEM_CFG_TIMEOUT_MS);
        if (ret != 0) {
            return map_at_err(ret);
        }
    }
    return BK_OK;
}
