/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file time.c
 * @brief Wall-clock implementation of esp_schedule_time_sync_ops_t.
 */

#include "esp_schedule.h"
#include "esp_schedule_esp_port.h"

#include <time.h>

#if CONFIG_ESP_SCHEDULE_ENABLE_SNTP && defined(__has_include)
#if __has_include("esp_sntp.h")
#define ESP_SCHEDULE_USE_SNTP 1
#include <esp_sntp.h>
#endif
#endif

static time_t esp_time_get(time_t *p_time)
{
    return time(p_time);
}

#if defined(ESP_SCHEDULE_USE_SNTP)
static void esp_time_sync_init(void)
{
    if (!esp_sntp_enabled()) {
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_init();
    }
}
#endif

const esp_schedule_time_sync_ops_t esp_schedule_esp_time_sync_ops = {
    .get_time = esp_time_get,
#if defined(ESP_SCHEDULE_USE_SNTP)
    .timesync_init = esp_time_sync_init,
#else
    .timesync_init = NULL,
#endif
};
