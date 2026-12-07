if(COMMAND armino_component_register)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/bk_net_diag.c")
        set(srcs)
        if(CONFIG_BK_OF_NET_DIAG_ENABLE)
            list(APPEND srcs
                "src/bk_net_diag.c"
                "src/bk_net_diag_cli.c"
            )
        endif()
        armino_component_register(
            SRCS "${srcs}"
            INCLUDE_DIRS "include"
            REQUIRES bk_common bk_port
            PRIV_REQUIRES lwip_intf_v2_1 bk_cli
        )
        if(CONFIG_BK_OF_NET_DIAG_ENABLE)
            target_compile_definitions(${COMPONENT_LIB} PRIVATE BEKEN_PLATFORM=1)
        endif()
    else()
        armino_component_register(
            INCLUDE_DIRS "include"
            REQUIRES bk_common bk_port
            PRIV_REQUIRES lwip_intf_v2_1 bk_cli
        )
        if(CONFIG_BK_OF_NET_DIAG_ENABLE)
            armino_build_get_property(armino_soc ARMINO_SOC)
            string(REGEX REPLACE "_(ap|cp)$" "" _soc_base "${armino_soc}")
            set(_prebuilt_a "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/${armino_soc}/libbk_net_diag.a")
            if(NOT EXISTS "${_prebuilt_a}")
                set(_prebuilt_a "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/${_soc_base}/libbk_net_diag.a")
            endif()
            if(NOT EXISTS "${_prebuilt_a}")
                message(FATAL_ERROR
                    "Missing prebuilt library for bk_net_diag (checked prebuilt/${armino_soc}/ and prebuilt/${_soc_base}/). "
                    "Run './tools/bk fetch-prebuilt --component bk_net_diag' first."
                )
            endif()
            add_prebuilt_library(bk_net_diag_prebuilt "${_prebuilt_a}"
                REQUIRES bk_common bk_port
                PRIV_REQUIRES lwip_intf_v2_1 bk_cli
            )
            target_link_libraries(${COMPONENT_LIB} INTERFACE bk_net_diag_prebuilt)
        endif()
    endif()
else()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/bk_net_diag.c")
        add_library(bk_net_diag STATIC
            src/bk_net_diag.c
        )
        target_include_directories(bk_net_diag PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_link_libraries(bk_net_diag PUBLIC bk_common bk_port)
    else()
        add_library(bk_net_diag INTERFACE)
        target_include_directories(bk_net_diag INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_link_libraries(bk_net_diag INTERFACE bk_common bk_port)
    endif()
endif()
