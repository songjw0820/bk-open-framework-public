/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#ifdef BEKEN_PLATFORM
#include "FreeRTOS_POSIX.h"
#include <posix/pthread.h>
#include <posix/time.h>
#else
#include <pthread.h>
#include <time.h>
#endif
#include "modem_at.h"
#include "bk_port_os.h"

#include <errno.h>
#ifdef BEKEN_PLATFORM
#include <posix/errno.h>
#endif
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define MODEM_AT_DRAIN_MS 300U
#define MODEM_AT_WAIT_SLICE_MS 50U

/* Provided by usb_modem_at.c */
int usb_modem_at_write_raw(const uint8_t *data, uint32_t len, uint32_t timeout_ms);
bool usb_modem_at_transport_online(void);

/* Provided by modem_at_queue.c */
bk_err_t modem_at_queue_start(void);
void modem_at_queue_stop(void);
int modem_at_queue_submit(const char *cmd, char *resp, uint32_t resp_size, uint32_t timeout_ms);

enum {
    AT_STATE_IDLE = 0,
    AT_STATE_WAIT,
    AT_STATE_DRAIN,
};

enum {
    AT_RESULT_NONE = 0,
    AT_RESULT_OK,
    AT_RESULT_ERROR,
};

static uint8_t s_state = AT_STATE_IDLE;
static uint8_t s_result = AT_RESULT_NONE;

static bk_port_mutex_t s_state_lock = NULL;
static pthread_mutex_t s_wait_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_wait_cond = PTHREAD_COND_INITIALIZER;
static bool s_wait_signaled = false;
static bool s_at_initialized = false;

static modem_at_urc_cb_t s_urc_cb = NULL;
static void *s_urc_ctx = NULL;
static modem_at_link_cb_t s_link_hook = NULL;
static void *s_link_ctx = NULL;

static char s_line[MODEM_AT_LINE_MAX + 1U];
static uint32_t s_line_len = 0U;
static bool s_line_over = false;

static char s_cmd_buf[MODEM_AT_TX_MAX];
static char s_resp_buf[MODEM_AT_RESP_MAX];
static uint32_t s_resp_len = 0U;

static void at_signal_done(void)
{
    pthread_mutex_lock(&s_wait_mtx);
    s_wait_signaled = true;
    pthread_cond_signal(&s_wait_cond);
    pthread_mutex_unlock(&s_wait_mtx);
}

static void at_reset_done(void)
{
    pthread_mutex_lock(&s_wait_mtx);
    s_wait_signaled = false;
    pthread_mutex_unlock(&s_wait_mtx);
}

static bool at_wait_done(uint32_t timeout_ms)
{
    uint64_t deadline_ms = bk_port_get_time_ms() + (uint64_t)timeout_ms;

    pthread_mutex_lock(&s_wait_mtx);
    while (!s_wait_signaled) {
        struct timespec ts;
        uint64_t now_ms = bk_port_get_time_ms();
        uint64_t remaining_ms = deadline_ms > now_ms ? deadline_ms - now_ms : 0U;
        uint32_t slice_ms = remaining_ms > MODEM_AT_WAIT_SLICE_MS
                                ? MODEM_AT_WAIT_SLICE_MS
                                : (uint32_t)remaining_ms;

        if (slice_ms == 0U) {
            break;
        }
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += (time_t)(slice_ms / 1000U);
        ts.tv_nsec += (long)((slice_ms % 1000U) * 1000000L);
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        int rc = pthread_cond_timedwait(&s_wait_cond, &s_wait_mtx, &ts);
        if (rc == 0 || rc == ETIMEDOUT || rc == EINTR) {
            continue;
        }
        /* An invalid condition or deadline must not turn into a busy loop. */
        break;
    }
    bool ok = s_wait_signaled;
    s_wait_signaled = false;
    pthread_mutex_unlock(&s_wait_mtx);
    return ok;
}

static uint32_t at_remaining_ms(uint64_t deadline_ms)
{
    uint64_t now_ms = bk_port_get_time_ms();
    uint64_t remaining_ms = deadline_ms > now_ms ? deadline_ms - now_ms : 0U;

    return remaining_ms > UINT32_MAX ? UINT32_MAX : (uint32_t)remaining_ms;
}

static int at_classify(const char *line)
{
    if (strcmp(line, "OK") == 0) {
        return AT_RESULT_OK;
    }
    if (strcmp(line, "ERROR") == 0 ||
        strncmp(line, "+CME ERROR", 10) == 0 ||
        strncmp(line, "+CMS ERROR", 10) == 0) {
        return AT_RESULT_ERROR;
    }
    return AT_RESULT_NONE;
}

static void at_resp_append(const char *line)
{
    uint32_t len = (uint32_t)strlen(line);
    uint32_t need = len + (s_resp_len > 0U ? 2U : 0U);

    if (s_resp_len + need + 1U > sizeof(s_resp_buf)) {
        return;
    }
    if (s_resp_len > 0U) {
        s_resp_buf[s_resp_len++] = '\r';
        s_resp_buf[s_resp_len++] = '\n';
    }
    memcpy(&s_resp_buf[s_resp_len], line, len);
    s_resp_len += len;
    s_resp_buf[s_resp_len] = '\0';
}

static bool at_is_urc(const char *line)
{
    static const char *const queries[] = { "AT+CREG?", "AT+CGREG?", "AT+CEREG?" };
    static const char *const prefixes[] = { "+CREG:", "+CGREG:", "+CEREG:" };
    for (size_t i = 0; i < sizeof(queries) / sizeof(queries[0]); i++) {
        if (strncmp(line, prefixes[i], strlen(prefixes[i])) == 0) {
            return strcmp(s_cmd_buf, queries[i]) != 0;
        }
    }
    return strncmp(line, "+CGEV:", 6) == 0 ||
           strcmp(line, "RING") == 0 ||
           strcmp(line, "NO CARRIER") == 0;
}

static void at_on_line(const char *line)
{
    bool urc = false;
    int result = at_classify(line);
    modem_at_urc_cb_t urc_cb = NULL;
    void *urc_ctx = NULL;

    bk_port_mutex_lock(s_state_lock, UINT32_MAX);
    if (s_state == AT_STATE_IDLE || at_is_urc(line)) {
        urc = true;
        urc_cb = s_urc_cb;
        urc_ctx = s_urc_ctx;
    } else if (s_state == AT_STATE_DRAIN) {
        if (result != AT_RESULT_NONE) {
            at_signal_done();
        }
    } else if (s_result == AT_RESULT_NONE && strcmp(line, s_cmd_buf) != 0) {
        if (result != AT_RESULT_NONE) {
            if (result == AT_RESULT_ERROR) {
                at_resp_append(line);
            }
            s_result = (uint8_t)result;
            at_signal_done();
        } else {
            at_resp_append(line);
        }
    }
    bk_port_mutex_unlock(s_state_lock);

    if (urc && urc_cb != NULL) {
        urc_cb(line, urc_ctx);
    }
}

void modem_at_feed_rx_bytes(const uint8_t *data, uint32_t len)
{
    char line[MODEM_AT_LINE_MAX + 1U];
    if (!s_at_initialized || data == NULL || len == 0U) {
        return;
    }

    for (uint32_t i = 0; i < len; i++) {
        bool complete = false;
        char c = (char)data[i];

        bk_port_mutex_lock(s_state_lock, UINT32_MAX);
        if (c == '\r' || c == '\n') {
            if (!s_line_over && s_line_len > 0U) {
                memcpy(line, s_line, s_line_len);
                line[s_line_len] = '\0';
                complete = true;
            }
            s_line_len = 0U;
            s_line_over = false;
        } else if (s_line_len < MODEM_AT_LINE_MAX) {
            s_line[s_line_len++] = c;
        } else {
            s_line_over = true;
        }
        bk_port_mutex_unlock(s_state_lock);

        if (complete) {
            at_on_line(line);
        }
    }
}

void modem_at_notify_link(bool online)
{
    modem_at_link_cb_t hook = NULL;
    void *hook_ctx = NULL;

    if (!s_at_initialized) {
        return;
    }

    bk_port_mutex_lock(s_state_lock, UINT32_MAX);
    s_line_len = 0U;
    s_line_over = false;
    if (!online && s_state != AT_STATE_IDLE) {
        s_result = AT_RESULT_NONE;
        s_state = AT_STATE_IDLE;
        at_signal_done();
    }
    hook = s_link_hook;
    hook_ctx = s_link_ctx;
    bk_port_mutex_unlock(s_state_lock);

    if (hook != NULL) {
        hook(online, hook_ctx);
    }
}

void modem_at_set_link_hook(modem_at_link_cb_t hook, void *ctx)
{
    if (s_state_lock != NULL) {
        bk_port_mutex_lock(s_state_lock, UINT32_MAX);
    }
    s_link_hook = hook;
    s_link_ctx = ctx;
    if (s_state_lock != NULL) {
        bk_port_mutex_unlock(s_state_lock);
    }
}

bool modem_at_is_online(void)
{
    return usb_modem_at_transport_online();
}

bk_err_t modem_at_init(modem_at_urc_cb_t urc_cb, void *urc_ctx)
{
    if (s_at_initialized) {
        return BK_OK;
    }
    if (bk_port_mutex_create(false, &s_state_lock) != BK_OK) {
        return BK_ERR_NO_MEM;
    }
    s_urc_cb = urc_cb;
    s_urc_ctx = urc_ctx;
    s_state = AT_STATE_IDLE;
    s_result = AT_RESULT_NONE;
    s_line_len = 0U;
    s_line_over = false;
    s_resp_len = 0U;
    s_at_initialized = true;

    if (modem_at_queue_start() != BK_OK) {
        s_at_initialized = false;
        bk_port_mutex_destroy(s_state_lock);
        s_state_lock = NULL;
        return BK_ERR_NO_MEM;
    }
    return BK_OK;
}

void modem_at_deinit(void)
{
    if (!s_at_initialized) {
        return;
    }
    modem_at_notify_link(false);
    modem_at_queue_stop();

    s_at_initialized = false;
    if (s_state_lock != NULL) {
        bk_port_mutex_destroy(s_state_lock);
        s_state_lock = NULL;
    }
    s_urc_cb = NULL;
    s_urc_ctx = NULL;
    s_link_hook = NULL;
    s_link_ctx = NULL;
}

int modem_at_execute_one(const char *cmd, char *resp, uint32_t resp_size, uint32_t timeout_ms)
{
    char tx[MODEM_AT_TX_MAX];
    uint64_t deadline_ms;
    uint32_t remaining_ms;
    uint32_t cmd_len;
    int ret;
    int written;

    if (!s_at_initialized || cmd == NULL || timeout_ms == 0U) {
        return -5;
    }
    cmd_len = (uint32_t)strlen(cmd);
    if (cmd_len == 0U || cmd_len + 1U > sizeof(tx)) {
        return -5;
    }
    if (resp != NULL && resp_size > 0U) {
        resp[0] = '\0';
    }
    if (!usb_modem_at_transport_online()) {
        return -3;
    }
    deadline_ms = bk_port_get_time_ms() + (uint64_t)timeout_ms;

    bk_port_mutex_lock(s_state_lock, UINT32_MAX);
    at_reset_done();
    memcpy(tx, cmd, cmd_len);
    tx[cmd_len] = '\r';
    memcpy(s_cmd_buf, cmd, cmd_len + 1U);
    s_resp_len = 0U;
    s_resp_buf[0] = '\0';
    s_result = AT_RESULT_NONE;
    s_state = AT_STATE_WAIT;
    bk_port_mutex_unlock(s_state_lock);

    remaining_ms = at_remaining_ms(deadline_ms);
    if (remaining_ms == 0U) {
        bk_port_mutex_lock(s_state_lock, UINT32_MAX);
        s_state = AT_STATE_IDLE;
        bk_port_mutex_unlock(s_state_lock);
        return -2;
    }
    written = usb_modem_at_write_raw((const uint8_t *)tx, cmd_len + 1U, remaining_ms);
    if (written != (int)(cmd_len + 1U)) {
        ret = usb_modem_at_transport_online() ? -4 : -3;
        bk_port_mutex_lock(s_state_lock, UINT32_MAX);
        s_state = AT_STATE_IDLE;
        bk_port_mutex_unlock(s_state_lock);
        return ret;
    }

    remaining_ms = at_remaining_ms(deadline_ms);
    if (!at_wait_done(remaining_ms)) {
        bk_port_mutex_lock(s_state_lock, UINT32_MAX);
        if (s_result == AT_RESULT_NONE && s_state == AT_STATE_WAIT) {
            s_state = AT_STATE_DRAIN;
            bk_port_mutex_unlock(s_state_lock);
            (void)at_wait_done(MODEM_AT_DRAIN_MS);
            bk_port_mutex_lock(s_state_lock, UINT32_MAX);
            ret = (s_state == AT_STATE_IDLE) ? -3 : -2;
            s_state = AT_STATE_IDLE;
            bk_port_mutex_unlock(s_state_lock);
            return ret;
        }
    } else {
        bk_port_mutex_lock(s_state_lock, UINT32_MAX);
    }

    ret = (s_result == AT_RESULT_OK) ? 0 :
          (s_result == AT_RESULT_ERROR) ? -1 : -3;
    if ((ret == 0 || ret == -1) && resp != NULL && resp_size > 0U) {
        uint32_t n = (s_resp_len < resp_size - 1U) ? s_resp_len : (resp_size - 1U);
        memcpy(resp, s_resp_buf, n);
        resp[n] = '\0';
    }
    s_state = AT_STATE_IDLE;
    bk_port_mutex_unlock(s_state_lock);
    return ret;
}

int modem_at_request(const char *cmd, char *resp, uint32_t resp_size, uint32_t timeout_ms)
{
    if (!s_at_initialized || cmd == NULL || timeout_ms == 0U) {
        return -5;
    }
    return modem_at_queue_submit(cmd, resp, resp_size, timeout_ms);
}
