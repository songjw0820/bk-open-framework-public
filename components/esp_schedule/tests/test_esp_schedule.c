/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "../../../tests/host_check.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bk_port_os.h"
#include "bk_storage.h"
#include "esp_schedule.h"
#include "nvs.h"

typedef struct {
    volatile bool triggered;
    volatile bool timestamp_updated;
    esp_schedule_handle_t expected_handle;
    uint32_t magic;
} test_cb_ctx_t;

static void on_schedule_trigger(esp_schedule_handle_t handle, void *priv_data)
{
    test_cb_ctx_t *ctx = (test_cb_ctx_t *)priv_data;
    CHECK(ctx != NULL);
    CHECK(ctx->magic == 0xCAFEBABEU);
    CHECK(handle == ctx->expected_handle);
    ctx->triggered = true;
}

static void on_schedule_timestamp(esp_schedule_handle_t handle, uint32_t next_timestamp, void *priv_data)
{
    (void)handle;
    (void)next_timestamp;
    test_cb_ctx_t *ctx = (test_cb_ctx_t *)priv_data;
    if (ctx != NULL) {
        ctx->timestamp_updated = true;
    }
}

int main(void)
{
    uint8_t flash_buf[8192];
    memset(flash_buf, 0xFF, sizeof(flash_buf));

    bk_storage_config_t scfg = {
        .flash_sim_buf = flash_buf,
        .flash_sim_size = sizeof(flash_buf),
    };
    bk_storage_handle_t store = NULL;
    CHECK(bk_storage_open(&scfg, &store) == BK_OK);
    bk_esp_nvs_bind_storage(store);

    /* 1. Initial boot: no schedules in NVS */
    uint8_t count = 0;
    esp_schedule_handle_t *restored = esp_schedule_init(true, NULL, &count);
    CHECK(restored == NULL);
    CHECK(count == 0);

    /* 2. Create a 1-second relative schedule, enable it, and verify trigger callback */
    test_cb_ctx_t ctx = {
        .triggered = false,
        .timestamp_updated = false,
        .expected_handle = NULL,
        .magic = 0xCAFEBABEU,
    };
    esp_schedule_config_t cfg = {0};
    strncpy(cfg.name, "rel_1s", sizeof(cfg.name) - 1U);
    cfg.trigger.type = ESP_SCHEDULE_TYPE_RELATIVE;
    cfg.trigger.relative_seconds = 1;
    cfg.trigger_cb = on_schedule_trigger;
    cfg.timestamp_cb = on_schedule_timestamp;
    cfg.priv_data = &ctx;

    esp_schedule_handle_t rel_handle = esp_schedule_create(&cfg);
    CHECK(rel_handle != NULL);
    ctx.expected_handle = rel_handle;

    esp_schedule_config_t readback = {0};
    CHECK(esp_schedule_get(rel_handle, &readback) == ESP_OK);
    CHECK(strcmp(readback.name, "rel_1s") == 0);
    CHECK(readback.trigger.type == ESP_SCHEDULE_TYPE_RELATIVE);
    CHECK(readback.trigger.relative_seconds == 1);

    CHECK(esp_schedule_enable(rel_handle) == ESP_OK);
    CHECK(ctx.timestamp_updated);

    for (int i = 0; i < 100 && !ctx.triggered; i++) {
        bk_port_sleep_ms(25U);
    }
    CHECK(ctx.triggered);

    /* Delete the one-shot relative schedule before persistence test */
    CHECK(esp_schedule_delete(rel_handle) == ESP_OK);

    /* 3. Create a recurring schedule and verify NVS persistence across storage reopen */
    esp_schedule_config_t daily_cfg = {0};
    strncpy(daily_cfg.name, "daily_noon", sizeof(daily_cfg.name) - 1U);
    daily_cfg.trigger.type = ESP_SCHEDULE_TYPE_DAYS_OF_WEEK;
    daily_cfg.trigger.hours = 12;
    daily_cfg.trigger.minutes = 30;
    daily_cfg.trigger.day.repeat_days = ESP_SCHEDULE_DAY_EVERYDAY;
    daily_cfg.trigger_cb = on_schedule_trigger;

    esp_schedule_handle_t daily_handle = esp_schedule_create(&daily_cfg);
    CHECK(daily_handle != NULL);
    CHECK(esp_schedule_delete(daily_handle) == ESP_OK);

    /* Recreate so it remains persisted, then simulate reboot by reopening bk_storage */
    daily_handle = esp_schedule_create(&daily_cfg);
    CHECK(daily_handle != NULL);

    /* Free in-memory handle without deleting from NVS? Re-init from reopened storage: */
    bk_storage_close(store);
    store = NULL;
    CHECK(bk_storage_open(&scfg, &store) == BK_OK);
    bk_esp_nvs_bind_storage(store);

    count = 0;
    restored = esp_schedule_init(true, NULL, &count);
    CHECK(restored != NULL);
    CHECK(count == 1);

    esp_schedule_config_t restored_cfg = {0};
    CHECK(esp_schedule_get(restored[0], &restored_cfg) == ESP_OK);
    CHECK(strcmp(restored_cfg.name, "daily_noon") == 0);
    CHECK(restored_cfg.trigger.type == ESP_SCHEDULE_TYPE_DAYS_OF_WEEK);
    CHECK(restored_cfg.trigger.hours == 12);
    CHECK(restored_cfg.trigger.minutes == 30);
    CHECK(restored_cfg.trigger.day.repeat_days == ESP_SCHEDULE_DAY_EVERYDAY);

    /* 4. Delete restored schedule and verify NVS is empty */
    CHECK(esp_schedule_delete(restored[0]) == ESP_OK);
    free(restored);
    free(daily_handle);

    count = 0;
    restored = esp_schedule_init(true, NULL, &count);
    CHECK(restored == NULL);
    CHECK(count == 0);

    bk_esp_nvs_bind_storage(NULL);
    bk_storage_close(store);

    printf("PASS: test_esp_schedule (create, NVS persistence, trigger callback, delete)\n");
    return 0;
}
