/* SPDX-License-Identifier: Apache-2.0 */
#include "../../tests/host_check.h"
#include <stdio.h>
#include "bk_board.h"
#include "bk_robot_face.h"
#include "bk_ui_core.h"

int main(void)
{
    CHECK(bk_board_init(BK_BOARD_PROFILE_ROBOT) == BK_OK);

    bk_ui_core_handle_t ui = NULL;
    CHECK(bk_ui_core_create(&ui) == BK_OK);

    CHECK(bk_robot_face_set_emotion(ui, BK_ROBOT_EMOTION_HAPPY) == BK_OK);
    CHECK(bk_robot_face_get_emotion() == BK_ROBOT_EMOTION_HAPPY);

    bk_robot_face_frame_t frame = {0};
    CHECK(bk_robot_face_tick_ms(ui, 100, false, &frame) == BK_OK);
    CHECK(frame.emotion == BK_ROBOT_EMOTION_HAPPY);
    CHECK(frame.left_eye_open_pct > 0);

    CHECK(bk_robot_face_set_emotion(ui, BK_ROBOT_EMOTION_SPEAKING) == BK_OK);
    CHECK(bk_robot_face_tick_ms(ui, 250, true, &frame) == BK_OK);
    CHECK(frame.emotion == BK_ROBOT_EMOTION_SPEAKING);

    bk_ui_core_destroy(ui);
    bk_board_deinit();
    printf("PASS: example display_lvgl host test\n");
    return 0;
}
