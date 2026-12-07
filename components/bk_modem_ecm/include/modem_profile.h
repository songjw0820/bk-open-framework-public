/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_MODEM_PROFILE_H
#define BK_OPEN_FRAMEWORK_MODEM_PROFILE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct modem_profile {
    const char *name;
    uint16_t vid;
    uint16_t pid;
    uint8_t at_interface_protocol;
    uint8_t vbus_gpio_id;
    uint8_t vbus_active_level;
    uint32_t cold_boot_wait_ms;
    uint32_t hard_reset_off_ms;
    uint8_t enum_max_retries;
    uint8_t at_max_consecutive_timeouts;
    const char *ecm_host_ip;
} modem_profile_t;

const modem_profile_t *modem_profile_get_default_lierda(void);
bool modem_profile_is_valid(const modem_profile_t *profile);

#ifdef __cplusplus
}
#endif

#endif /* BK_OPEN_FRAMEWORK_MODEM_PROFILE_H */
