/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_ROBOT_LINK_H
#define BK_OPEN_FRAMEWORK_ROBOT_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "bk_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROBOT_LINK_URI_LEN       256
#define ROBOT_LINK_TOKEN_LEN     256
#define ROBOT_LINK_DEVICE_ID_LEN 32
#define ROBOT_LINK_CLIENT_ID_LEN 64
#define ROBOT_LINK_STATUS_LEN    160

typedef struct robot_link robot_link_t;

typedef struct {
    char uri[ROBOT_LINK_URI_LEN];
    char token[ROBOT_LINK_TOKEN_LEN];
    char device_id[ROBOT_LINK_DEVICE_ID_LEN];
    char client_id[ROBOT_LINK_CLIENT_ID_LEN];
    bool start_voice;
} robot_link_connect_req_t;

bk_err_t robot_link_init(robot_link_t **out);
void robot_link_deinit(robot_link_t *link);

/* One connect/OTA worker at a time. A second acquire returns BK_ERR_INVALID_STATE. */
bk_err_t robot_link_acquire_work(robot_link_t *link);
void robot_link_release_work(robot_link_t *link);

void robot_link_set_uplink_running(robot_link_t *link, bool running);
bool robot_link_uplink_running(robot_link_t *link);

/* Copies the request. Rejects an empty URI, a field that does not fit, or a second pending request. */
bk_err_t robot_link_submit_connect(robot_link_t *link, const robot_link_connect_req_t *req);
bool robot_link_has_connect(robot_link_t *link);
bool robot_link_take_connect(robot_link_t *link, robot_link_connect_req_t *out);

/*
 * Publishes new_ws/new_xz and returns the previous pair. Does not free either pair.
 * Refuses, and leaves the published pair unchanged, while the uplink is running.
 */
bk_err_t robot_link_exchange(robot_link_t *link, void *new_ws, void *new_xz, void **old_ws, void **old_xz);
void *robot_link_ws(robot_link_t *link);
void *robot_link_xz(robot_link_t *link);

bk_err_t robot_link_set_status(robot_link_t *link, const char *text);
bk_err_t robot_link_copy_status(robot_link_t *link, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* BK_OPEN_FRAMEWORK_ROBOT_LINK_H */
