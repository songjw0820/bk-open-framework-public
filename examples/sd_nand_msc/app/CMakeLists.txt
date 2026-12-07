set(srcs ap_main.c)
set(priv_req bk_board bk_port driver fatfs bk_usb bk_cli)
if(CONFIG_SYS_CPU0)
    list(APPEND priv_req bk_net bk_wifi_csi)
endif()

armino_component_register(SRCS "${srcs}"
                          INCLUDE_DIRS "."
                          PRIV_REQUIRES "${priv_req}")
