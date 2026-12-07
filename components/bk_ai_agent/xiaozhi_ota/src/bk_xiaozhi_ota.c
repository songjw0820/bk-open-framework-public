/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_xiaozhi_ota.h"
#include "bk_xiaozhi_certs.h"
#include "bk_port_mem.h"
#include "bk_port_os.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(BK_OF_BUILDING_TARGET_BK7259)
#include <components/log.h>
#include <driver/aon_rtc.h>
#define OTA_LOGI(fmt, ...) BK_LOGI(TAG, fmt "\r\n", ##__VA_ARGS__)
#define OTA_LOGE(fmt, ...) BK_LOGE(TAG, fmt "\r\n", ##__VA_ARGS__)
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#define TAG "xz_ota"

static const char *find_subobj_bounds(const char *json,
                                      size_t len,
                                      const char *obj_key,
                                      size_t *out_sub_len)
{
    char pat[64];
    int plen = snprintf(pat, sizeof(pat), "\"%s\"", obj_key);
    if (plen <= 0 || (size_t)plen >= sizeof(pat)) {
        return NULL;
    }

    const char *end = json + len;
    const char *p = json;
    while (p < end) {
        const char *hit = NULL;
        for (const char *q = p; q + (size_t)plen <= end; q++) {
            if (memcmp(q, pat, (size_t)plen) == 0) {
                hit = q;
                break;
            }
        }
        if (hit == NULL) {
            return NULL;
        }
        const char *c = hit + plen;
        while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) {
            c++;
        }
        if (c < end && *c == ':') {
            c++;
            while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) {
                c++;
            }
            if (c < end && *c == '{') {
                int depth = 0;
                bool in_str = false;
                bool esc = false;
                const char *s = c;
                for (; c < end; c++) {
                    char ch = *c;
                    if (in_str) {
                        if (esc) {
                            esc = false;
                        } else if (ch == '\\') {
                            esc = true;
                        } else if (ch == '"') {
                            in_str = false;
                        }
                    } else {
                        if (ch == '"') {
                            in_str = true;
                        } else if (ch == '{') {
                            depth++;
                        } else if (ch == '}') {
                            depth--;
                            if (depth == 0) {
                                *out_sub_len = (size_t)((c + 1) - s);
                                return s;
                            }
                        }
                    }
                }
                return NULL;
            }
        }
        p = hit + plen;
    }
    return NULL;
}

static bool extract_json_str(const char *json,
                             size_t len,
                             const char *key,
                             char *out,
                             size_t out_cap)
{
    if (json == NULL || key == NULL || out == NULL || out_cap == 0U) {
        return false;
    }
    char pat[64];
    int plen = snprintf(pat, sizeof(pat), "\"%s\"", key);
    if (plen <= 0 || (size_t)plen >= sizeof(pat)) {
        return false;
    }
    const char *end = json + len;
    const char *p = json;
    while (p < end) {
        const char *hit = NULL;
        for (const char *q = p; q + (size_t)plen <= end; q++) {
            if (memcmp(q, pat, (size_t)plen) == 0) {
                hit = q;
                break;
            }
        }
        if (hit == NULL) {
            return false;
        }
        const char *c = hit + plen;
        while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) {
            c++;
        }
        if (c < end && *c == ':') {
            c++;
            while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) {
                c++;
            }
            if (c < end && *c == '"') {
                c++;
                size_t oi = 0U;
                bool esc = false;
                while (c < end) {
                    char ch = *c++;
                    if (esc) {
                        if (oi + 1U < out_cap) {
                            out[oi++] = ch;
                        }
                        esc = false;
                    } else if (ch == '\\') {
                        esc = true;
                    } else if (ch == '"') {
                        out[oi] = '\0';
                        return true;
                    } else if (oi + 1U < out_cap) {
                        out[oi++] = ch;
                    }
                }
                return false;
            }
        }
        p = hit + plen;
    }
    return false;
}

static bool extract_json_u64(const char *json,
                             size_t len,
                             const char *key,
                             uint64_t *out_val)
{
    char pat[64];
    int plen = snprintf(pat, sizeof(pat), "\"%s\"", key);
    if (plen <= 0 || (size_t)plen >= sizeof(pat)) {
        return false;
    }
    const char *end = json + len;
    const char *p = json;
    while (p < end) {
        const char *hit = NULL;
        for (const char *q = p; q + (size_t)plen <= end; q++) {
            if (memcmp(q, pat, (size_t)plen) == 0) {
                hit = q;
                break;
            }
        }
        if (hit == NULL) {
            return false;
        }
        const char *c = hit + plen;
        while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) {
            c++;
        }
        if (c < end && *c == ':') {
            c++;
            while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) {
                c++;
            }
            if (c < end && isdigit((unsigned char)*c)) {
                uint64_t val = 0ULL;
                while (c < end && isdigit((unsigned char)*c)) {
                    val = val * 10ULL + (uint64_t)(*c - '0');
                    c++;
                }
                *out_val = val;
                return true;
            }
        }
        p = hit + plen;
    }
    return false;
}

bk_err_t bk_xiaozhi_ota_parse_response(const char *json,
                                       size_t len,
                                       bk_xiaozhi_ota_result_t *out)
{
    if (json == NULL || len == 0U || out == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    size_t ws_len = 0U;
    const char *ws_obj = find_subobj_bounds(json, len, "websocket", &ws_len);
    if (ws_obj != NULL) {
        bool has_url = extract_json_str(ws_obj, ws_len, "url", out->websocket_url, sizeof(out->websocket_url));
        (void)extract_json_str(ws_obj, ws_len, "token", out->websocket_token, sizeof(out->websocket_token));
        out->has_websocket = has_url && (out->websocket_url[0] != '\0');
    }

    size_t act_len = 0U;
    const char *act_obj = find_subobj_bounds(json, len, "activation", &act_len);
    if (act_obj != NULL) {
        bool has_code = extract_json_str(act_obj, act_len, "code", out->activation_code, sizeof(out->activation_code));
        (void)extract_json_str(act_obj, act_len, "message", out->activation_message, sizeof(out->activation_message));
        out->has_activation = has_code && (out->activation_code[0] != '\0');
    }

    size_t fw_len = 0U;
    const char *fw_obj = find_subobj_bounds(json, len, "firmware", &fw_len);
    if (fw_obj != NULL) {
        (void)extract_json_str(fw_obj, fw_len, "version", out->firmware_version, sizeof(out->firmware_version));
    }

    size_t st_len = 0U;
    const char *st_obj = find_subobj_bounds(json, len, "server_time", &st_len);
    if (st_obj != NULL) {
        (void)extract_json_u64(st_obj, st_len, "timestamp", &out->server_time_ms);
    }

    if (!out->has_websocket && !out->has_activation) {
        return BK_ERR_INVALID_STATE;
    }
    return BK_OK;
}

static int is_hex_digit(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int parse_chunk_size(const char *line, const char *line_end, uint32_t *out_sz)
{
    if (line == NULL || line_end == NULL || out_sz == NULL || line >= line_end) {
        return -1;
    }
    if (!is_hex_digit(*line)) {
        return -1;
    }
    errno = 0;
    char *end = NULL;
    unsigned long raw = strtoul(line, &end, 16);
    if (end == line || end == NULL) {
        return -1;
    }
    if (errno == ERANGE || raw > UINT32_MAX) {
        return -1;
    }
    const char *p = end;
    while (p < line_end && (*p == ' ' || *p == '\t')) {
        p++;
    }
    if (p < line_end && *p == ';') {
        p = line_end;
    }
    if (p != line_end) {
        return -1;
    }
    *out_sz = (uint32_t)raw;
    return 0;
}

bk_err_t bk_xiaozhi_ota_decode_chunked_body(const char *in,
                                            size_t in_len,
                                            char *out,
                                            size_t out_cap,
                                            size_t *out_len)
{
    if (in == NULL || out == NULL || out_len == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    if (in_len > UINT32_MAX || out_cap > UINT32_MAX || out_cap < 2U) {
        return BK_ERR_INVALID_ARG;
    }

    uint32_t pos = 0U;
    uint32_t produced = 0U;
    uint32_t in32 = (uint32_t)in_len;
    uint32_t cap32 = (uint32_t)out_cap;
    bool saw_terminator = false;

    while (pos < in32 && !saw_terminator) {
        uint32_t cr = 0U;
        bool found = false;
        for (uint32_t i = pos; i + 1U < in32; i++) {
            if (in[i] == '\r' && in[i + 1U] == '\n') {
                cr = i;
                found = true;
                break;
            }
        }
        if (!found) {
            return BK_ERR_INVALID_ARG;
        }
        uint32_t chunk_sz = 0U;
        if (parse_chunk_size(in + pos, in + cr, &chunk_sz) != 0) {
            return BK_ERR_INVALID_ARG;
        }
        pos = cr + 2U;
        if (chunk_sz == 0U) {
            if (pos + 1U >= in32 || in[pos] != '\r' || in[pos + 1U] != '\n') {
                return BK_ERR_INVALID_ARG;
            }
            saw_terminator = true;
            break;
        }
        if ((in32 - pos) < 2U || chunk_sz > (in32 - pos) - 2U) {
            return BK_ERR_INVALID_ARG;
        }
        if (in[pos + chunk_sz] != '\r' || in[pos + chunk_sz + 1U] != '\n') {
            return BK_ERR_INVALID_ARG;
        }
        uint32_t copy = 0U;
        if (bk_xz_u32_chunk_copy(pos, chunk_sz, pos + chunk_sz, produced, cap32, &copy) != 0) {
            return BK_ERR_INVALID_ARG;
        }
        memcpy(out + produced, in + pos, copy);
        produced += copy;
        pos += chunk_sz + 2U;
    }

    if (!saw_terminator) {
        return BK_ERR_INVALID_ARG;
    }
    out[produced] = '\0';
    *out_len = (size_t)produced;
    return BK_OK;
}

bk_err_t bk_xz_retry_until(bk_xz_step_fn step,
                           void *ctx,
                           uint64_t deadline_ms,
                           uint64_t (*now_ms)(void))
{
    if (step == NULL || now_ms == NULL) {
        return BK_ERR_INVALID_ARG;
    }
    for (;;) {
        bk_xz_step_result_t result = step(ctx);
        if (result == BK_XZ_STEP_DONE) {
            return BK_OK;
        }
        if (result != BK_XZ_STEP_RETRY) {
            return BK_ERR_IO;
        }
        if (now_ms() >= deadline_ms) {
            return BK_ERR_TIMEOUT;
        }
    }
}

#if defined(BK_OF_BUILDING_TARGET_BK7259)

static int bk7259_ota_entropy_poll(void *data,
                                   unsigned char *output,
                                   size_t len,
                                   size_t *olen)
{
    (void)data;
    if (output == NULL || olen == NULL) {
        return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    }
    if (len > 0U && bk_port_get_random(output, len) != BK_OK) {
        return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    }
    *olen = len;
    return 0;
}

static bk_err_t parse_https_url(const char *url,
                                char *host,
                                size_t host_cap,
                                uint16_t *out_port,
                                char *path,
                                size_t path_cap)
{
    if (strncmp(url, "https://", 8) != 0) {
        return BK_ERR_INVALID_ARG;
    }
    const char *h = url + 8;
    const char *slash = strchr(h, '/');
    const char *colon = strchr(h, ':');
    const char *host_end = slash ? slash : (h + strlen(h));
    uint16_t port = 443U;

    if (colon != NULL && colon < host_end) {
        long p = strtol(colon + 1, NULL, 10);
        if (p <= 0 || p > 65535) {
            return BK_ERR_INVALID_ARG;
        }
        port = (uint16_t)p;
        host_end = colon;
    }

    size_t hlen = (size_t)(host_end - h);
    if (hlen == 0U || hlen >= host_cap) {
        return BK_ERR_INVALID_ARG;
    }
    memcpy(host, h, hlen);
    host[hlen] = '\0';
    *out_port = port;

    if (slash != NULL) {
        snprintf(path, path_cap, "%s", slash);
    } else {
        snprintf(path, path_cap, "/");
    }
    return BK_OK;
}

static int tcp_connect_with_timeout(const char *host, uint16_t port, uint32_t timeout_ms)
{
    char port_str[8];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || res == NULL) {
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *rp = res; rp != NULL; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) {
            continue;
        }
        struct timeval tv;
        tv.tv_sec = (long)(timeout_ms / 1000U);
        tv.tv_usec = (long)((timeout_ms % 1000U) * 1000U);
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

typedef struct {
    mbedtls_ssl_context *ssl;
    int last_err;
} ota_hs_step_t;

typedef struct {
    mbedtls_ssl_context *ssl;
    const unsigned char *buf;
    int len;
    int sent;
} ota_wr_step_t;

typedef struct {
    mbedtls_ssl_context *ssl;
    unsigned char *buf;
    size_t room;
    size_t got;
} ota_rd_step_t;

static bk_xz_step_result_t ota_handshake_step(void *ctx)
{
    ota_hs_step_t *step = (ota_hs_step_t *)ctx;
    int hs = mbedtls_ssl_handshake(step->ssl);
    step->last_err = hs;
    if (hs == 0) {
        return BK_XZ_STEP_DONE;
    }
    if (hs == MBEDTLS_ERR_SSL_WANT_READ || hs == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return BK_XZ_STEP_RETRY;
    }
    return BK_XZ_STEP_FAIL;
}

static bk_xz_step_result_t ota_write_step(void *ctx)
{
    ota_wr_step_t *step = (ota_wr_step_t *)ctx;
    int n = mbedtls_ssl_write(step->ssl, step->buf + step->sent, (size_t)(step->len - step->sent));
    if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return BK_XZ_STEP_RETRY;
    }
    if (n <= 0) {
        return BK_XZ_STEP_FAIL;
    }
    step->sent += n;
    return (step->sent >= step->len) ? BK_XZ_STEP_DONE : BK_XZ_STEP_RETRY;
}

static bk_xz_step_result_t ota_read_step(void *ctx)
{
    ota_rd_step_t *step = (ota_rd_step_t *)ctx;
    if (step->got + 1U >= step->room) {
        return BK_XZ_STEP_DONE;
    }
    int n = mbedtls_ssl_read(step->ssl, step->buf + step->got, (step->room - 1U) - step->got);
    if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return BK_XZ_STEP_RETRY;
    }
    if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
        return BK_XZ_STEP_DONE;
    }
    if (n < 0) {
        return BK_XZ_STEP_FAIL;
    }
    step->got += (size_t)n;
    if (step->got + 1U >= step->room) {
        return BK_XZ_STEP_DONE;
    }
    return BK_XZ_STEP_RETRY;
}

static uint64_t ota_deadline_ms(uint32_t timeout_ms)
{
    uint64_t now = bk_port_get_time_ms();
    if ((uint64_t)timeout_ms > (UINT64_MAX - now)) {
        return UINT64_MAX;
    }
    return now + (uint64_t)timeout_ms;
}

bk_err_t bk_xiaozhi_sync_time_sntp(bk_net_handle_t net, uint32_t timeout_ms)
{
    static const char *const k_ntp_servers[] = {
        "ntp.aliyun.com",
        "pool.ntp.org",
        "time.windows.com",
    };
    uint32_t tmo = (timeout_ms == 0U) ? 4000U : timeout_ms;
    uint64_t unix_sec = 0ULL;

    for (size_t s = 0U; s < sizeof(k_ntp_servers) / sizeof(k_ntp_servers[0]); s++) {
        struct addrinfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        struct addrinfo *res = NULL;
        if (getaddrinfo(k_ntp_servers[s], "123", &hints, &res) != 0 || res == NULL) {
            continue;
        }

        int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (fd >= 0) {
            struct timeval tv;
            tv.tv_sec = (long)(tmo / 1000U);
            tv.tv_usec = (long)((tmo % 1000U) * 1000U);
            (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

            uint8_t pkt[48];
            memset(pkt, 0, sizeof(pkt));
            pkt[0] = 0x1BU; /* LI=0, VN=3, Mode=3 (Client) */

            if (sendto(fd, pkt, sizeof(pkt), 0, res->ai_addr, res->ai_addrlen) == (ssize_t)sizeof(pkt)) {
                uint8_t rx[48];
                ssize_t n = recvfrom(fd, rx, sizeof(rx), 0, NULL, NULL);
                if (n >= 48) {
                    uint32_t sec_1900 = ((uint32_t)rx[40] << 24) |
                                        ((uint32_t)rx[41] << 16) |
                                        ((uint32_t)rx[42] << 8) |
                                        (uint32_t)rx[43];
                    if (sec_1900 > 2208988800UL) {
                        uint64_t candidate = (uint64_t)sec_1900 - 2208988800ULL;
                        if (candidate >= 1700000000ULL) {
                            unix_sec = candidate;
                        }
                    }
                }
            }
            close(fd);
        }
        freeaddrinfo(res);
        if (unix_sec != 0ULL) {
            break;
        }
    }

    if (unix_sec == 0ULL) {
        if (net != NULL) {
            (void)bk_net_notify_sntp_timeout(net);
        }
        return BK_ERR_NET_TIME_UNSYNCED;
    }

    struct timeval rtc_tv;
    rtc_tv.tv_sec = (time_t)unix_sec;
    rtc_tv.tv_usec = 0;
    (void)bk_rtc_settimeofday(&rtc_tv, NULL);

    if (net != NULL) {
        (void)bk_net_notify_sntp_synced(net, unix_sec);
    }
    OTA_LOGI("SNTP synced UTC epoch=%llu", (unsigned long long)unix_sec);
    return BK_OK;
}

bk_err_t bk_xiaozhi_ota_check(const bk_xiaozhi_ota_config_t *cfg,
                              bk_xiaozhi_ota_result_t *out)
{
    if (cfg == NULL || out == NULL || cfg->device_id == NULL || cfg->client_id == NULL) {
        return BK_ERR_INVALID_ARG;
    }

    if (cfg->net != NULL) {
        bk_err_t tls_gate = bk_net_require_tls_ready(cfg->net, true, true);
        if (tls_gate != BK_OK) {
            return tls_gate;
        }
    }

    const char *url = (cfg->ota_url != NULL && cfg->ota_url[0] != '\0')
                          ? cfg->ota_url
                          : BK_XIAOZHI_OFFICIAL_OTA_URL;
    char host[128];
    char path[128];
    uint16_t port = 443U;
    if (parse_https_url(url, host, sizeof(host), &port, path, sizeof(path)) != BK_OK) {
        return BK_ERR_INVALID_ARG;
    }

    uint32_t timeout_ms = (cfg->timeout_ms == 0U) ? 8000U : cfg->timeout_ms;
    int fd = tcp_connect_with_timeout(host, port, timeout_ms);
    if (fd < 0) {
        return BK_ERR_IO;
    }

    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt ca;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context entropy;
    mbedtls_net_context net_ctx;

    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_x509_crt_init(&ca);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_entropy_init(&entropy);
    mbedtls_net_init(&net_ctx);
    net_ctx.fd = fd;

    bk_err_t ret = BK_FAIL;
    char *rx_buf = (char *)bk_port_malloc(4096U, BK_MEM_CAP_DEFAULT, "xz_ota_rx");
    char *body_buf = (char *)bk_port_malloc(2048U, BK_MEM_CAP_DEFAULT, "xz_ota_body");
    if (rx_buf == NULL || body_buf == NULL) {
        ret = BK_ERR_NO_MEM;
        goto cleanup;
    }

    (void)mbedtls_entropy_add_source(&entropy, bk7259_ota_entropy_poll, NULL,
                                     16U, MBEDTLS_ENTROPY_SOURCE_STRONG);
    const char *pers = "bk_xz_ota";
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                              (const unsigned char *)pers, strlen(pers)) != 0) {
        ret = BK_ERR_NET_TLS_VERIFY_FAILED;
        goto cleanup;
    }

    size_t ca_len = 0U;
    const uint8_t *ca_pem = bk_xiaozhi_ca_bundle_pem(&ca_len);
    if (mbedtls_x509_crt_parse(&ca, ca_pem, ca_len) != 0) {
        ret = BK_ERR_NET_TLS_VERIFY_FAILED;
        goto cleanup;
    }

    if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        ret = BK_ERR_NET_TLS_VERIFY_FAILED;
        goto cleanup;
    }

    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf, &ca, NULL);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);

    if (mbedtls_ssl_setup(&ssl, &conf) != 0 ||
        mbedtls_ssl_set_hostname(&ssl, host) != 0) {
        ret = BK_ERR_NET_TLS_VERIFY_FAILED;
        goto cleanup;
    }

    mbedtls_ssl_set_bio(&ssl, &net_ctx, mbedtls_net_send, mbedtls_net_recv, NULL);

    uint64_t deadline = ota_deadline_ms(timeout_ms);
    ota_hs_step_t hs_step = {.ssl = &ssl, .last_err = 0};
    bk_err_t hs_err = bk_xz_retry_until(ota_handshake_step, &hs_step, deadline, bk_port_get_time_ms);
    if (hs_err == BK_ERR_TIMEOUT) {
        OTA_LOGE("OTA TLS handshake timed out");
        ret = BK_ERR_TIMEOUT;
        goto cleanup;
    }
    if (hs_err != BK_OK) {
        OTA_LOGE("OTA TLS handshake failed: -0x%x", (unsigned)(-hs_step.last_err));
        ret = BK_ERR_NET_TLS_VERIFY_FAILED;
        goto cleanup;
    }

    if (mbedtls_ssl_get_verify_result(&ssl) != 0U) {
        OTA_LOGE("OTA TLS cert verification failed");
        ret = BK_ERR_NET_TLS_VERIFY_FAILED;
        goto cleanup;
    }

    const char *app_ver = (cfg->app_version != NULL) ? cfg->app_version : "1.0.0";
    const char *b_type = (cfg->board_type != NULL) ? cfg->board_type : "bk7259-robot";
    const char *b_name = (cfg->board_name != NULL) ? cfg->board_name : "bk7259-robot";

    int body_len = snprintf(body_buf, 2048U,
                            "{\"application\":{\"name\":\"xiaozhi\",\"version\":\"%s\"},"
                            "\"board\":{\"type\":\"%s\",\"name\":\"%s\"}}",
                            app_ver, b_type, b_name);
    int req_len = snprintf(rx_buf, 4096U,
                           "POST %s HTTP/1.1\r\n"
                           "Host: %s\r\n"
                           "Content-Type: application/json\r\n"
                           "Device-Id: %s\r\n"
                           "Client-Id: %s\r\n"
                           "User-Agent: %s/%s\r\n"
                           "Content-Length: %d\r\n"
                           "Connection: close\r\n\r\n%s",
                           path, host, cfg->device_id, cfg->client_id,
                           b_name, app_ver, body_len, body_buf);
    if (body_len <= 0 || req_len <= 0 || req_len >= 4096) {
        ret = BK_ERR_INVALID_ARG;
        goto cleanup;
    }

    ota_wr_step_t wr_step = {
        .ssl = &ssl,
        .buf = (const unsigned char *)rx_buf,
        .len = req_len,
        .sent = 0,
    };
    bk_err_t wr_err = bk_xz_retry_until(ota_write_step, &wr_step, deadline, bk_port_get_time_ms);
    if (wr_err != BK_OK) {
        ret = wr_err;
        goto cleanup;
    }

    ota_rd_step_t rd_step = {
        .ssl = &ssl,
        .buf = (unsigned char *)rx_buf,
        .room = 4096U,
        .got = 0U,
    };
    bk_err_t rd_err = bk_xz_retry_until(ota_read_step, &rd_step, deadline, bk_port_get_time_ms);
    if (rd_err != BK_OK) {
        ret = rd_err;
        goto cleanup;
    }
    size_t total_rx = rd_step.got;
    rx_buf[total_rx] = '\0';

    const char *hdr_end = strstr(rx_buf, "\r\n\r\n");
    if (hdr_end == NULL) {
        ret = BK_ERR_INVALID_STATE;
        goto cleanup;
    }
    if (strncmp(rx_buf, "HTTP/1.", 7) != 0 || atoi(rx_buf + 9) != 200) {
        OTA_LOGE("OTA HTTP status non-200: %.48s", rx_buf);
        ret = BK_ERR_INVALID_STATE;
        goto cleanup;
    }

    const char *resp_body = hdr_end + 4;
    size_t resp_body_len = total_rx - (size_t)(resp_body - rx_buf);
    if (strstr(rx_buf, "Transfer-Encoding: chunked") != NULL ||
        strstr(rx_buf, "transfer-encoding: chunked") != NULL) {
        size_t decoded_len = 0U;
        bk_err_t derr = bk_xiaozhi_ota_decode_chunked_body(resp_body, resp_body_len, body_buf, 2048U,
                                                           &decoded_len);
        if (derr != BK_OK) {
            ret = derr;
            goto cleanup;
        }
        resp_body_len = decoded_len;
        resp_body = body_buf;
    }

    ret = bk_xiaozhi_ota_parse_response(resp_body, resp_body_len, out);

cleanup:
    if (rx_buf != NULL) {
        bk_port_free(rx_buf);
    }
    if (body_buf != NULL) {
        bk_port_free(body_buf);
    }
    (void)mbedtls_ssl_close_notify(&ssl);
    mbedtls_net_free(&net_ctx);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_x509_crt_free(&ca);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return ret;
}

#else

bk_err_t bk_xiaozhi_sync_time_sntp(bk_net_handle_t net, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (net != NULL) {
        return bk_net_notify_sntp_synced(net, 1794970000ULL);
    }
    return BK_OK;
}

bk_err_t bk_xiaozhi_ota_check(const bk_xiaozhi_ota_config_t *cfg,
                              bk_xiaozhi_ota_result_t *out)
{
    (void)cfg;
    (void)out;
    return BK_ERR_NOT_SUPPORTED;
}

#endif
