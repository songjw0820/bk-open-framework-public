# SPDX-License-Identifier: GPL-3.0-or-later
if(COMMAND armino_component_register)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/bk_carplay_session.c")
        set(srcs)
        if(CONFIG_BK_OF_CARPLAY_ENABLE)
            file(GLOB airplay_srcs "${CMAKE_CURRENT_SOURCE_DIR}/airplay/src/*.c")
            list(APPEND srcs
                "src/bk_carplay_ncm.c"
                "src/bk_carplay_display.c"
                "src/bk_carplay_video_queue.c"
                "src/bk_carplay_pcm.c"
                "src/bk_carplay_session.c"
                "src/bk_carplay_usbmux.c"
                "src/bk_carplay_lockdown_xml.c"
                "src/bk_carplay_iap2.c"
                "src/bk_carplay_airplay_proto.c"
                "src/bk_carplay_usb_host.c"
                "src/bk_carplay_usbmux_usb.c"
                "src/bk_carplay_lockdown.c"
                "src/bk_carplay_video_hw.c"
                "src/bk_carplay_airplay_net.c"
                "src/bk_carplay_airplay_shims.c"
                ${airplay_srcs}
            )
            if(CONFIG_BK_OF_CARPLAY_EMBED_SW_TEST_AUTH)
                list(APPEND srcs "src/bk_carplay_auth_sw.c")
            endif()
        endif()
        armino_component_register(
            SRCS "${srcs}"
            INCLUDE_DIRS "include"
            PRIV_INCLUDE_DIRS "airplay/include" "airplay_compat"
            REQUIRES bk_common bk_port bk_core_event
            PRIV_REQUIRES bk_usb lwip_intf_v2_1 psa_mbedtls bk_decoder bk_gpu avdk_driver avdk_utils bk_display media_service os_source easy_flash
        )
        if(CONFIG_BK_OF_CARPLAY_ENABLE)
            target_compile_definitions(${COMPONENT_LIB} PUBLIC
                CONFIG_TAB5_VIDEO_PROFILE_HEIGHT=1024
            )
            if(CONFIG_BK_OF_CARPLAY_EMBED_SW_TEST_AUTH)
                target_compile_definitions(${COMPONENT_LIB} PUBLIC
                    BK_OF_CARPLAY_HAS_AUTH_SW=1
                )
            endif()
            target_compile_definitions(${COMPONENT_LIB} PRIVATE
                ESP_PLATFORM=1
                CONFIG_AIRPLAY_PAIRING_CODE="3939"
                CONFIG_MBEDTLS_CHACHAPOLY_C=1
                CONFIG_MBEDTLS_HKDF_C=1
            )
            if(CONFIG_BK_CP_DEBUG_NCM_TAP)
                target_compile_definitions(${COMPONENT_LIB} PRIVATE BK_CP_DEBUG_NCM_TAP=1)
            endif()
            set_source_files_properties(${airplay_srcs} PROPERTIES
                COMPILE_OPTIONS "-Wno-unused-function;-Wno-unused-variable;-Wno-sign-compare")
            set_source_files_properties(
                "airplay/src/mbedtls_chacha20_wrap.c"
                "airplay/src/mbedtls_poly1305_wrap.c"
                "airplay/src/mbedtls_chachapoly_wrap.c"
                PROPERTIES COMPILE_OPTIONS "-O3;-Wno-unused-function;-Wno-unused-variable;-Wno-sign-compare")
        endif()
    else()
        armino_component_register(
            INCLUDE_DIRS "include"
            REQUIRES bk_common bk_port bk_core_event
            PRIV_REQUIRES bk_usb lwip_intf_v2_1 psa_mbedtls bk_decoder bk_gpu avdk_driver avdk_utils bk_display media_service os_source easy_flash
        )
        if(CONFIG_BK_OF_CARPLAY_ENABLE)
            armino_build_get_property(armino_soc ARMINO_SOC)
            string(REGEX REPLACE "_(ap|cp)$" "" _soc_base "${armino_soc}")
            set(_prebuilt_a "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/${armino_soc}/libbk_carplay.a")
            if(NOT EXISTS "${_prebuilt_a}")
                set(_prebuilt_a "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/${_soc_base}/libbk_carplay.a")
            endif()
            if(NOT EXISTS "${_prebuilt_a}")
                message(FATAL_ERROR
                    "Missing prebuilt library for bk_carplay (checked prebuilt/${armino_soc}/ and prebuilt/${_soc_base}/). "
                    "Run './tools/bk fetch-prebuilt --component bk_carplay' first."
                )
            endif()
            add_prebuilt_library(bk_carplay_prebuilt "${_prebuilt_a}"
                REQUIRES bk_common bk_port bk_core_event
                PRIV_REQUIRES bk_usb lwip_intf_v2_1 psa_mbedtls bk_decoder bk_gpu avdk_driver avdk_utils bk_display media_service os_source easy_flash
            )
            target_link_libraries(${COMPONENT_LIB} INTERFACE bk_carplay_prebuilt)
            target_compile_definitions(${COMPONENT_LIB} INTERFACE
                CONFIG_TAB5_VIDEO_PROFILE_HEIGHT=1024
            )
        endif()
    endif()
else()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/bk_carplay_session.c")
        add_library(bk_carplay STATIC
            src/bk_carplay_ncm.c
            src/bk_carplay_display.c
            src/bk_carplay_video_queue.c
            src/bk_carplay_pcm.c
            src/bk_carplay_session.c
            src/bk_carplay_usbmux.c
            src/bk_carplay_lockdown_xml.c
            src/bk_carplay_iap2.c
            src/bk_carplay_airplay_proto.c
            src/bk_carplay_airplay_net.c
            src/bk_carplay_auth_sw.c
        )
        target_include_directories(bk_carplay PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_link_libraries(bk_carplay PUBLIC bk_common bk_port bk_core_event)
    else()
        add_library(bk_carplay INTERFACE)
        target_include_directories(bk_carplay INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_link_libraries(bk_carplay INTERFACE bk_common bk_port bk_core_event)
    endif()
endif()
