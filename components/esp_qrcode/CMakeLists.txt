if(COMMAND armino_component_register)
    set(srcs)
    if(CONFIG_BK_OF_ESP_QRCODE_ENABLE)
        list(APPEND srcs
            "src/esp_qrcode_main.c"
            "src/esp_qrcode_wrapper.c"
            "src/qrcodegen.c"
        )
    endif()
    armino_component_register(
        SRCS "${srcs}"
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "src"
        REQUIRES bk_esp_compat
    )
else()
    add_library(esp_qrcode STATIC
        src/esp_qrcode_main.c
        src/esp_qrcode_wrapper.c
        src/qrcodegen.c
    )
    target_include_directories(esp_qrcode
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_link_libraries(esp_qrcode PUBLIC bk_esp_compat)
endif()
