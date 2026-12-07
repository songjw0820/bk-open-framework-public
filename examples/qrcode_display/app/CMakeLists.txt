armino_component_register(
    SRCS "ap_main.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_qrcode bk_esp_compat bk_port bk_board bk_display bk_peripheral bk_frame_buffer media_service lvgl
)
