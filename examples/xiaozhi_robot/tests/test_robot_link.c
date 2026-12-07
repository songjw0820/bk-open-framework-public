/* SPDX-License-Identifier: Apache-2.0 */
#include "robot_link.h"

#include "../../../tests/host_check.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "bk_port_os.h"

static robot_link_t *g_link;

static void test_single_flight(void)
{
    robot_link_t *link = NULL;
    CHECK(robot_link_init(&link) == BK_OK);
    CHECK(robot_link_acquire_work(link) == BK_OK);
    CHECK(robot_link_acquire_work(link) == BK_ERR_INVALID_STATE);
    robot_link_release_work(link);
    CHECK(robot_link_acquire_work(link) == BK_OK);
    robot_link_release_work(link);
    robot_link_deinit(link);
}

static void test_pending_handoff(void)
{
    robot_link_t *link = NULL;
    CHECK(robot_link_init(&link) == BK_OK);
    CHECK(robot_link_acquire_work(link) == BK_OK);

    robot_link_connect_req_t req;
    memset(&req, 0, sizeof(req));
    memcpy(req.uri, "wss://example/xiaozhi", sizeof("wss://example/xiaozhi"));
    memcpy(req.token, "token-1", sizeof("token-1"));
    memcpy(req.device_id, "aa:bb:cc:dd:ee:ff", sizeof("aa:bb:cc:dd:ee:ff"));
    memcpy(req.client_id, "client-1", sizeof("client-1"));
    req.start_voice = true;
    CHECK(robot_link_submit_connect(link, &req) == BK_OK);
    CHECK(robot_link_has_connect(link));

    robot_link_connect_req_t again = req;
    CHECK(robot_link_submit_connect(link, &again) == BK_ERR_INVALID_STATE);

    robot_link_connect_req_t out;
    memset(&out, 0, sizeof(out));
    CHECK(robot_link_take_connect(link, &out));
    CHECK(strcmp(out.uri, req.uri) == 0);
    CHECK(strcmp(out.token, req.token) == 0);
    CHECK(strcmp(out.device_id, req.device_id) == 0);
    CHECK(strcmp(out.client_id, req.client_id) == 0);
    CHECK(out.start_voice);
    CHECK(!robot_link_has_connect(link));
    CHECK(!robot_link_take_connect(link, &out));

    memset(&req, 0, sizeof(req));
    memset(req.uri, 'u', sizeof(req.uri));
    CHECK(robot_link_submit_connect(link, &req) == BK_ERR_INVALID_ARG);

    memset(&req, 0, sizeof(req));
    CHECK(robot_link_submit_connect(link, &req) == BK_ERR_INVALID_ARG);

    robot_link_release_work(link);
    robot_link_deinit(link);
}

static void test_exchange_waits_for_uplink(void)
{
    robot_link_t *link = NULL;
    int old_mark = 1;
    int new_mark = 2;
    int newer_mark = 3;
    void *old_ws = &old_mark;
    void *old_xz = &old_mark;
    CHECK(robot_link_init(&link) == BK_OK);

    robot_link_set_uplink_running(link, true);
    CHECK(robot_link_exchange(link, &new_mark, &new_mark, &old_ws, &old_xz) == BK_ERR_INVALID_STATE);
    CHECK(old_ws == &old_mark);
    CHECK(old_xz == &old_mark);
    CHECK(robot_link_ws(link) == NULL);
    CHECK(robot_link_xz(link) == NULL);

    robot_link_set_uplink_running(link, false);
    old_ws = &old_mark;
    old_xz = &old_mark;
    CHECK(robot_link_exchange(link, &new_mark, &new_mark, &old_ws, &old_xz) == BK_OK);
    CHECK(old_ws == NULL);
    CHECK(old_xz == NULL);
    CHECK(robot_link_ws(link) == &new_mark);
    CHECK(robot_link_xz(link) == &new_mark);

    CHECK(robot_link_exchange(link, &newer_mark, &newer_mark, &old_ws, &old_xz) == BK_OK);
    CHECK(old_ws == &new_mark);
    CHECK(old_xz == &new_mark);
    CHECK(robot_link_ws(link) == &newer_mark);
    robot_link_deinit(link);
}

static void *status_writer(void *arg)
{
    const char *text = (const char *)arg;
    uint64_t end = bk_port_get_time_ms() + 200U;
    while (bk_port_get_time_ms() < end) {
        CHECK(robot_link_set_status(g_link, text) == BK_OK);
    }
    return NULL;
}

static void *status_reader(void *arg)
{
    (void)arg;
    char buf[ROBOT_LINK_STATUS_LEN];
    uint64_t end = bk_port_get_time_ms() + 200U;
    while (bk_port_get_time_ms() < end) {
        CHECK(robot_link_copy_status(g_link, buf, sizeof(buf)) == BK_OK);
        CHECK(buf[0] == 'A' || buf[0] == 'B');
        for (size_t i = 0; buf[i] != '\0'; i++) {
            CHECK(buf[i] == buf[0]);
        }
        CHECK(strlen(buf) == 80U);
    }
    return NULL;
}

static void test_status_stress(void)
{
    CHECK(robot_link_init(&g_link) == BK_OK);
    char initial[ROBOT_LINK_STATUS_LEN];
    CHECK(robot_link_copy_status(g_link, initial, sizeof(initial)) == BK_OK);
    CHECK(strcmp(initial, "BK7259 Robot | IDLE") == 0);
    CHECK(robot_link_set_status(g_link, NULL) == BK_OK);
    CHECK(robot_link_copy_status(g_link, initial, sizeof(initial)) == BK_OK);
    CHECK(initial[0] == '\0');

    char aaa[81];
    char bbb[81];
    memset(aaa, 'A', 80U);
    memset(bbb, 'B', 80U);
    aaa[80] = '\0';
    bbb[80] = '\0';
    CHECK(robot_link_set_status(g_link, aaa) == BK_OK);

    pthread_t wa;
    pthread_t wb;
    pthread_t rd;
    CHECK(pthread_create(&wa, NULL, status_writer, aaa) == 0);
    CHECK(pthread_create(&wb, NULL, status_writer, bbb) == 0);
    CHECK(pthread_create(&rd, NULL, status_reader, NULL) == 0);
    CHECK(pthread_join(wa, NULL) == 0);
    CHECK(pthread_join(wb, NULL) == 0);
    CHECK(pthread_join(rd, NULL) == 0);
    robot_link_deinit(g_link);
    g_link = NULL;
}

int main(void)
{
    test_single_flight();
    test_pending_handoff();
    test_exchange_waits_for_uplink();
    test_status_stress();
    printf("test_robot_link: all tests passed\n");
    return 0;
}
