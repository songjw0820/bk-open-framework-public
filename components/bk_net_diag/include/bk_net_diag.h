/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_BK_NET_DIAG_H
#define BK_OPEN_FRAMEWORK_BK_NET_DIAG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "bk_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BK_NET_DIAG_DEFAULT_CHECK_HOST  "www.qq.com"
#define BK_NET_DIAG_DEFAULT_CHECK_PORT  80U
#define BK_NET_DIAG_DEFAULT_CHECK_PATH  "/"

#define BK_NET_DIAG_DEFAULT_DL_HOST     "mirrors.ustc.edu.cn"
#define BK_NET_DIAG_DEFAULT_DL_PORT     80U
#define BK_NET_DIAG_DEFAULT_DL_PATH     "/ros/ubuntu/db/references.db"
#define BK_NET_DIAG_DEFAULT_DL_MS       10000U

typedef struct {
    const char *host;           /* NULL -> BK_NET_DIAG_DEFAULT_CHECK_HOST */
    uint16_t port;              /* 0    -> BK_NET_DIAG_DEFAULT_CHECK_PORT */
    const char *path;           /* NULL -> BK_NET_DIAG_DEFAULT_CHECK_PATH */
    uint32_t timeout_ms;        /* 0    -> 10000 ms */
} bk_net_diag_check_cfg_t;

typedef struct {
    char resolved_ip[40];
    int http_status;
    uint32_t dns_ms;
    uint32_t connect_ms;
    uint32_t total_ms;
    char status_line[80];
} bk_net_diag_check_result_t;

typedef void (*bk_net_diag_dl_progress_cb_t)(uint32_t sec_index,
                                             uint32_t kbps,
                                             uint64_t total_bytes,
                                             void *user_ctx);

typedef struct {
    const char *host;           /* NULL -> BK_NET_DIAG_DEFAULT_DL_HOST */
    uint16_t port;              /* 0    -> BK_NET_DIAG_DEFAULT_DL_PORT */
    const char *path;           /* NULL -> BK_NET_DIAG_DEFAULT_DL_PATH */
    uint32_t duration_ms;       /* 0    -> BK_NET_DIAG_DEFAULT_DL_MS */
    uint32_t connect_timeout_ms;/* 0    -> 10000 ms */
    size_t rx_buf_size;         /* 0    -> 1460 bytes (clamped to 256..4096) */
    volatile bool *cancel_flag; /* Optional external abort flag */
    bk_net_diag_dl_progress_cb_t progress_cb;
    void *progress_ctx;
} bk_net_diag_dl_cfg_t;

typedef struct {
    char resolved_ip[40];
    int http_status;
    uint64_t total_bytes;
    uint32_t elapsed_ms;
    uint32_t avg_kbps;
    bool aborted;
} bk_net_diag_dl_result_t;

/* Pure protocol / rate helpers (no network I/O). */
int bk_net_diag_find_header_end(const char *buf, size_t len);
int bk_net_diag_parse_http_status(const char *hdr, size_t len);
uint32_t bk_net_diag_calc_kbps(uint64_t bytes, uint32_t elapsed_ms);

/**
 * @brief Perform a DNS + TCP + HTTP/1.0 GET connectivity probe.
 */
bk_err_t bk_net_diag_http_check(const bk_net_diag_check_cfg_t *cfg,
                                bk_net_diag_check_result_t *out_result);

/**
 * @brief Perform a timed HTTP/1.0 downlink throughput benchmark.
 */
bk_err_t bk_net_diag_http_dl_bench(const bk_net_diag_dl_cfg_t *cfg,
                                   bk_net_diag_dl_result_t *out_result);

/**
 * @brief Register target CLI commands: `netcheck` and `dltest`.
 *        No-op returning BK_OK on Host builds.
 */
bk_err_t bk_net_diag_cli_init(void);

#ifdef __cplusplus
}
#endif

#endif /* BK_OPEN_FRAMEWORK_BK_NET_DIAG_H */
