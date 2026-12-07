/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_FACE_UI_OSD_H
#define BK_FACE_UI_OSD_H

#include "face_algo.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BK_OSD_PHYS_W  320U
#define BK_OSD_PHYS_H  400U
#define BK_OSD_LOG_W   385U
#define BK_OSD_LOG_H   320U

typedef enum {
    BK_UI_MODE_LOCK = 0,
    BK_UI_MODE_ENROLL,
    BK_UI_MODE_ENROLL_CONFIRM,
    BK_UI_MODE_MANAGE,
    BK_UI_MODE_DELETE_CONFIRM,
    BK_UI_MODE_CLEAR_CONFIRM,
} bk_face_ui_mode_t;

typedef enum {
    BK_UI_KEY_NONE = 0,
    BK_UI_KEY_S2_SHORT,
    BK_UI_KEY_S2_LONG,
    BK_UI_KEY_S3_SHORT,
    BK_UI_KEY_S3_LONG,
    BK_UI_KEY_S4_SHORT,
    BK_UI_KEY_S5_SHORT,
} bk_face_ui_key_t;

typedef enum {
    BK_UI_CMD_NONE = 0,
    BK_UI_CMD_VERIFY_NOW,
    BK_UI_CMD_CAPTURE_ENROLL,
    BK_UI_CMD_SAVE_CAPTURED,
    BK_UI_CMD_DISCARD_CAPTURED,
    BK_UI_CMD_DELETE_PROFILE,
    BK_UI_CMD_CLEAR_ALL,
} bk_face_ui_cmd_t;

typedef struct {
    bk_face_ui_mode_t mode;
    uint32_t selected_idx;
    uint32_t pending_profile_id;
    char toast[40];
    uint32_t toast_expire_ms;
    bool toast_is_err;
} bk_face_ui_t;

typedef struct {
    bool has_face;
    uint32_t face_count;
    float score;
    float x1;
    float y1;
    float x2;
    float y2;
    bool quality_ok;
} bk_face_osd_det_t;

/**
 * @brief Initialize interactive UI state machine in LOCK mode.
 */
void bk_face_ui_init(bk_face_ui_t *ui);

/**
 * @brief Set a temporary toast banner on screen for @p duration_ms.
 */
void bk_face_ui_set_toast(bk_face_ui_t *ui,
                          const char *msg,
                          bool is_err,
                          uint32_t now_ms,
                          uint32_t duration_ms);

/**
 * @brief Process a physical button (or CLI-simulated key) event.
 *
 * Updates @p ui->mode / selection and returns an action command for the app
 * to execute (capture, save, discard, delete, clear, manual verify).
 */
bk_face_ui_cmd_t bk_face_ui_on_key(bk_face_ui_t *ui,
                                   bk_face_ui_key_t key,
                                   const bk_face_db_t *db,
                                   uint32_t now_ms,
                                   uint32_t *out_target_id);

/**
 * @brief Process a touchscreen tap at landscape coordinates (lx in [0,384], ly in [0,319]).
 *
 * Hit-tests the on-screen touch buttons and face DB rows for the current mode,
 * updates @p ui state, and returns the resulting action command.
 */
bk_face_ui_cmd_t bk_face_ui_on_touch(bk_face_ui_t *ui,
                                     int lx,
                                     int ly,
                                     const bk_face_db_t *db,
                                     uint32_t now_ms,
                                     uint32_t *out_target_id);

/**
 * @brief Notify UI that an enroll capture succeeded (transitions to ENROLL_CONFIRM).
 */
void bk_face_ui_on_capture_ok(bk_face_ui_t *ui, uint32_t assigned_id, uint32_t now_ms);

/**
 * @brief Notify UI that capture failed (stays in ENROLL with error toast).
 */
void bk_face_ui_on_capture_fail(bk_face_ui_t *ui, const char *reason, uint32_t now_ms);

/**
 * @brief Notify UI that save succeeded (returns to LOCK mode with toast).
 */
void bk_face_ui_on_save_done(bk_face_ui_t *ui, bool ok, uint32_t id, uint32_t now_ms);

/**
 * @brief Notify UI that delete/clear completed (returns to MANAGE or LOCK).
 */
void bk_face_ui_on_manage_done(bk_face_ui_t *ui,
                               bool ok,
                               const char *msg,
                               const bk_face_db_t *db,
                               uint32_t now_ms);

/**
 * @brief Render lightweight OSD (status bar, face box, confirm/manage panels,
 *        and bottom key hints) into a linear 320x400 RGB565 GPU-rotated frame.
 */
void bk_face_osd_render_rgb565(uint16_t *fb_320x400,
                               const bk_face_ui_t *ui,
                               const bk_face_db_t *db,
                               const bk_face_osd_det_t *det,
                               uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* BK_FACE_UI_OSD_H */
