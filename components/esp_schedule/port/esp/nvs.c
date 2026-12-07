/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file nvs.c
 * @brief bk_esp_compat NVS implementation of esp_schedule_nvs_ops_t.
 */

#include "esp_schedule.h"
#include "esp_schedule_esp_port.h"

#include <stdint.h>
#include <string.h>
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "esp_schedule_nvs_port";

/*
 * bk_esp_compat's nvs.h does not provide nvs_entry_find / iterator APIs,
 * so we maintain a compact key index in the same NVS namespace under a
 * reserved key. Each schedule key is at most MAX_SCHEDULE_NAME_LEN (16) chars,
 * so 28 * 17 + 1 = 477 bytes fits comfortably within BK_STORAGE_MAX_VAL_LEN (512).
 */
#define ESP_SCHEDULE_NVS_INDEX_KEY "__schd_idx__"
#define ESP_SCHEDULE_NVS_MAX_KEYS  28

typedef struct {
    uint8_t count;
    char keys[ESP_SCHEDULE_NVS_MAX_KEYS][MAX_SCHEDULE_NAME_LEN + 1];
} esp_schedule_nvs_index_t;

static nvs_handle_t to_nvs_handle(esp_schedule_store_handle_t handle)
{
    return (nvs_handle_t)handle;
}

static esp_err_t index_load(nvs_handle_t handle, esp_schedule_nvs_index_t *idx)
{
    memset(idx, 0, sizeof(*idx));
    size_t len = sizeof(*idx);
    esp_err_t err = nvs_get_blob(handle, ESP_SCHEDULE_NVS_INDEX_KEY, idx, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        memset(idx, 0, sizeof(*idx));
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    if (len != sizeof(*idx) || idx->count > ESP_SCHEDULE_NVS_MAX_KEYS) {
        memset(idx, 0, sizeof(*idx));
    }
    return ESP_OK;
}

static esp_err_t index_save(nvs_handle_t handle, const esp_schedule_nvs_index_t *idx)
{
    if (idx->count == 0) {
        esp_err_t err = nvs_erase_key(handle, ESP_SCHEDULE_NVS_INDEX_KEY);
        return (err == ESP_ERR_NVS_NOT_FOUND) ? ESP_OK : err;
    }
    return nvs_set_blob(handle, ESP_SCHEDULE_NVS_INDEX_KEY, idx, sizeof(*idx));
}

static esp_err_t esp_nvs_open(const char *partition, const char *name_space, bool readonly,
                              esp_schedule_store_handle_t *p_handle)
{
    (void)partition;
    nvs_handle_t handle = NULL;
    esp_err_t err = nvs_open(name_space, readonly ? NVS_READONLY : NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    *p_handle = (esp_schedule_store_handle_t)handle;
    return ESP_OK;
}

static void esp_nvs_close(esp_schedule_store_handle_t handle)
{
    esp_err_t err = nvs_commit(to_nvs_handle(handle));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS commit failed with error %d", err);
    }
    nvs_close(to_nvs_handle(handle));
}

static esp_err_t esp_nvs_read(esp_schedule_store_handle_t handle, const char *key,
                              void *value, size_t *p_value_len)
{
    if (p_value_len == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (value == NULL) {
        uint8_t tmp[512];
        size_t len = sizeof(tmp);
        esp_err_t err = nvs_get_blob(to_nvs_handle(handle), key, tmp, &len);
        if (err == ESP_OK) {
            *p_value_len = len;
        }
        return err;
    }
    return nvs_get_blob(to_nvs_handle(handle), key, value, p_value_len);
}

static esp_err_t esp_nvs_write(esp_schedule_store_handle_t handle, const char *key,
                               const void *value, size_t value_len)
{
    nvs_handle_t h = to_nvs_handle(handle);

    esp_schedule_nvs_index_t idx;
    esp_err_t err = index_load(h, &idx);
    if (err != ESP_OK) {
        return err;
    }

    bool key_exists = false;
    for (uint8_t i = 0; i < idx.count; i++) {
        if (strcmp(idx.keys[i], key) == 0) {
            key_exists = true;
            break;
        }
    }
    if (!key_exists && idx.count >= ESP_SCHEDULE_NVS_MAX_KEYS) {
        ESP_LOGE(TAG, "Schedule NVS index full (max %d)", ESP_SCHEDULE_NVS_MAX_KEYS);
        return ESP_ERR_NO_MEM;
    }

    err = nvs_set_blob(h, key, value, value_len);
    if (err != ESP_OK) {
        return err;
    }
    if (key_exists) {
        return ESP_OK;
    }

    strncpy(idx.keys[idx.count], key, MAX_SCHEDULE_NAME_LEN);
    idx.keys[idx.count][MAX_SCHEDULE_NAME_LEN] = '\0';
    idx.count++;
    err = index_save(h, &idx);
    if (err != ESP_OK) {
        (void)nvs_erase_key(h, key);
    }
    return err;
}

static esp_err_t esp_nvs_erase(esp_schedule_store_handle_t handle, const char *key)
{
    nvs_handle_t h = to_nvs_handle(handle);
    if (key == NULL) {
        return nvs_erase_all(h);
    }

    esp_err_t err = nvs_erase_key(h, key);
    if (err != ESP_OK) {
        return err;
    }

    esp_schedule_nvs_index_t idx;
    err = index_load(h, &idx);
    if (err != ESP_OK) {
        return err;
    }
    for (uint8_t i = 0; i < idx.count; i++) {
        if (strcmp(idx.keys[i], key) == 0) {
            for (uint8_t j = i; j + 1 < idx.count; j++) {
                memcpy(idx.keys[j], idx.keys[j + 1], MAX_SCHEDULE_NAME_LEN + 1);
            }
            idx.count--;
            memset(idx.keys[idx.count], 0, MAX_SCHEDULE_NAME_LEN + 1);
            return index_save(h, &idx);
        }
    }
    return ESP_OK;
}

static esp_err_t esp_nvs_foreach_key(const char *partition, const char *name_space,
                                     esp_schedule_key_cb_t cb, void *ctx)
{
    (void)partition;
    nvs_handle_t h = NULL;
    esp_err_t err = nvs_open(name_space, NVS_READONLY, &h);
    if (err != ESP_OK) {
        return (err == ESP_ERR_NVS_NOT_FOUND) ? ESP_OK : err;
    }

    esp_schedule_nvs_index_t idx;
    err = index_load(h, &idx);
    nvs_close(h);
    if (err != ESP_OK) {
        return err;
    }

    for (uint8_t i = 0; i < idx.count; i++) {
        if (!cb(idx.keys[i], ctx)) {
            break;
        }
    }
    return ESP_OK;
}

const esp_schedule_nvs_ops_t esp_schedule_esp_nvs_ops = {
    .open = esp_nvs_open,
    .close = esp_nvs_close,
    .read = esp_nvs_read,
    .write = esp_nvs_write,
    .erase = esp_nvs_erase,
    .foreach_key = esp_nvs_foreach_key,
};
