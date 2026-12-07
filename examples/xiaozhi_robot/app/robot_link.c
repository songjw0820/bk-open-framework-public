/* SPDX-License-Identifier: Apache-2.0 */
#include "robot_link.h"

#include <stdio.h>
#include <string.h>

#include "bk_port_mem.h"
#include "bk_port_os.h"

struct robot_link {
    bk_port_mutex_t mu;
    bool work_held;
    bool uplink_running;
    bool has_connect;
    robot_link_connect_req_t pending;
    void *ws;
    void *xz;
    char status[ROBOT_LINK_STATUS_LEN];
};

static size_t field_nlen(const char *text, size_t cap)
{
    size_t n = 0U;
    if (text == NULL) {
        return 0U;
    }
    while (n < cap && text[n] != '\0') {
        n++;
    }
    return n;
}

static bk_err_t link_lock(robot_link_t *link)
{
    if (link == NULL || link->mu == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    return bk_port_mutex_lock(link->mu, UINT32_MAX);
}

static void link_unlock(robot_link_t *link)
{
    if (link != NULL && link->mu != NULL) {
        (void)bk_port_mutex_unlock(link->mu);
    }
}

static bk_err_t copy_field(char *dst, size_t cap, const char *src, bool allow_empty)
{
    size_t n = field_nlen(src, cap);
    if (n == cap || src == NULL || (n == 0U && !allow_empty)) {
        return BK_ERR_INVALID_ARG;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
    return BK_OK;
}

bk_err_t robot_link_init(robot_link_t **out)
{
    if (out == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    robot_link_t *link = (robot_link_t *)bk_port_calloc(1, sizeof(*link), BK_MEM_CAP_DEFAULT, "robot_link");
    if (link == NULL) {
        return BK_ERR_NO_MEM;
    }
    if (bk_port_mutex_create(false, &link->mu) != BK_OK) {
        bk_port_free(link);
        return BK_ERR_NO_MEM;
    }
    memcpy(link->status, "BK7259 Robot | IDLE", sizeof("BK7259 Robot | IDLE"));
    *out = link;
    return BK_OK;
}

void robot_link_deinit(robot_link_t *link)
{
    if (link == NULL) {
        return;
    }
    bk_port_mutex_destroy(link->mu);
    link->mu = NULL;
    bk_port_free(link);
}

bk_err_t robot_link_acquire_work(robot_link_t *link)
{
    bk_err_t err = link_lock(link);
    if (err != BK_OK) {
        return err;
    }
    if (link->work_held) {
        link_unlock(link);
        return BK_ERR_INVALID_STATE;
    }
    link->work_held = true;
    link_unlock(link);
    return BK_OK;
}

void robot_link_release_work(robot_link_t *link)
{
    if (link_lock(link) != BK_OK) {
        return;
    }
    link->work_held = false;
    link_unlock(link);
}

void robot_link_set_uplink_running(robot_link_t *link, bool running)
{
    if (link_lock(link) != BK_OK) {
        return;
    }
    link->uplink_running = running;
    link_unlock(link);
}

bool robot_link_uplink_running(robot_link_t *link)
{
    if (link_lock(link) != BK_OK) {
        return false;
    }
    bool running = link->uplink_running;
    link_unlock(link);
    return running;
}

bk_err_t robot_link_submit_connect(robot_link_t *link, const robot_link_connect_req_t *req)
{
    if (req == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    bk_err_t err = link_lock(link);
    if (err != BK_OK) {
        return err;
    }
    if (link->has_connect) {
        link_unlock(link);
        return BK_ERR_INVALID_STATE;
    }
    robot_link_connect_req_t copy;
    memset(&copy, 0, sizeof(copy));
    err = copy_field(copy.uri, sizeof(copy.uri), req->uri, false);
    if (err == BK_OK) {
        err = copy_field(copy.token, sizeof(copy.token), req->token, true);
    }
    if (err == BK_OK) {
        err = copy_field(copy.device_id, sizeof(copy.device_id), req->device_id, true);
    }
    if (err == BK_OK) {
        err = copy_field(copy.client_id, sizeof(copy.client_id), req->client_id, true);
    }
    if (err != BK_OK) {
        link_unlock(link);
        return err;
    }
    copy.start_voice = req->start_voice;
    link->pending = copy;
    link->has_connect = true;
    link_unlock(link);
    return BK_OK;
}

bool robot_link_has_connect(robot_link_t *link)
{
    if (link_lock(link) != BK_OK) {
        return false;
    }
    bool pending = link->has_connect;
    link_unlock(link);
    return pending;
}

bool robot_link_take_connect(robot_link_t *link, robot_link_connect_req_t *out)
{
    if (out == NULL || link_lock(link) != BK_OK) {
        return false;
    }
    if (!link->has_connect) {
        link_unlock(link);
        return false;
    }
    *out = link->pending;
    memset(&link->pending, 0, sizeof(link->pending));
    link->has_connect = false;
    link_unlock(link);
    return true;
}

bk_err_t robot_link_exchange(robot_link_t *link, void *new_ws, void *new_xz, void **old_ws, void **old_xz)
{
    if (new_ws == NULL || new_xz == NULL || old_ws == NULL || old_xz == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    bk_err_t err = link_lock(link);
    if (err != BK_OK) {
        return err;
    }
    if (link->uplink_running) {
        link_unlock(link);
        return BK_ERR_INVALID_STATE;
    }
    *old_ws = link->ws;
    *old_xz = link->xz;
    link->ws = new_ws;
    link->xz = new_xz;
    link_unlock(link);
    return BK_OK;
}

void *robot_link_ws(robot_link_t *link)
{
    if (link_lock(link) != BK_OK) {
        return NULL;
    }
    void *ws = link->ws;
    link_unlock(link);
    return ws;
}

void *robot_link_xz(robot_link_t *link)
{
    if (link_lock(link) != BK_OK) {
        return NULL;
    }
    void *xz = link->xz;
    link_unlock(link);
    return xz;
}

bk_err_t robot_link_set_status(robot_link_t *link, const char *text)
{
    bk_err_t err = link_lock(link);
    if (err != BK_OK) {
        return err;
    }
    if (text == NULL) {
        text = "";
    }
    snprintf(link->status, sizeof(link->status), "%s", text);
    link_unlock(link);
    return BK_OK;
}

bk_err_t robot_link_copy_status(robot_link_t *link, char *out, size_t cap)
{
    if (out == NULL || cap == 0U) {
        return BK_ERR_INVALID_ARG;
    }
    bk_err_t err = link_lock(link);
    if (err != BK_OK) {
        return err;
    }
    size_t n = field_nlen(link->status, sizeof(link->status));
    if (n >= cap) {
        n = cap - 1U;
    }
    memcpy(out, link->status, n);
    out[n] = '\0';
    link_unlock(link);
    return BK_OK;
}
