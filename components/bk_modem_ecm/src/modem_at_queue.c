/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "modem_at.h"
#include "bk_port_os.h"

#ifdef BEKEN_PLATFORM
#include "FreeRTOS_POSIX.h"
#include <posix/pthread.h>
#else
#include <pthread.h>
#endif
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

int modem_at_execute_one(const char *cmd, char *resp, uint32_t resp_size, uint32_t timeout_ms);

typedef struct {
    char cmd[MODEM_AT_TX_MAX];
    char *resp;
    uint32_t resp_size;
    uint32_t timeout_ms;
    int result;
    bool done;
    pthread_mutex_t item_mtx;
    pthread_cond_t item_cond;
} at_queue_item_t;

static pthread_mutex_t s_q_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_q_cond = PTHREAD_COND_INITIALIZER;
static at_queue_item_t *s_queue[MODEM_AT_QUEUE_DEPTH];
static uint32_t s_q_head = 0U;
static uint32_t s_q_tail = 0U;
static uint32_t s_q_count = 0U;
static bool s_worker_running = false;
static bk_port_thread_t s_worker_thread = NULL;

static void at_worker_fn(void *arg)
{
    (void)arg;
    for (;;) {
        at_queue_item_t *item = NULL;

        pthread_mutex_lock(&s_q_mtx);
        while (s_worker_running && s_q_count == 0U) {
            pthread_cond_wait(&s_q_cond, &s_q_mtx);
        }
        if (!s_worker_running && s_q_count == 0U) {
            pthread_mutex_unlock(&s_q_mtx);
            break;
        }
        item = s_queue[s_q_head];
        s_queue[s_q_head] = NULL;
        s_q_head = (s_q_head + 1U) % MODEM_AT_QUEUE_DEPTH;
        s_q_count--;
        pthread_mutex_unlock(&s_q_mtx);

        if (item != NULL) {
            int rc = modem_at_execute_one(item->cmd, item->resp, item->resp_size, item->timeout_ms);
            pthread_mutex_lock(&item->item_mtx);
            item->result = rc;
            item->done = true;
            pthread_cond_signal(&item->item_cond);
            pthread_mutex_unlock(&item->item_mtx);
        }
    }
}

bk_err_t modem_at_queue_start(void)
{
    pthread_mutex_lock(&s_q_mtx);
    if (s_worker_running) {
        pthread_mutex_unlock(&s_q_mtx);
        return BK_OK;
    }
    s_q_head = 0U;
    s_q_tail = 0U;
    s_q_count = 0U;
    s_worker_running = true;
    pthread_mutex_unlock(&s_q_mtx);

    if (bk_port_thread_create("at_worker", 4096U, at_worker_fn, NULL, &s_worker_thread) != BK_OK) {
        pthread_mutex_lock(&s_q_mtx);
        s_worker_running = false;
        pthread_mutex_unlock(&s_q_mtx);
        return BK_ERR_NO_MEM;
    }
    return BK_OK;
}

void modem_at_queue_stop(void)
{
    pthread_mutex_lock(&s_q_mtx);
    if (!s_worker_running) {
        pthread_mutex_unlock(&s_q_mtx);
        return;
    }
    s_worker_running = false;
    pthread_cond_broadcast(&s_q_cond);
    pthread_mutex_unlock(&s_q_mtx);

    if (s_worker_thread != NULL) {
        bk_port_thread_join(s_worker_thread);
        s_worker_thread = NULL;
    }
}

int modem_at_queue_submit(const char *cmd, char *resp, uint32_t resp_size, uint32_t timeout_ms)
{
    size_t cmd_len;
    at_queue_item_t item;

    if (cmd == NULL || timeout_ms == 0U) {
        return -5;
    }
    cmd_len = strlen(cmd);
    if (cmd_len == 0U || cmd_len + 1U > sizeof(item.cmd)) {
        return -5;
    }

    memset(&item, 0, sizeof(item));
    memcpy(item.cmd, cmd, cmd_len + 1U);
    item.resp = resp;
    item.resp_size = resp_size;
    item.timeout_ms = timeout_ms;
    item.result = -3;
    item.done = false;
    pthread_mutex_init(&item.item_mtx, NULL);
    pthread_cond_init(&item.item_cond, NULL);

    pthread_mutex_lock(&s_q_mtx);
    if (!s_worker_running || s_q_count >= MODEM_AT_QUEUE_DEPTH) {
        pthread_mutex_unlock(&s_q_mtx);
        pthread_cond_destroy(&item.item_cond);
        pthread_mutex_destroy(&item.item_mtx);
        return -5;
    }
    s_queue[s_q_tail] = &item;
    s_q_tail = (s_q_tail + 1U) % MODEM_AT_QUEUE_DEPTH;
    s_q_count++;
    pthread_cond_signal(&s_q_cond);
    pthread_mutex_unlock(&s_q_mtx);

    pthread_mutex_lock(&item.item_mtx);
    while (!item.done) {
        pthread_cond_wait(&item.item_cond, &item.item_mtx);
    }
    pthread_mutex_unlock(&item.item_mtx);

    pthread_cond_destroy(&item.item_cond);
    pthread_mutex_destroy(&item.item_mtx);
    return item.result;
}
