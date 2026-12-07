if(COMMAND armino_component_register)
    set(srcs)
    if(CONFIG_BK_OF_MODEM_UART_ENABLE)
        list(APPEND srcs
            "src/bk_at_uart.c"
            "src/bk_at_modem.c"
            "src/bk_uart_nic_netif.c"
        )
    endif()
    armino_component_register(
        SRCS "${srcs}"
        INCLUDE_DIRS
            "include"
            "$ENV{ARMINO_PATH}/include"
        REQUIRES bk_common bk_port driver
        PRIV_REQUIRES lwip_intf_v2_1
    )
    if(CONFIG_BK_OF_MODEM_UART_ENABLE)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE BEKEN_PLATFORM=1)
    endif()
else()
    add_library(bk_modem_uart STATIC
        src/bk_at_uart.c
        src/bk_at_modem.c
    )
    target_include_directories(bk_modem_uart PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(bk_modem_uart PUBLIC bk_common bk_port pthread)
endif()
