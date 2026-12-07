if(COMMAND armino_component_register)
    set(srcs)
    if(CONFIG_BK_OF_MODEM_ECM_ENABLE)
        list(APPEND srcs
            "src/usb_modem_at.c"
            "src/modem_at.c"
            "src/modem_at_queue.c"
            "src/modem_profile.c"
            "src/modem_ecm_cfg.c"
            "src/modem_net_manager.c"
            "src/modem_monitor.c"
        )
    endif()
    armino_component_register(
        SRCS "${srcs}"
        INCLUDE_DIRS
            "include"
            "$ENV{ARMINO_PATH}/include"
            "$ENV{ARMINO_PATH}/components/bk_rtos/freertos/posix/include"
            "$ENV{ARMINO_PATH}/components/bk_rtos/freertos/posix/freertos_impl/include"
            "$ENV{ARMINO_PATH}/components/bk_rtos/freertos/posix/freertos_impl/include/portable"
        REQUIRES bk_common bk_port bk_core_event bk_net bk_rtos
        PRIV_INCLUDE_DIRS "$ENV{ARMINO_PATH}/components/bk_rtos/freertos/posix/include/private"
        PRIV_REQUIRES bk_usb lwip_intf_v2_1
    )
else()
    add_library(bk_modem_ecm STATIC
        src/usb_modem_at.c
        src/modem_at.c
        src/modem_at_queue.c
        src/modem_profile.c
        src/modem_ecm_cfg.c
        src/modem_net_manager.c
        src/modem_monitor.c
    )
    target_include_directories(bk_modem_ecm PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(bk_modem_ecm PUBLIC bk_common bk_port bk_core_event bk_net pthread)
endif()
