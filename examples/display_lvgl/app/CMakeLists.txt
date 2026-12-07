armino_component_register(
    SRCS "ap_main.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES bk_port bk_board bk_ui_core bk_robot_face bk_display bk_peripheral bk_frame_buffer media_service lvgl
)
