/* SPDX-License-Identifier: Apache-2.0 */
#include "qrcode.h"

#include "../../../tests/host_check.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    int calls;
    int size;
    int black_modules;
    bool finder_ok;
} qr_capture_ctx_t;

static bool check_finder_pattern(esp_qrcode_handle_t qrcode, int ox, int oy)
{
    for (int dy = 0; dy < 7; dy++) {
        for (int dx = 0; dx < 7; dx++) {
            bool expected;
            if (dx == 0 || dx == 6 || dy == 0 || dy == 6) {
                expected = true;
            } else if (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4) {
                expected = true;
            } else {
                expected = false;
            }
            if (esp_qrcode_get_module(qrcode, ox + dx, oy + dy) != expected) {
                return false;
            }
        }
    }
    return true;
}

static void on_qr_with_user_data(esp_qrcode_handle_t qrcode, void *user_data)
{
    qr_capture_ctx_t *ctx = (qr_capture_ctx_t *)user_data;
    CHECK(ctx != NULL);

    int size = esp_qrcode_get_size(qrcode);
    ctx->calls++;
    ctx->size = size;
    ctx->black_modules = 0;

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (esp_qrcode_get_module(qrcode, x, y)) {
                ctx->black_modules++;
            }
        }
    }

    /* Verify all 3 QR finder patterns (top-left, top-right, bottom-left) */
    ctx->finder_ok =
        check_finder_pattern(qrcode, 0, 0) &&
        check_finder_pattern(qrcode, size - 7, 0) &&
        check_finder_pattern(qrcode, 0, size - 7);

    /* Out-of-bounds coordinates must return false */
    CHECK(esp_qrcode_get_module(qrcode, -1, 0) == false);
    CHECK(esp_qrcode_get_module(qrcode, 0, -1) == false);
    CHECK(esp_qrcode_get_module(qrcode, size, 0) == false);
    CHECK(esp_qrcode_get_module(qrcode, 0, size) == false);
}

static int g_legacy_calls = 0;
static int g_legacy_size = 0;

static void on_qr_legacy(esp_qrcode_handle_t qrcode)
{
    g_legacy_calls++;
    g_legacy_size = esp_qrcode_get_size(qrcode);
}

int main(void)
{
    const char *wifi_uri = "WIFI:T:WPA;S:BK7259;P:12345678;;";

    /* 1. Test Wi-Fi provisioning URI with user_data callback */
    qr_capture_ctx_t ctx = {0};
    esp_qrcode_config_t cfg = {
        .display_func_with_cb = on_qr_with_user_data,
        .max_qrcode_version = 10,
        .qrcode_ecc_level = ESP_QRCODE_ECC_MED,
        .user_data = &ctx,
    };
    esp_err_t err = esp_qrcode_generate(&cfg, wifi_uri);
    CHECK(err == ESP_OK);
    CHECK(ctx.calls == 1);
    CHECK(ctx.size >= 21 && ctx.size <= 177);
    CHECK(((ctx.size - 17) % 4) == 0);
    CHECK(ctx.black_modules > 0 && ctx.black_modules < ctx.size * ctx.size);
    CHECK(ctx.finder_ok);

    /* 2. Test legacy callback without user_data */
    g_legacy_calls = 0;
    g_legacy_size = 0;
    esp_qrcode_config_t legacy_cfg = ESP_QRCODE_CONFIG_DEFAULT();
    legacy_cfg.display_func = on_qr_legacy;
    err = esp_qrcode_generate(&legacy_cfg, wifi_uri);
    CHECK(err == ESP_OK);
    CHECK(g_legacy_calls == 1);
    CHECK(g_legacy_size >= 21);

    /* 3. Test version-too-small failure */
    esp_qrcode_config_t fail_cfg = {
        .display_func = on_qr_legacy,
        .max_qrcode_version = 1,
        .qrcode_ecc_level = ESP_QRCODE_ECC_HIGH,
        .user_data = NULL,
    };
    err = esp_qrcode_generate(&fail_cfg, wifi_uri);
    CHECK(err == ESP_FAIL);

    printf("PASS: test_esp_qrcode (uri=\"%s\", size=%d, black=%d)\n",
           wifi_uri, ctx.size, ctx.black_modules);
    return 0;
}
