/* SPDX-License-Identifier: Apache-2.0 */
#include "../../../tests/host_check.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bk_xiaozhi_certs.h"
#include "bk_xiaozhi_ota.h"

static uint64_t retry_now;

static uint64_t retry_clock(void)
{
    return retry_now;
}

static bk_xz_step_result_t always_retry(void *ctx)
{
    (void)ctx;
    retry_now += 1000U;
    return BK_XZ_STEP_RETRY;
}

static bk_xz_step_result_t retry_then_done(void *ctx)
{
    int *left = (int *)ctx;
    if (*left > 0) {
        *left -= 1;
        return BK_XZ_STEP_RETRY;
    }
    return BK_XZ_STEP_DONE;
}

static bk_xz_step_result_t always_fail(void *ctx)
{
    (void)ctx;
    return BK_XZ_STEP_FAIL;
}

int main(void)
{
    size_t ca_len = 0U;
    const uint8_t *ca = bk_xiaozhi_ca_bundle_pem(&ca_len);
    CHECK(ca != NULL && ca_len > 1000U);
    CHECK(ca[ca_len - 1U] == '\0');

    const char *sample =
        "{\"server_time\":{\"timestamp\":1794970528292,\"timezone_offset\":480},"
        "\"firmware\":{\"version\":\"1.0.0\",\"url\":\"\"},"
        "\"activation\":{\"code\":\"842913\",\"message\":\"Enter code at xiaozhi.me\"},"
        "\"websocket\":{\"url\":\"wss://api.tenclass.net/xiaozhi/v1/\",\"token\":\"test-token\"}}";

    bk_xiaozhi_ota_result_t res;
    CHECK(bk_xiaozhi_ota_parse_response(sample, strlen(sample), &res) == BK_OK);
    CHECK(res.has_websocket == true);
    CHECK(strcmp(res.websocket_url, "wss://api.tenclass.net/xiaozhi/v1/") == 0);
    CHECK(strcmp(res.websocket_token, "test-token") == 0);
    CHECK(res.has_activation == true);
    CHECK(strcmp(res.activation_code, "842913") == 0);
    CHECK(strcmp(res.firmware_version, "1.0.0") == 0);
    CHECK(res.server_time_ms == 1794970528292ULL);

    uint32_t copy = 99U;
    CHECK(bk_xz_u32_chunk_copy(16U, 0xFFFFFFFFU, 16U, 1U, 2048U, &copy) != 0);
    CHECK(copy == 99U);

    char body[32];
    size_t n = 0U;
    CHECK(bk_xiaozhi_ota_decode_chunked_body("1\r\nA\r\nffffffff\r\n", 16U, body, sizeof(body), &n) ==
           BK_ERR_INVALID_ARG);
    CHECK(bk_xiaozhi_ota_decode_chunked_body("5\r\nHEL", 6U, body, sizeof(body), &n) == BK_ERR_INVALID_ARG);
    CHECK(bk_xiaozhi_ota_decode_chunked_body("x", (size_t)UINT32_MAX + 1U, body, sizeof(body), &n) ==
           BK_ERR_INVALID_ARG);
    CHECK(bk_xiaozhi_ota_decode_chunked_body("5\r\nHELLO\r\n0\r\n\r\n", 15U, body, 1U, &n) ==
           BK_ERR_INVALID_ARG);
    CHECK(bk_xiaozhi_ota_decode_chunked_body("5\r\nHELLO\r\n0\r\n\r\n", 15U, body, sizeof(body), &n) == BK_OK);
    CHECK(n == 5U);
    CHECK(memcmp(body, "HELLO", 5) == 0);
    CHECK(body[5] == '\0');

    retry_now = 0U;
    CHECK(bk_xz_retry_until(always_retry, NULL, 2500U, retry_clock) == BK_ERR_TIMEOUT);

    int retry_ticks = 1;
    retry_now = 0U;
    CHECK(bk_xz_retry_until(retry_then_done, &retry_ticks, 5000U, retry_clock) == BK_OK);

    CHECK(bk_xz_retry_until(always_fail, NULL, 5000U, retry_clock) == BK_ERR_IO);

    printf("PASS: test_xiaozhi_ota\n");
    return 0;
}
