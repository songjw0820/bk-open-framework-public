/* SPDX-License-Identifier: Apache-2.0 */
#include "modem_ecm.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

void modem_ecm_internal_update_signal(const modem_signal_t *sig);

bk_err_t modem_monitor_poll_once(modem_signal_t *out_signal)
{
    char resp[256];
    int ret;
    const char *p;
    long rssi = 99;
    long ber = 99;
    modem_signal_t sig;

    if (!modem_at_is_online()) {
        return BK_ERR_INVALID_STATE;
    }

    ret = modem_at_request("AT+CSQ", resp, sizeof(resp), 2000U);
    if (ret != 0) {
        modem_ecm_notify_probe_result(false);
        return (ret == -2) ? BK_ERR_TIMEOUT : BK_ERR_IO;
    }

    p = strstr(resp, "+CSQ:");
    if (p == NULL) {
        modem_ecm_notify_probe_result(false);
        return BK_ERR_CORRUPTED;
    }
    p += 5;
    while (*p == ' ') {
        p++;
    }
    {
        char *endptr = NULL;
        errno = 0;
        rssi = strtol(p, &endptr, 10);
        if (errno != 0 || endptr == p ||
            (*endptr != ',' && *endptr != '\0' && *endptr != '\r' && *endptr != '\n')) {
            modem_ecm_notify_probe_result(false);
            return BK_ERR_CORRUPTED;
        }
        if (*endptr == ',') {
            const char *ber_str = endptr + 1;
            char *ber_end = NULL;
            while (*ber_str == ' ') {
                ber_str++;
            }
            errno = 0;
            ber = strtol(ber_str, &ber_end, 10);
            if (errno != 0 || ber_end == ber_str ||
                (*ber_end != '\0' && *ber_end != '\r' && *ber_end != '\n' && *ber_end != ' ') ||
                ((ber < 0 || ber > 7) && ber != 99)) {
                modem_ecm_notify_probe_result(false);
                return BK_ERR_CORRUPTED;
            }
        }
    }

    memset(&sig, 0, sizeof(sig));
    sig.rssi_raw = (int)rssi;
    sig.ber = (int)ber;
    if (rssi >= 0 && rssi <= 31) {
        sig.rssi_dbm = -113 + (int)(2 * rssi);
        sig.valid = true;
    } else {
        sig.rssi_dbm = -120;
        sig.valid = false;
    }

    modem_ecm_internal_update_signal(&sig);
    modem_ecm_notify_probe_result(true);
    if (out_signal != NULL) {
        *out_signal = sig;
    }
    return BK_OK;
}
