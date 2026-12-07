if(COMMAND armino_component_register)
    set(srcs)
    if(CONFIG_ESP_SCHEDULE_ENABLE)
        list(APPEND srcs
            "src/esp_schedule.c"
            "src/esp_schedule_nvs.c"
            "src/esp_schedule_port.c"
        )
        if(NOT CONFIG_ESP_SCHEDULE_DISABLE_DEFAULT_PORT)
            list(APPEND srcs
                "src/esp_schedule_default.c"
                "port/esp/log.c"
                "port/esp/mem.c"
                "port/esp/nvs.c"
                "port/esp/time.c"
                "port/esp/timer.c"
            )
        endif()
    endif()
    armino_component_register(
        SRCS "${srcs}"
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "src"
        REQUIRES bk_esp_compat bk_port bk_common
    )
else()
    add_library(esp_schedule STATIC
        src/esp_schedule.c
        src/esp_schedule_nvs.c
        src/esp_schedule_port.c
        src/esp_schedule_default.c
        port/esp/log.c
        port/esp/mem.c
        port/esp/nvs.c
        port/esp/time.c
        port/esp/timer.c
    )
    target_include_directories(esp_schedule
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_link_libraries(esp_schedule PUBLIC bk_esp_compat bk_port bk_common)
endif()
