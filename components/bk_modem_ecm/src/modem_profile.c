/* SPDX-License-Identifier: Apache-2.0 */
#include "modem_profile.h"
#include <stddef.h>

static bool is_valid_ipv4(const char *ip)
{
    int octets = 0;
    const char *p = ip;

    if (ip == NULL || ip[0] == '\0') {
        return false;
    }
    while (*p != '\0') {
        int val = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10 + (*p - '0');
            digits++;
            if (digits > 3 || val > 255) {
                return false;
            }
            p++;
        }
        if (digits == 0) {
            return false;
        }
        octets++;
        if (*p == '.') {
            if (octets >= 4) {
                return false;
            }
            p++;
        } else if (*p != '\0') {
            return false;
        }
    }
    return octets == 4;
}

static const modem_profile_t s_lierda_default = {
    .name = "lierda_3505_0003",
    .vid = 0x3505U,
    .pid = 0x0003U,
    .at_interface_protocol = 0x03U,
    .vbus_gpio_id = 32U,
    .vbus_active_level = 1U,
    .cold_boot_wait_ms = 2000U,
    .hard_reset_off_ms = 500U,
    .enum_max_retries = 3U,
    .at_max_consecutive_timeouts = 3U,
    .ecm_host_ip = "192.168.10.100",
};

const modem_profile_t *modem_profile_get_default_lierda(void)
{
    return &s_lierda_default;
}

bool modem_profile_is_valid(const modem_profile_t *profile)
{
    if (profile == NULL || profile->name == NULL || profile->name[0] == '\0') {
        return false;
    }
    if (profile->vid == 0U || profile->pid == 0U) {
        return false;
    }
    if (profile->cold_boot_wait_ms < 500U || profile->cold_boot_wait_ms > 10000U) {
        return false;
    }
    if (profile->hard_reset_off_ms < 100U || profile->hard_reset_off_ms > 5000U) {
        return false;
    }
    if (profile->enum_max_retries == 0U) {
        return false;
    }
    if (profile->ecm_host_ip != NULL && !is_valid_ipv4(profile->ecm_host_ip)) {
        return false;
    }
    return true;
}
