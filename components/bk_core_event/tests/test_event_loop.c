/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_core_event.h"
#include "bk_port_cache.h"
#include "bk_port_mem.h"
#include "bk_port_os.h"

#include "../../../tests/host_check.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static volatile int g_mu_held;
static volatile int g_mu_release;

static void hold_port_mutex(void *arg)
{
    bk_port_mutex_t mu = (bk_port_mutex_t)arg;
    CHECK(bk_port_mutex_lock(mu, UINT32_MAX) == BK_OK);
    g_mu_held = 1;
    while (!g_mu_release) {
        bk_port_sleep_ms(1U);
    }
    CHECK(bk_port_mutex_unlock(mu) == BK_OK);
}

static void expect_mutex_timeout(bool recursive)
{
    bk_port_mutex_t mu = NULL;
    bk_port_thread_t th = NULL;
    g_mu_held = 0;
    g_mu_release = 0;
    CHECK(bk_port_mutex_create(recursive, &mu) == BK_OK);
    CHECK(bk_port_thread_create("mu_hold", 0, hold_port_mutex, mu, &th) == BK_OK);
    while (!g_mu_held) {
        bk_port_sleep_ms(1U);
    }
    uint64_t t0 = bk_port_get_time_ms();
    bk_err_t rc = bk_port_mutex_lock(mu, 40U);
    uint64_t dt = bk_port_get_time_ms() - t0;
    g_mu_release = 1;
    CHECK(bk_port_thread_join(th) == BK_OK);
    bk_port_mutex_destroy(mu);
    CHECK(rc == BK_ERR_TIMEOUT);
    CHECK(dt >= 30U && dt < 500U);
}

typedef struct {
    int received_ids[32];
    int received_values[32];
    size_t count;
} test_collector_t;

static void on_test_event(const bk_event_msg_t *event, void *user_ctx)
{
    test_collector_t *col = (test_collector_t *)user_ctx;
    if (col->count < 32U) {
        col->received_ids[col->count] = event->event_id;
        int val = 0;
        if (event->payload != NULL && event->payload_len == sizeof(int)) {
            memcpy(&val, event->payload, sizeof(int));
        }
        col->received_values[col->count] = val;
        col->count++;
    }
}

static void test_port_mem_64b_alignment_and_cache_stats(void)
{
    bk_port_reset_mem_stats();
    bk_port_reset_cache_stats();

    for (size_t i = 1; i <= 16; ++i) {
        void *buf = bk_port_malloc(i * 73U, BK_MEM_CAP_PSRAM_CACHEABLE | BK_MEM_CAP_DMA_ALIGN64, "test_dma");
        CHECK(buf != NULL);
        CHECK(((uintptr_t)buf % BK_FRAME_QUEUE_ALIGN_BYTES) == 0U);
        CHECK(bk_port_dcache_clean(buf, i * 73U) == BK_OK);
        CHECK(bk_port_dcache_invalidate(buf, i * 73U) == BK_OK);
        bk_port_free(buf);
    }

    bk_port_mem_stats_t mstats;
    bk_port_get_mem_stats(&mstats);
    CHECK(mstats.current_allocated_bytes == 0U);
    CHECK(mstats.active_allocations == 0U);
    CHECK(mstats.total_allocations == 16U);

    bk_port_cache_stats_t cstats;
    bk_port_get_cache_stats(&cstats);
    CHECK(cstats.clean_count == 16U);
    CHECK(cstats.invalidate_count == 16U);
}

static void test_event_ordering_deepcopy_and_deinit(void)
{
    bk_port_reset_mem_stats();

    bk_event_loop_config_t cfg = {
        .queue_depth = 8,
        .worker_stack_size = 4096,
        .worker_name = "test_evt",
    };
    bk_event_loop_handle_t loop = NULL;
    CHECK(bk_event_loop_create(&cfg, &loop) == BK_OK);

    test_collector_t col = {0};
    uint32_t sub_id = 0;
    CHECK(bk_event_subscribe(loop, 10, BK_EVENT_ANY_ID, on_test_event, &col, &sub_id) == BK_OK);

    for (int i = 1; i <= 6; ++i) {
        int stack_payload = i * 100;
        CHECK(bk_of_event_post(loop, 10, i, &stack_payload, sizeof(stack_payload), 50) == BK_OK);
        /* Immediately overwrite stack_payload to prove deep-copy semantics */
        stack_payload = -9999;
    }

    /* Oversized payload must be rejected */
    uint8_t huge[BK_EVENT_MAX_PAYLOAD_SIZE + 1];
    memset(huge, 0xAA, sizeof(huge));
    CHECK(bk_of_event_post(loop, 10, 99, huge, sizeof(huge), 0) == BK_ERR_PAYLOAD_TOO_LARGE);

    CHECK(bk_event_loop_flush(loop, 1000) == BK_OK);
    CHECK(col.count == 6U);
    for (int i = 0; i < 6; ++i) {
        CHECK(col.received_ids[i] == i + 1);
        CHECK(col.received_values[i] == (i + 1) * 100);
    }

    CHECK(bk_event_unsubscribe(loop, sub_id) == BK_OK);
    CHECK(bk_event_loop_deinit(loop) == BK_OK);

    bk_port_mem_stats_t mstats;
    bk_port_get_mem_stats(&mstats);
    CHECK(mstats.current_allocated_bytes == 0U);
    CHECK(mstats.active_allocations == 0U);
}

typedef struct {
    bk_event_loop_handle_t loop;
    size_t hits;
    bk_err_t flush_err;
} many_sub_ctx_t;

static void many_sub_handler(const bk_event_msg_t *msg, void *ctx)
{
    (void)msg;
    many_sub_ctx_t *m = (many_sub_ctx_t *)ctx;
    m->hits++;
    if (m->flush_err == BK_OK) {
        m->flush_err = bk_event_loop_flush(m->loop, 10);
    }
}

static void test_many_subscribers_and_reentrant_flush(void)
{
    bk_port_reset_mem_stats();
    bk_event_loop_config_t cfg = {
        .queue_depth = 4,
        .worker_stack_size = 4096,
        .worker_name = "many_evt",
    };
    bk_event_loop_handle_t loop = NULL;
    CHECK(bk_event_loop_create(&cfg, &loop) == BK_OK);

    many_sub_ctx_t ctx = {.loop = loop, .hits = 0U, .flush_err = BK_OK};
    uint32_t ids[20] = {0};
    for (size_t i = 0; i < 20U; ++i) {
        CHECK(bk_event_subscribe(loop, 42, 1, many_sub_handler, &ctx, &ids[i]) == BK_OK);
    }
    int32_t val = 7;
    CHECK(bk_of_event_post(loop, 42, 1, &val, sizeof(val), 50) == BK_OK);
    CHECK(bk_event_loop_flush(loop, 1000) == BK_OK);
    CHECK(ctx.hits == 20U);
    CHECK(ctx.flush_err == BK_ERR_INVALID_STATE);

    for (size_t i = 0; i < 20U; ++i) {
        CHECK(bk_event_unsubscribe(loop, ids[i]) == BK_OK);
    }
    CHECK(bk_event_loop_deinit(loop) == BK_OK);

    bk_port_mem_stats_t mstats;
    bk_port_get_mem_stats(&mstats);
    CHECK(mstats.current_allocated_bytes == 0U);
    CHECK(mstats.active_allocations == 0U);
}

int main(void)
{
    expect_mutex_timeout(false);
    expect_mutex_timeout(true);
    test_port_mem_64b_alignment_and_cache_stats();
    test_event_ordering_deepcopy_and_deinit();
    test_many_subscribers_and_reentrant_flush();
    printf("PASS: test_event_loop (64B DMA alignment, cache stats, deep-copy, FIFO order, clean deinit)\n");
    return 0;
}
