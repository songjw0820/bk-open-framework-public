/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_BK_XIAOZHI_OTA_H
#define BK_OPEN_FRAMEWORK_BK_XIAOZHI_OTA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "bk_err.h"
#include "bk_of_net.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BK_XIAOZHI_OFFICIAL_OTA_URL "https://api.tenclass.net/xiaozhi/ota/"

typedef struct {
    const char *ota_url;      /* Defaults to BK_XIAOZHI_OFFICIAL_OTA_URL if NULL */
    bk_net_handle_t net;
    const char *device_id;    /* MAC string, e.g. "aa:bb:cc:dd:ee:ff" */
    const char *client_id;    /* UUID v4 string */
    const char *app_version;  /* e.g. "1.0.0" */
    const char *board_type;   /* e.g. "bk7259-robot" */
    const char *board_name;   /* e.g. "bk7259-robot" */
    uint32_t timeout_ms;      /* Default 8000ms if 0 */
} bk_xiaozhi_ota_config_t;

typedef struct {
    char websocket_url[256];
    char websocket_token[256];
    char activation_code[32];
    char activation_message[128];
    char firmware_version[32];
    uint64_t server_time_ms;
    bool has_websocket;
    bool has_activation;
} bk_xiaozhi_ota_result_t;

/*
 * Syncs UTC time via UDP SNTP (ntp.aliyun.com / pool.ntp.org), updates AON RTC
 * on BK7259, and notifies bk_net (bk_net_notify_sntp_synced).
 */
bk_err_t bk_xiaozhi_sync_time_sntp(bk_net_handle_t net, uint32_t timeout_ms);

/*
 * Parses the JSON body returned by POST /xiaozhi/ota/.
 */
bk_err_t bk_xiaozhi_ota_parse_response(const char *json,
                                       size_t len,
                                       bk_xiaozhi_ota_result_t *out);

/*
 * Accept a chunk only when both the input span and the output room can hold it.
 * All arithmetic is uint32_t so a 32-bit length cannot wrap past the check.
 * *copy is unchanged when the chunk is rejected.
 */
static inline int bk_xz_u32_chunk_copy(uint32_t pos,
                                        uint32_t chunk_sz,
                                        uint32_t in_len,
                                        uint32_t out_len,
                                        uint32_t out_cap,
                                        uint32_t *copy)
{
    if (copy == NULL || pos > in_len || chunk_sz > (in_len - pos)) {
        return -1;
    }
    if (out_cap < 2U || out_len > (out_cap - 1U) || chunk_sz > ((out_cap - 1U) - out_len)) {
        return -1;
    }
    *copy = chunk_sz;
    return 0;
}

/* Decode a whole HTTP chunked body, including the terminating 0-chunk. */
bk_err_t bk_xiaozhi_ota_decode_chunked_body(const char *in,
                                            size_t in_len,
                                            char *out,
                                            size_t out_cap,
                                            size_t *out_len);

typedef enum {
    BK_XZ_STEP_DONE = 0,
    BK_XZ_STEP_RETRY = 1,
    BK_XZ_STEP_FAIL = 2,
} bk_xz_step_result_t;

typedef bk_xz_step_result_t (*bk_xz_step_fn)(void *ctx);

/* Call step until it finishes, fails, or now_ms() reaches deadline_ms. */
bk_err_t bk_xz_retry_until(bk_xz_step_fn step,
                           void *ctx,
                           uint64_t deadline_ms,
                           uint64_t (*now_ms)(void));

/*
 * Performs HTTPS POST to Xiaozhi OTA endpoint with strict Root CA + SNI
 * verification (bk_net_require_tls_ready + mbedTLS MBEDTLS_SSL_VERIFY_REQUIRED).
 */
bk_err_t bk_xiaozhi_ota_check(const bk_xiaozhi_ota_config_t *cfg,
                              bk_xiaozhi_ota_result_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BK_OPEN_FRAMEWORK_BK_XIAOZHI_OTA_H */
