armino_component_register(
    SRCS "ap_main.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES bk_port bk_board bk_carplay bk_display bk_gpu bk_peripheral bk_frame_buffer bk_vpu bk_usb lwip_intf_v2_1 media_service bk_cli
)
