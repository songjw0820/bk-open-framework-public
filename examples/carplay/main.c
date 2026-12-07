/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host smoke test for examples/carplay (BK7259_QFN128B + hx8399c_mipi_1080x1920). */
#include "../../tests/host_check.h"
#include <stdio.h>

#include "bk_carplay.h"

int main(void)
{
    bk_cp_config_t cfg;
    bk_carplay_config_default_hx8399c(&cfg);

    bk_cp_viewport_t vp;
    CHECK(bk_cp_display_compute_viewport(&cfg.display, &vp));

    bk_cp_psram_budget_t budget;
    bk_cp_display_estimate_psram(&cfg.display, 3U, BK_CP_VIDEO_STREAM_BUDGET_BYTES, &budget);
    CHECK(budget.stream_queue_bytes == BK_CP_VIDEO_STREAM_BUDGET_BYTES);
    CHECK(budget.fits_16mb_psram);

    bk_carplay_t *cp = NULL;
    CHECK(bk_carplay_create(&cfg, &cp) == BK_OK);

    bk_cp_status_t st;
    CHECK(bk_carplay_get_status(cp, &st) == BK_OK);
    CHECK(st.state == BK_CP_STATE_DETACHED);
    CHECK(st.auth_status == BK_CP_AUTH_MISSING);

    printf("example_carplay: panel=%ux%u rot=%d -> stream=%ux%u@%ufps psram_est=%zuKB auth=%s\n",
           (unsigned)cfg.display.panel_w,
           (unsigned)cfg.display.panel_h,
           (int)cfg.display.rotation,
           (unsigned)cfg.display.stream_w,
           (unsigned)cfg.display.stream_h,
           (unsigned)cfg.display.target_fps,
           budget.total_estimated_bytes / 1024U,
           bk_carplay_auth_status_name(st.auth_status));

    bk_carplay_destroy(cp);
    return 0;
}
