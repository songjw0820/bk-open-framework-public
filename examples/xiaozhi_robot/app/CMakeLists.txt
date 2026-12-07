armino_component_register(
    SRCS "ap_main.c" "robot_link.c" "lv_font_gb2312_16.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_qrcode bk_esp_compat bk_port bk_board bk_core_event bk_storage bk_net bk_audio_session bk_ai_agent bk_ui_core bk_robot_face bk_display bk_peripheral bk_frame_buffer media_service lvgl audio_pipeline raw_stream onboard_speaker_stream onboard_mic_stream easy_flash bk_libs
)
