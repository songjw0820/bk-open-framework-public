/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file timer.c
 * @brief bk_esp_compat esp_timer + bk_port_os implementation of esp_schedule_timer_ops_t.
 */

#include "esp_schedule.h"
#include "esp_schedule_esp_port.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include "bk_port_os.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "esp_schedule_timer";

#define ESP_SCHEDULE_TIMER_POLL_MS 20U

typedef struct esp_schedule_timer_node {
    esp_timer_handle_t esp_timer;
    esp_schedule_timer_cb_t cb;
    void *priv_data;
    bool stepped;
    struct esp_schedule_timer_node *next;
} esp_schedule_timer_node_t;

static bk_port_mutex_t s_cb_mutex = NULL;
static bk_port_thread_t s_worker_thread = NULL;
static bool s_worker_stop = false;
static bool s_worker_exited = false;
static bool s_in_worker = false;
static esp_schedule_timer_node_t *s_timers = NULL;

static bool ensure_mutex(void)
{
    if (s_cb_mutex != NULL) {
        return true;
    }
    return bk_port_mutex_create(true, &s_cb_mutex) == BK_OK;
}

static void timer_dispatch_cb(void *arg)
{
    esp_schedule_timer_node_t *node = (esp_schedule_timer_node_t *)arg;
    if (node != NULL && node->cb != NULL) {
        node->cb(node->priv_data);
    }
}

static void timer_worker_fn(void *arg)
{
    (void)arg;
    while (true) {
        bk_port_mutex_lock(s_cb_mutex, UINT32_MAX);
        if (s_worker_stop) {
            s_worker_exited = true;
            bk_port_mutex_unlock(s_cb_mutex);
            break;
        }

        s_in_worker = true;
        for (esp_schedule_timer_node_t *cur = s_timers; cur != NULL; cur = cur->next) {
            cur->stepped = false;
        }

        uint64_t now_us = (uint64_t)esp_timer_get_time();
        while (true) {
            esp_schedule_timer_node_t *target = NULL;
            for (esp_schedule_timer_node_t *cur = s_timers; cur != NULL; cur = cur->next) {
                if (!cur->stepped) {
                    target = cur;
                    break;
                }
            }
            if (target == NULL) {
                break;
            }
            target->stepped = true;
            bk_esp_timer_step_us(target->esp_timer, now_us);
        }
        s_in_worker = false;

        if (s_timers == NULL) {
            s_worker_exited = true;
            bk_port_mutex_unlock(s_cb_mutex);
            break;
        }
        bk_port_mutex_unlock(s_cb_mutex);

        bk_port_sleep_ms(ESP_SCHEDULE_TIMER_POLL_MS);
    }
}

static bool ensure_worker_running(void)
{
    if (s_worker_thread != NULL && s_worker_exited) {
        bk_port_thread_t old_thread = s_worker_thread;
        s_worker_thread = NULL;
        s_worker_exited = false;
        bk_port_mutex_unlock(s_cb_mutex);
        bk_port_thread_join(old_thread);
        bk_port_mutex_lock(s_cb_mutex, UINT32_MAX);
    }
    if (s_worker_thread == NULL) {
        s_worker_stop = false;
        s_worker_exited = false;
        if (bk_port_thread_create("esp_schd_tmr", 4096U, timer_worker_fn, NULL, &s_worker_thread) != BK_OK) {
            ESP_LOGE(TAG, "Failed to create schedule timer worker thread");
            return false;
        }
    }
    return true;
}

static bool esp_timer_start_op(esp_schedule_timer_handle_t *p_timer_handle, uint32_t delay_seconds,
                               esp_schedule_timer_cb_t cb, void *priv_data)
{
    if (p_timer_handle == NULL || cb == NULL) {
        return false;
    }
    if (!ensure_mutex()) {
        return false;
    }

    bk_port_mutex_lock(s_cb_mutex, UINT32_MAX);

    esp_schedule_timer_node_t *node = (esp_schedule_timer_node_t *)(*p_timer_handle);
    if (node == NULL) {
        node = (esp_schedule_timer_node_t *)calloc(1, sizeof(*node));
        if (node == NULL) {
            bk_port_mutex_unlock(s_cb_mutex);
            return false;
        }
        node->cb = cb;
        node->priv_data = priv_data;

        esp_timer_create_args_t args = {
            .callback = timer_dispatch_cb,
            .arg = node,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "esp_schd",
            .skip_unhandled_events = true,
        };
        if (esp_timer_create(&args, &node->esp_timer) != ESP_OK) {
            free(node);
            bk_port_mutex_unlock(s_cb_mutex);
            return false;
        }
        node->next = s_timers;
        s_timers = node;
        *p_timer_handle = (esp_schedule_timer_handle_t)node;
    } else {
        node->cb = cb;
        node->priv_data = priv_data;
        if (esp_timer_is_active(node->esp_timer)) {
            esp_timer_stop(node->esp_timer);
        }
    }

    uint64_t timeout_us = delay_seconds > 0 ? ((uint64_t)delay_seconds * 1000000ULL) : 1000ULL;
    esp_err_t err = esp_timer_start_once(node->esp_timer, timeout_us);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start timer: %d", err);
        bk_port_mutex_unlock(s_cb_mutex);
        return false;
    }

    bool ok = ensure_worker_running();
    bk_port_mutex_unlock(s_cb_mutex);
    return ok;
}

static void esp_timer_stop_op(esp_schedule_timer_handle_t timer_handle)
{
    if (timer_handle == NULL || s_cb_mutex == NULL) {
        return;
    }
    bk_port_mutex_lock(s_cb_mutex, UINT32_MAX);
    esp_schedule_timer_node_t *node = (esp_schedule_timer_node_t *)timer_handle;
    if (esp_timer_is_active(node->esp_timer)) {
        esp_timer_stop(node->esp_timer);
    }
    bk_port_mutex_unlock(s_cb_mutex);
}

static void esp_timer_cancel_op(esp_schedule_timer_handle_t *p_timer_handle)
{
    if (p_timer_handle == NULL || *p_timer_handle == NULL || s_cb_mutex == NULL) {
        return;
    }
    bk_port_mutex_lock(s_cb_mutex, UINT32_MAX);

    esp_schedule_timer_node_t *node = (esp_schedule_timer_node_t *)(*p_timer_handle);
    *p_timer_handle = NULL;

    if (esp_timer_is_active(node->esp_timer)) {
        esp_timer_stop(node->esp_timer);
    }
    esp_timer_delete(node->esp_timer);

    esp_schedule_timer_node_t **pp = &s_timers;
    while (*pp != NULL) {
        if (*pp == node) {
            *pp = node->next;
            break;
        }
        pp = &(*pp)->next;
    }
    free(node);

    bk_port_thread_t thread_to_join = NULL;
    if (s_timers == NULL && s_worker_thread != NULL && !s_in_worker) {
        s_worker_stop = true;
        thread_to_join = s_worker_thread;
        s_worker_thread = NULL;
        s_worker_exited = false;
    }

    bk_port_mutex_unlock(s_cb_mutex);

    if (thread_to_join != NULL) {
        bk_port_thread_join(thread_to_join);
    }
}

const esp_schedule_timer_ops_t esp_schedule_esp_timer_ops = {
    .start = esp_timer_start_op,
    .stop = esp_timer_stop_op,
    .cancel = esp_timer_cancel_op,
};
