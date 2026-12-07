/* SPDX-License-Identifier: Apache-2.0 */
#include "face_ui_osd.h"
#include "face_ui_font_zh.h"

#include <stdio.h>
#include <string.h>

/* RGB565 colors */
#define RGB565_BLACK   0x0000U
#define RGB565_WHITE   0xFFFFU
#define RGB565_RED     0xF800U
#define RGB565_GREEN   0x07E0U
#define RGB565_YELLOW  0xFFE0U
#define RGB565_CYAN    0x07FFU
#define RGB565_BLUE    0x001FU
#define RGB565_DARKBG  0x18E3U /* dark charcoal */
#define RGB565_PANEL   0x2104U /* dark slate */
#define RGB565_HILITE  0x03EFU /* teal highlight */

/* Compact 5x7 uppercase/digit/symbol font (columns, bit0=top .. bit6=bottom). */
typedef struct {
    char ch;
    uint8_t col[5];
} glyph5x7_t;

static const glyph5x7_t k_font[] = {
    { ' ', { 0x00, 0x00, 0x00, 0x00, 0x00 } },
    { '!', { 0x00, 0x00, 0x5F, 0x00, 0x00 } },
    { '%', { 0x23, 0x13, 0x08, 0x64, 0x62 } },
    { '(', { 0x00, 0x1C, 0x22, 0x41, 0x00 } },
    { ')', { 0x00, 0x41, 0x22, 0x1C, 0x00 } },
    { '+', { 0x08, 0x08, 0x3E, 0x08, 0x08 } },
    { ',', { 0x00, 0x50, 0x30, 0x00, 0x00 } },
    { '-', { 0x08, 0x08, 0x08, 0x08, 0x08 } },
    { '.', { 0x00, 0x60, 0x60, 0x00, 0x00 } },
    { '/', { 0x20, 0x10, 0x08, 0x04, 0x02 } },
    { '0', { 0x3E, 0x51, 0x49, 0x45, 0x3E } },
    { '1', { 0x00, 0x42, 0x7F, 0x40, 0x00 } },
    { '2', { 0x42, 0x61, 0x51, 0x49, 0x46 } },
    { '3', { 0x21, 0x41, 0x45, 0x4B, 0x31 } },
    { '4', { 0x18, 0x14, 0x12, 0x7F, 0x10 } },
    { '5', { 0x27, 0x45, 0x45, 0x45, 0x39 } },
    { '6', { 0x3C, 0x4A, 0x49, 0x49, 0x30 } },
    { '7', { 0x01, 0x71, 0x09, 0x05, 0x03 } },
    { '8', { 0x36, 0x49, 0x49, 0x49, 0x36 } },
    { '9', { 0x06, 0x49, 0x49, 0x29, 0x1E } },
    { ':', { 0x00, 0x36, 0x36, 0x00, 0x00 } },
    { '<', { 0x08, 0x14, 0x22, 0x41, 0x00 } },
    { '=', { 0x14, 0x14, 0x14, 0x14, 0x14 } },
    { '>', { 0x00, 0x41, 0x22, 0x14, 0x08 } },
    { '?', { 0x02, 0x01, 0x51, 0x09, 0x06 } },
    { 'A', { 0x7E, 0x11, 0x11, 0x11, 0x7E } },
    { 'B', { 0x7F, 0x49, 0x49, 0x49, 0x36 } },
    { 'C', { 0x3E, 0x41, 0x41, 0x41, 0x22 } },
    { 'D', { 0x7F, 0x41, 0x41, 0x22, 0x1C } },
    { 'E', { 0x7F, 0x49, 0x49, 0x49, 0x41 } },
    { 'F', { 0x7F, 0x09, 0x09, 0x09, 0x01 } },
    { 'G', { 0x3E, 0x41, 0x49, 0x49, 0x7A } },
    { 'H', { 0x7F, 0x08, 0x08, 0x08, 0x7F } },
    { 'I', { 0x00, 0x41, 0x7F, 0x41, 0x00 } },
    { 'J', { 0x20, 0x40, 0x41, 0x3F, 0x01 } },
    { 'K', { 0x7F, 0x08, 0x14, 0x22, 0x41 } },
    { 'L', { 0x7F, 0x40, 0x40, 0x40, 0x40 } },
    { 'M', { 0x7F, 0x02, 0x0C, 0x02, 0x7F } },
    { 'N', { 0x7F, 0x04, 0x08, 0x10, 0x7F } },
    { 'O', { 0x3E, 0x41, 0x41, 0x41, 0x3E } },
    { 'P', { 0x7F, 0x09, 0x09, 0x09, 0x06 } },
    { 'Q', { 0x3E, 0x41, 0x51, 0x21, 0x5E } },
    { 'R', { 0x7F, 0x09, 0x19, 0x29, 0x46 } },
    { 'S', { 0x46, 0x49, 0x49, 0x49, 0x31 } },
    { 'T', { 0x01, 0x01, 0x7F, 0x01, 0x01 } },
    { 'U', { 0x3F, 0x40, 0x40, 0x40, 0x3F } },
    { 'V', { 0x1F, 0x20, 0x40, 0x20, 0x1F } },
    { 'W', { 0x3F, 0x40, 0x38, 0x40, 0x3F } },
    { 'X', { 0x63, 0x14, 0x08, 0x14, 0x63 } },
    { 'Y', { 0x07, 0x08, 0x70, 0x08, 0x07 } },
    { 'Z', { 0x61, 0x51, 0x49, 0x45, 0x43 } },
    { '[', { 0x00, 0x7F, 0x41, 0x41, 0x00 } },
    { ']', { 0x00, 0x41, 0x41, 0x7F, 0x00 } },
    { '_', { 0x40, 0x40, 0x40, 0x40, 0x40 } },
    { '|', { 0x00, 0x00, 0x7F, 0x00, 0x00 } },
};

static const uint8_t *find_glyph(char c)
{
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    for (size_t i = 0U; i < sizeof(k_font) / sizeof(k_font[0]); i++) {
        if (k_font[i].ch == c) {
            return k_font[i].col;
        }
    }
    return k_font[0].col;
}

static inline void put_px(uint16_t *fb, int lx, int ly, uint16_t color)
{
    if (lx < 0 || lx >= (int)BK_OSD_LOG_W || ly < 0 || ly >= (int)BK_OSD_LOG_H) {
        return;
    }
    /* Map 385x320 landscape (lx, ly) into 320x400 physical buffer (ROTATE_270). */
    const int px = ly;
    const int py = (int)(BK_OSD_LOG_W - 1U) - lx;
    if (px >= 0 && px < (int)BK_OSD_PHYS_W && py >= 0 && py < (int)BK_OSD_PHYS_H) {
        fb[(size_t)py * BK_OSD_PHYS_W + (size_t)px] = color;
    }
}

static void fill_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t color)
{
    for (int j = y; j < y + h; j++) {
        for (int i = x; i < x + w; i++) {
            put_px(fb, i, j, color);
        }
    }
}

static void draw_rect_border(uint16_t *fb, int x, int y, int w, int h, int thick, uint16_t color)
{
    if (w <= 0 || h <= 0 || thick <= 0) {
        return;
    }
    fill_rect(fb, x, y, w, thick, color);
    fill_rect(fb, x, y + h - thick, w, thick, color);
    fill_rect(fb, x, y, thick, h, color);
    fill_rect(fb, x + w - thick, y, thick, h, color);
}

static void fill_round_rect(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t color)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int j = 0; j < h; j++) {
        int inset = 0;
        if (j < r) {
            const int dy = r - j;
            /* Simple integer quarter-circle inset */
            int dx = 0;
            while (dx < r && (r - dx) * (r - dx) + dy * dy > r * r) {
                dx++;
            }
            inset = dx;
        } else if (j >= h - r) {
            const int dy = j - (h - 1 - r);
            int dx = 0;
            while (dx < r && (r - dx) * (r - dx) + dy * dy > r * r) {
                dx++;
            }
            inset = dx;
        }
        for (int i = inset; i < w - inset; i++) {
            put_px(fb, x + i, y + j, color);
        }
    }
}

static void draw_round_button(uint16_t *fb,
                              int x,
                              int y,
                              int w,
                              int h,
                              uint16_t bg,
                              uint16_t border)
{
    fill_round_rect(fb, x, y, w, h, 8, border);
    fill_round_rect(fb, x + 2, y + 2, w - 4, h - 4, 6, bg);
}

static const bk_zh_glyph_t *find_zh_glyph(uint32_t cp)
{
    size_t lo = 0U;
    size_t hi = sizeof(k_zh_font) / sizeof(k_zh_font[0]);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2U;
        if (k_zh_font[mid].codepoint == cp) {
            return &k_zh_font[mid];
        }
        if (k_zh_font[mid].codepoint < cp) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

static uint32_t next_utf8(const char **ps)
{
    const uint8_t *p = (const uint8_t *)(*ps);
    if (*p == 0U) {
        return 0U;
    }
    if ((*p & 0x80U) == 0U) {
        *ps += 1;
        return (uint32_t)(*p);
    }
    if ((*p & 0xE0U) == 0xC0U && p[1] != 0U) {
        uint32_t cp = (((uint32_t)p[0] & 0x1FU) << 6) | ((uint32_t)p[1] & 0x3FU);
        *ps += 2;
        return cp;
    }
    if ((*p & 0xF0U) == 0xE0U && p[1] != 0U && p[2] != 0U) {
        uint32_t cp = (((uint32_t)p[0] & 0x0FU) << 12) |
                      (((uint32_t)p[1] & 0x3FU) << 6) |
                      ((uint32_t)p[2] & 0x3FU);
        *ps += 3;
        return cp;
    }
    *ps += 1;
    return (uint32_t)' ';
}

static int measure_text_utf8(const char *s)
{
    if (s == NULL) {
        return 0;
    }
    int w = 0;
    const char *p = s;
    while (*p != '\0') {
        const uint32_t cp = next_utf8(&p);
        if (cp < 128U) {
            w += 11;
        } else {
            w += BK_ZH_FONT_SIZE + 2;
        }
    }
    return (w > 2) ? (w - 2) : w;
}

static void draw_text_utf8(uint16_t *fb, int x, int y, const char *s, uint16_t fg)
{
    if (s == NULL) {
        return;
    }
    int cx = x;
    const char *p = s;
    while (*p != '\0') {
        const uint32_t cp = next_utf8(&p);
        if (cp < 128U) {
            const uint8_t *cols = find_glyph((char)cp);
            for (int c = 0; c < 5; c++) {
                const uint8_t bits = cols[c];
                for (int r = 0; r < 7; r++) {
                    if ((bits & (1U << r)) != 0U) {
                        fill_rect(fb, cx + c * 2, y + 2 + r * 2, 2, 2, fg);
                    }
                }
            }
            cx += 11;
        } else {
            const bk_zh_glyph_t *g = find_zh_glyph(cp);
            if (g != NULL) {
                for (int r = 0; r < BK_ZH_FONT_SIZE; r++) {
                    for (int c = 0; c < BK_ZH_FONT_SIZE; c++) {
                        if ((g->rows[r][c / 8] & (0x80U >> (c % 8))) != 0U) {
                            put_px(fb, cx + c, y + r, fg);
                        }
                    }
                }
            }
            cx += BK_ZH_FONT_SIZE + 2;
        }
    }
}

static void draw_text_centered(uint16_t *fb, int x, int y, int w, int h, const char *s, uint16_t fg)
{
    const int tw = measure_text_utf8(s);
    const int tx = x + (w - tw) / 2;
    const int ty = y + (h - BK_ZH_FONT_SIZE) / 2;
    draw_text_utf8(fb, tx, ty, s, fg);
}

void bk_face_ui_init(bk_face_ui_t *ui)
{
    if (ui == NULL) {
        return;
    }
    memset(ui, 0, sizeof(*ui));
    ui->mode = BK_UI_MODE_LOCK;
}

void bk_face_ui_set_toast(bk_face_ui_t *ui,
                          const char *msg,
                          bool is_err,
                          uint32_t now_ms,
                          uint32_t duration_ms)
{
    if (ui == NULL) {
        return;
    }
    if (msg == NULL) {
        ui->toast[0] = '\0';
        ui->toast_expire_ms = 0U;
        ui->toast_is_err = false;
        return;
    }
    (void)snprintf(ui->toast, sizeof(ui->toast), "%s", msg);
    ui->toast_expire_ms = now_ms + duration_ms;
    ui->toast_is_err = is_err;
}

bk_face_ui_cmd_t bk_face_ui_on_key(bk_face_ui_t *ui,
                                   bk_face_ui_key_t key,
                                   const bk_face_db_t *db,
                                   uint32_t now_ms,
                                   uint32_t *out_target_id)
{
    if (out_target_id != NULL) {
        *out_target_id = 0U;
    }
    if (ui == NULL || key == BK_UI_KEY_NONE) {
        return BK_UI_CMD_NONE;
    }

    const uint32_t count = (db != NULL) ? db->profile_count : 0U;
    if (ui->selected_idx >= count && count > 0U) {
        ui->selected_idx = count - 1U;
    }

    switch (ui->mode) {
        case BK_UI_MODE_LOCK:
            if (key == BK_UI_KEY_S2_SHORT) {
                ui->mode = BK_UI_MODE_ENROLL;
                bk_face_ui_set_toast(ui, "对准人脸", false, now_ms, 1800U);
                return BK_UI_CMD_NONE;
            }
            if (key == BK_UI_KEY_S3_SHORT) {
                return BK_UI_CMD_VERIFY_NOW;
            }
            if (key == BK_UI_KEY_S4_SHORT) {
                ui->mode = BK_UI_MODE_MANAGE;
                ui->selected_idx = 0U;
                return BK_UI_CMD_NONE;
            }
            break;

        case BK_UI_MODE_ENROLL:
            if (key == BK_UI_KEY_S2_SHORT || key == BK_UI_KEY_S2_LONG) {
                ui->mode = BK_UI_MODE_LOCK;
                return BK_UI_CMD_NONE;
            }
            if (key == BK_UI_KEY_S3_SHORT) {
                return BK_UI_CMD_CAPTURE_ENROLL;
            }
            break;

        case BK_UI_MODE_ENROLL_CONFIRM:
            if (key == BK_UI_KEY_S3_SHORT) {
                if (out_target_id != NULL) {
                    *out_target_id = ui->pending_profile_id;
                }
                return BK_UI_CMD_SAVE_CAPTURED;
            }
            if (key == BK_UI_KEY_S2_SHORT) {
                ui->mode = BK_UI_MODE_ENROLL;
                bk_face_ui_set_toast(ui, "对准人脸", false, now_ms, 1500U);
                return BK_UI_CMD_DISCARD_CAPTURED;
            }
            if (key == BK_UI_KEY_S2_LONG) {
                ui->mode = BK_UI_MODE_LOCK;
                return BK_UI_CMD_DISCARD_CAPTURED;
            }
            break;

        case BK_UI_MODE_MANAGE:
            if (key == BK_UI_KEY_S2_SHORT || key == BK_UI_KEY_S2_LONG) {
                ui->mode = BK_UI_MODE_LOCK;
                return BK_UI_CMD_NONE;
            }
            if (count == 0U) {
                bk_face_ui_set_toast(ui, "暂无记录", true, now_ms, 1500U);
                return BK_UI_CMD_NONE;
            }
            if (key == BK_UI_KEY_S4_SHORT) {
                ui->selected_idx = (ui->selected_idx == 0U) ? (count - 1U) : (ui->selected_idx - 1U);
                return BK_UI_CMD_NONE;
            }
            if (key == BK_UI_KEY_S5_SHORT) {
                ui->selected_idx = (ui->selected_idx + 1U) % count;
                return BK_UI_CMD_NONE;
            }
            if (key == BK_UI_KEY_S3_SHORT) {
                ui->pending_profile_id = db->profiles[ui->selected_idx].profile_id;
                ui->mode = BK_UI_MODE_DELETE_CONFIRM;
                return BK_UI_CMD_NONE;
            }
            if (key == BK_UI_KEY_S3_LONG) {
                ui->mode = BK_UI_MODE_CLEAR_CONFIRM;
                return BK_UI_CMD_NONE;
            }
            break;

        case BK_UI_MODE_DELETE_CONFIRM:
            if (key == BK_UI_KEY_S3_SHORT) {
                if (out_target_id != NULL) {
                    *out_target_id = ui->pending_profile_id;
                }
                return BK_UI_CMD_DELETE_PROFILE;
            }
            if (key == BK_UI_KEY_S2_SHORT || key == BK_UI_KEY_S2_LONG) {
                ui->mode = BK_UI_MODE_MANAGE;
                bk_face_ui_set_toast(ui, "已取消", false, now_ms, 1200U);
                return BK_UI_CMD_NONE;
            }
            break;

        case BK_UI_MODE_CLEAR_CONFIRM:
            if (key == BK_UI_KEY_S3_SHORT) {
                return BK_UI_CMD_CLEAR_ALL;
            }
            if (key == BK_UI_KEY_S2_SHORT || key == BK_UI_KEY_S2_LONG) {
                ui->mode = BK_UI_MODE_MANAGE;
                bk_face_ui_set_toast(ui, "已取消", false, now_ms, 1200U);
                return BK_UI_CMD_NONE;
            }
            break;

        default:
            ui->mode = BK_UI_MODE_LOCK;
            break;
    }

    return BK_UI_CMD_NONE;
}

static bool pt_in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
    return (x >= rx) && (x < rx + rw) && (y >= ry) && (y < ry + rh);
}

static void draw_button(uint16_t *fb,
                        int x,
                        int y,
                        int w,
                        int h,
                        const char *label,
                        uint16_t bg,
                        uint16_t border,
                        uint16_t fg)
{
    draw_round_button(fb, x, y, w, h, bg, border);
    if (label != NULL) {
        draw_text_centered(fb, x, y, w, h, label, fg);
    }
}

bk_face_ui_cmd_t bk_face_ui_on_touch(bk_face_ui_t *ui,
                                     int lx,
                                     int ly,
                                     const bk_face_db_t *db,
                                     uint32_t now_ms,
                                     uint32_t *out_target_id)
{
    if (out_target_id != NULL) {
        *out_target_id = 0U;
    }
    if (ui == NULL) {
        return BK_UI_CMD_NONE;
    }

    const uint32_t count = (db != NULL) ? db->profile_count : 0U;
    if (ui->selected_idx >= count && count > 0U) {
        ui->selected_idx = count - 1U;
    }

    switch (ui->mode) {
        case BK_UI_MODE_LOCK:
            if (pt_in_rect(lx, ly, 34, 248, 100, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S2_SHORT, db, now_ms, out_target_id);
            }
            if (pt_in_rect(lx, ly, 142, 248, 100, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S3_SHORT, db, now_ms, out_target_id);
            }
            if (pt_in_rect(lx, ly, 250, 248, 100, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S4_SHORT, db, now_ms, out_target_id);
            }
            break;

        case BK_UI_MODE_ENROLL:
            if (pt_in_rect(lx, ly, 40, 248, 144, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S2_SHORT, db, now_ms, out_target_id);
            }
            if (pt_in_rect(lx, ly, 200, 248, 144, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S3_SHORT, db, now_ms, out_target_id);
            }
            break;

        case BK_UI_MODE_ENROLL_CONFIRM:
            if (pt_in_rect(lx, ly, 40, 248, 144, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S2_SHORT, db, now_ms, out_target_id);
            }
            if (pt_in_rect(lx, ly, 200, 248, 144, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S3_SHORT, db, now_ms, out_target_id);
            }
            break;

        case BK_UI_MODE_MANAGE:
            /* Tap directly on a profile row to select it */
            if (count > 0U && pt_in_rect(lx, ly, 36, 44, 313, 185)) {
                const uint32_t max_rows = 5U;
                uint32_t start = 0U;
                if (ui->selected_idx >= max_rows) {
                    start = ui->selected_idx - max_rows + 1U;
                }
                const uint32_t row = (uint32_t)((ly - 44) / 37);
                if (start + row < count) {
                    ui->selected_idx = start + row;
                }
                return BK_UI_CMD_NONE;
            }
            if (pt_in_rect(lx, ly, 34, 248, 100, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S2_SHORT, db, now_ms, out_target_id);
            }
            if (pt_in_rect(lx, ly, 142, 248, 100, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S3_SHORT, db, now_ms, out_target_id);
            }
            if (pt_in_rect(lx, ly, 250, 248, 100, 50)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S3_LONG, db, now_ms, out_target_id);
            }
            break;

        case BK_UI_MODE_DELETE_CONFIRM:
        case BK_UI_MODE_CLEAR_CONFIRM:
            if (pt_in_rect(lx, ly, 60, 156, 122, 46)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S2_SHORT, db, now_ms, out_target_id);
            }
            if (pt_in_rect(lx, ly, 202, 156, 122, 46)) {
                return bk_face_ui_on_key(ui, BK_UI_KEY_S3_SHORT, db, now_ms, out_target_id);
            }
            break;

        default:
            break;
    }

    return BK_UI_CMD_NONE;
}

void bk_face_ui_on_capture_ok(bk_face_ui_t *ui, uint32_t assigned_id, uint32_t now_ms)
{
    if (ui == NULL) {
        return;
    }
    ui->pending_profile_id = assigned_id;
    ui->mode = BK_UI_MODE_ENROLL_CONFIRM;
    char msg[40];
    (void)snprintf(msg, sizeof(msg), "拍照成功 ID:%u", (unsigned)assigned_id);
    bk_face_ui_set_toast(ui, msg, false, now_ms, 2000U);
}

void bk_face_ui_on_capture_fail(bk_face_ui_t *ui, const char *reason, uint32_t now_ms)
{
    if (ui == NULL) {
        return;
    }
    bk_face_ui_set_toast(ui, (reason != NULL) ? reason : "拍照失败", true, now_ms, 2000U);
}

void bk_face_ui_on_save_done(bk_face_ui_t *ui, bool ok, uint32_t id, uint32_t now_ms)
{
    if (ui == NULL) {
        return;
    }
    char msg[40];
    if (ok) {
        ui->mode = BK_UI_MODE_LOCK;
        (void)snprintf(msg, sizeof(msg), "保存成功 ID:%u", (unsigned)id);
        bk_face_ui_set_toast(ui, msg, false, now_ms, 2500U);
    } else {
        ui->mode = BK_UI_MODE_ENROLL;
        bk_face_ui_set_toast(ui, "保存失败", true, now_ms, 2500U);
    }
}

void bk_face_ui_on_manage_done(bk_face_ui_t *ui,
                               bool ok,
                               const char *msg,
                               const bk_face_db_t *db,
                               uint32_t now_ms)
{
    if (ui == NULL) {
        return;
    }
    const uint32_t count = (db != NULL) ? db->profile_count : 0U;
    if (count == 0U) {
        ui->selected_idx = 0U;
    } else if (ui->selected_idx >= count) {
        ui->selected_idx = count - 1U;
    }
    ui->mode = BK_UI_MODE_MANAGE;
    bk_face_ui_set_toast(ui, (msg != NULL) ? msg : (ok ? "成功" : "失败"), !ok, now_ms, 2000U);
}

void bk_face_osd_render_rgb565(uint16_t *fb_320x400,
                               const bk_face_ui_t *ui,
                               const bk_face_db_t *db,
                               const bk_face_osd_det_t *det,
                               uint32_t now_ms)
{
    if (fb_320x400 == NULL || ui == NULL) {
        return;
    }

    const uint32_t prof_cnt = (db != NULL) ? db->profile_count : 0U;
    char top[48];
    uint16_t top_accent = RGB565_CYAN;

    switch (ui->mode) {
        case BK_UI_MODE_LOCK:
            (void)snprintf(top, sizeof(top), "可视门锁  已录:%u", (unsigned)prof_cnt);
            top_accent = RGB565_GREEN;
            break;
        case BK_UI_MODE_ENROLL:
            (void)snprintf(top, sizeof(top), "拍照录入  对准人脸");
            top_accent = RGB565_YELLOW;
            break;
        case BK_UI_MODE_ENROLL_CONFIRM:
            (void)snprintf(top, sizeof(top), "确认保存 ID:%u?", (unsigned)ui->pending_profile_id);
            top_accent = RGB565_CYAN;
            break;
        case BK_UI_MODE_MANAGE:
            (void)snprintf(top, sizeof(top), "人脸库 (%u/%u)",
                           (unsigned)prof_cnt, (unsigned)BK_FACE_MAX_PROFILES);
            top_accent = RGB565_CYAN;
            break;
        case BK_UI_MODE_DELETE_CONFIRM:
            (void)snprintf(top, sizeof(top), "确认删除 ID:%u?", (unsigned)ui->pending_profile_id);
            top_accent = RGB565_RED;
            break;
        case BK_UI_MODE_CLEAR_CONFIRM:
            (void)snprintf(top, sizeof(top), "确认清空全部(%u)?", (unsigned)prof_cnt);
            top_accent = RGB565_RED;
            break;
        default:
            (void)snprintf(top, sizeof(top), "可视门锁");
            break;
    }

    /* Face bounding box in live camera modes */
    if ((ui->mode == BK_UI_MODE_LOCK || ui->mode == BK_UI_MODE_ENROLL) &&
        det != NULL && det->has_face) {
        int bx1 = (int)(det->x1 * (float)BK_OSD_LOG_W / 320.0f);
        int by1 = (int)det->y1;
        int bx2 = (int)(det->x2 * (float)BK_OSD_LOG_W / 320.0f);
        int by2 = (int)det->y2;
        if (bx1 < 28) bx1 = 28;
        if (by1 < 40) by1 = 40;
        if (bx2 > (int)BK_OSD_LOG_W - 28) bx2 = (int)BK_OSD_LOG_W - 28;
        if (by2 > 242) by2 = 242;

        uint16_t box_col = RGB565_YELLOW;
        if (det->face_count > 1U) {
            box_col = RGB565_RED;
        } else if (det->quality_ok) {
            box_col = RGB565_GREEN;
        }
        draw_rect_border(fb_320x400, bx1, by1, bx2 - bx1, by2 - by1, 3, box_col);
    }

    /* Centered top status pill (safe inside rounded bezel corners) */
    fill_round_rect(fb_320x400, 52, 8, 281, 28, 10, RGB565_DARKBG);
    draw_text_centered(fb_320x400, 52, 8, 281, 28, top, top_accent);

    /* Mode-specific panels and rounded touchscreen buttons (safe inset for bezel) */
    if (ui->mode == BK_UI_MODE_LOCK) {
        draw_button(fb_320x400, 34,  248, 100, 50, "录入",   RGB565_HILITE, RGB565_CYAN,  RGB565_WHITE);
        draw_button(fb_320x400, 142, 248, 100, 50, "识别",   RGB565_PANEL,  RGB565_GREEN, RGB565_GREEN);
        draw_button(fb_320x400, 250, 248, 100, 50, "人脸库", RGB565_PANEL,  RGB565_WHITE, RGB565_WHITE);
    } else if (ui->mode == BK_UI_MODE_ENROLL) {
        const bool ready = (det != NULL && det->has_face && det->quality_ok);
        draw_button(fb_320x400, 40,  248, 144, 50, "返回", RGB565_PANEL, RGB565_WHITE, RGB565_WHITE);
        draw_button(fb_320x400, 200, 248, 144, 50, "拍照",
                    ready ? RGB565_HILITE : RGB565_PANEL,
                    ready ? RGB565_GREEN  : RGB565_YELLOW,
                    ready ? RGB565_WHITE  : RGB565_YELLOW);
    } else if (ui->mode == BK_UI_MODE_ENROLL_CONFIRM) {
        draw_button(fb_320x400, 40,  248, 144, 50, "重拍", RGB565_PANEL,  RGB565_YELLOW, RGB565_YELLOW);
        draw_button(fb_320x400, 200, 248, 144, 50, "保存", RGB565_HILITE, RGB565_GREEN,  RGB565_WHITE);
    } else if (ui->mode == BK_UI_MODE_MANAGE) {
        draw_round_button(fb_320x400, 36, 40, 313, 198, RGB565_PANEL, RGB565_CYAN);
        if (prof_cnt == 0U) {
            draw_text_centered(fb_320x400, 36, 40, 313, 198, "暂无记录", RGB565_YELLOW);
        } else {
            const uint32_t max_rows = 5U;
            uint32_t start = 0U;
            if (ui->selected_idx >= max_rows) {
                start = ui->selected_idx - max_rows + 1U;
            }
            for (uint32_t r = 0U; r < max_rows && (start + r) < prof_cnt; r++) {
                const uint32_t idx = start + r;
                const int ry = 46 + (int)r * 37;
                if (idx == ui->selected_idx) {
                    fill_round_rect(fb_320x400, 44, ry, 297, 32, 6, RGB565_HILITE);
                }
                char line[48];
                (void)snprintf(line, sizeof(line), "%s 编号:%-2u  样本:%u/3",
                               (idx == ui->selected_idx) ? ">" : " ",
                               (unsigned)db->profiles[idx].profile_id,
                               (unsigned)db->profiles[idx].sample_count);
                draw_text_utf8(fb_320x400, 56, ry + 7, line, RGB565_WHITE);
            }
        }
        draw_button(fb_320x400, 34,  248, 100, 50, "返回", RGB565_PANEL, RGB565_WHITE, RGB565_WHITE);
        draw_button(fb_320x400, 142, 248, 100, 50, "删除", RGB565_PANEL, RGB565_RED,   RGB565_RED);
        draw_button(fb_320x400, 250, 248, 100, 50, "清空", RGB565_PANEL, RGB565_RED,   RGB565_RED);
    } else if (ui->mode == BK_UI_MODE_DELETE_CONFIRM || ui->mode == BK_UI_MODE_CLEAR_CONFIRM) {
        draw_round_button(fb_320x400, 46, 92, 293, 124, RGB565_PANEL, RGB565_RED);
        draw_text_centered(fb_320x400, 46, 104, 293, 36, top, RGB565_YELLOW);
        draw_button(fb_320x400, 60,  156, 122, 46, "取消", RGB565_PANEL, RGB565_WHITE, RGB565_WHITE);
        draw_button(fb_320x400, 202, 156, 122, 46, "确认", RGB565_RED,   RGB565_WHITE, RGB565_WHITE);
    }

    /* Centered toast pill */
    if (ui->toast[0] != '\0' && (int32_t)(ui->toast_expire_ms - now_ms) > 0) {
        const uint16_t border = ui->toast_is_err ? RGB565_RED : RGB565_GREEN;
        draw_round_button(fb_320x400, 64, 42, 257, 30, RGB565_DARKBG, border);
        draw_text_centered(fb_320x400, 64, 42, 257, 30, ui->toast,
                           ui->toast_is_err ? RGB565_YELLOW : RGB565_GREEN);
    }
}
