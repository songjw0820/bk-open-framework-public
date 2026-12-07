/* SPDX-License-Identifier: Apache-2.0 */
#include "../../tests/host_check.h"
#include <stdbool.h>
#include <stdio.h>

#include "qrcode.h"

typedef struct {
    int size;
    bool top_left_module;
} qr_check_ctx_t;

static void qr_host_display_cb(esp_qrcode_handle_t qrcode, void *user_data)
{
    qr_check_ctx_t *ctx = (qr_check_ctx_t *)user_data;
    ctx->size = esp_qrcode_get_size(qrcode);
    ctx->top_left_module = esp_qrcode_get_module(qrcode, 0, 0);
}

int main(void)
{
    qr_check_ctx_t ctx = {0};
    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func_with_cb = qr_host_display_cb;
    cfg.user_data = &ctx;

    esp_err_t err = esp_qrcode_generate(&cfg, "WIFI:T:WPA;S:BK7259;P:12345678;;");
    CHECK(err == ESP_OK);
    CHECK(ctx.size >= 21);
    CHECK(ctx.top_left_module == true);

    printf("PASS: example qrcode_display (size=%d)\n", ctx.size);
    return 0;
}
