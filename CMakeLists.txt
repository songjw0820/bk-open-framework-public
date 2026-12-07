cmake_minimum_required(VERSION 3.20)
project(bk_open_framework C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror)

option(BK_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer on host" ON)
if(BK_ENABLE_SANITIZERS AND NOT CMAKE_CROSSCOMPILING)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

enable_testing()

add_subdirectory(components/bk_common)
add_subdirectory(components/bk_port)
add_subdirectory(components/bk_core_event)
add_subdirectory(components/bk_storage)
add_subdirectory(components/bk_health)
add_subdirectory(components/bk_board)
add_subdirectory(components/bk_net)
add_subdirectory(components/bk_modem_ecm)
add_subdirectory(components/bk_button)
add_subdirectory(components/bk_led_effect)
add_subdirectory(components/bk_audio_session)
add_subdirectory(components/bk_audio_mixer)
add_subdirectory(components/bk_video_frame_pool)
add_subdirectory(components/bk_ui_core)
add_subdirectory(components/bk_ai_agent)
add_subdirectory(components/bk_ota)
add_subdirectory(components/bk_esp_compat)
add_subdirectory(components/esp_qrcode)
add_subdirectory(components/esp_schedule)
add_subdirectory(components/bk_modem_uart)
add_subdirectory(components/bk_net_diag)
add_subdirectory(components/bk_carplay)

add_subdirectory(product_components/bk_motion)
add_subdirectory(product_components/bk_robot_face)
add_subdirectory(product_components/bk_battery_policy)
add_subdirectory(plugins/plugin_agora)

add_subdirectory(products/bk7259_robot)

add_executable(test_event_loop components/bk_core_event/tests/test_event_loop.c)
target_link_libraries(test_event_loop PRIVATE bk_core_event bk_port bk_common)
add_test(NAME test_event_loop COMMAND test_event_loop)

add_executable(test_storage_security components/bk_storage/tests/test_storage_security.c)
target_link_libraries(test_storage_security PRIVATE bk_storage bk_port bk_common)
add_test(NAME test_storage_security COMMAND test_storage_security)

add_executable(test_board_caps components/bk_board/tests/test_board_caps.c)
target_link_libraries(test_board_caps PRIVATE bk_board bk_health bk_port bk_common)
add_test(NAME test_board_caps COMMAND test_board_caps)

add_executable(test_net_fsm components/bk_net/tests/test_net_fsm.c)
target_link_libraries(test_net_fsm PRIVATE bk_net bk_storage bk_core_event bk_port bk_common)
add_test(NAME test_net_fsm COMMAND test_net_fsm)

add_executable(test_modem_ecm components/bk_modem_ecm/tests/test_modem_ecm.c)
target_link_libraries(test_modem_ecm PRIVATE bk_modem_ecm bk_net bk_storage bk_core_event bk_port bk_common pthread)
add_test(NAME test_modem_ecm COMMAND test_modem_ecm)

add_executable(example_wifi_scan examples/wifi_scan/main.c)
target_link_libraries(example_wifi_scan PRIVATE bk_net bk_board bk_storage bk_core_event bk_port bk_common)
add_test(NAME example_wifi_scan COMMAND example_wifi_scan)

add_executable(example_ble_wifi_provision examples/ble_wifi_provision/main.c)
target_link_libraries(example_ble_wifi_provision PRIVATE bk_net bk_board bk_storage bk_core_event bk_port bk_common)
add_test(NAME example_ble_wifi_provision COMMAND example_ble_wifi_provision)

add_executable(example_lan_device examples/lan_device/main.c)
target_link_libraries(example_lan_device PRIVATE bk_net bk_board bk_port bk_common)
add_test(NAME example_lan_device COMMAND example_lan_device)

add_executable(test_peripherals_and_media components/bk_button/tests/test_peripherals_and_media.c)
target_link_libraries(test_peripherals_and_media PRIVATE
    bk_button bk_led_effect bk_audio_mixer bk_audio_session
    bk_video_frame_pool bk_ui_core bk_board bk_port bk_common
)
add_test(NAME test_peripherals_and_media COMMAND test_peripherals_and_media)

add_executable(example_audio_player examples/audio_player/main.c)
target_link_libraries(example_audio_player PRIVATE bk_audio_mixer bk_audio_session bk_board bk_port bk_common)
add_test(NAME example_audio_player COMMAND example_audio_player)

add_executable(example_camera_preview examples/camera_preview/main.c)
target_link_libraries(example_camera_preview PRIVATE bk_video_frame_pool bk_ui_core bk_board bk_port bk_common)
add_test(NAME example_camera_preview COMMAND example_camera_preview)

add_executable(example_face_recognition
    examples/face_recognition/main.c
    examples/face_recognition/face_algo.c
    examples/face_recognition/face_ui_osd.c
)
target_include_directories(example_face_recognition PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/examples/face_recognition")
target_link_libraries(example_face_recognition PRIVATE m)
add_test(NAME example_face_recognition COMMAND example_face_recognition)

add_executable(example_peripheral_control examples/peripheral_control/main.c)
target_link_libraries(example_peripheral_control PRIVATE bk_button bk_led_effect bk_board bk_port bk_common)
add_test(NAME example_peripheral_control COMMAND example_peripheral_control)

find_library(BK_HOST_OPUS_LIBRARY NAMES opus opus.0)

add_executable(test_xiaozhi_ota components/bk_ai_agent/tests/test_xiaozhi_ota.c)
target_link_libraries(test_xiaozhi_ota PRIVATE bk_ai_agent bk_net bk_board bk_port bk_common)
add_test(NAME test_xiaozhi_ota COMMAND test_xiaozhi_ota)

add_executable(test_protocol_xiaozhi components/bk_ai_agent/tests/test_protocol_xiaozhi.c)
target_link_libraries(test_protocol_xiaozhi PRIVATE bk_ai_agent bk_audio_session bk_net bk_board bk_port bk_common)
if(BK_HOST_OPUS_LIBRARY)
    add_test(NAME test_protocol_xiaozhi COMMAND test_protocol_xiaozhi)
else()
    message(STATUS "Skipping test_protocol_xiaozhi runtime test: libopus not found")
endif()

add_executable(example_xiaozhi_robot examples/xiaozhi_robot/main.c)
target_link_libraries(example_xiaozhi_robot PRIVATE
    bk_robot_product bk_ai_agent bk_motion bk_robot_face bk_battery_policy plugin_agora
    bk_ui_core bk_audio_session bk_net bk_storage bk_core_event bk_board bk_port bk_common
)
if(BK_HOST_OPUS_LIBRARY)
    add_test(NAME example_xiaozhi_robot COMMAND example_xiaozhi_robot)
else()
    message(STATUS "Skipping example_xiaozhi_robot runtime test: libopus not found")
endif()

add_executable(example_display_lvgl examples/display_lvgl/main.c)
target_link_libraries(example_display_lvgl PRIVATE bk_robot_face bk_ui_core bk_board bk_port bk_common)
add_test(NAME example_display_lvgl COMMAND example_display_lvgl)

add_executable(example_qrcode_display examples/qrcode_display/main.c)
target_link_libraries(example_qrcode_display PRIVATE esp_qrcode bk_esp_compat bk_port bk_common)
add_test(NAME example_qrcode_display COMMAND example_qrcode_display)

add_executable(test_ota_fsm components/bk_ota/tests/test_ota_fsm.c)
target_link_libraries(test_ota_fsm PRIVATE bk_ota bk_storage bk_board bk_port bk_common)
add_test(NAME test_ota_fsm COMMAND test_ota_fsm)

include(components/bk_esp_compat/cmake/bk_esp_idf_compat.cmake)
add_subdirectory(components/bk_esp_compat/tests/mock_espressif_comp)

add_executable(test_esp_compat components/bk_esp_compat/tests/test_esp_compat.c)
target_link_libraries(test_esp_compat PRIVATE mock_espressif_comp bk_esp_compat bk_port bk_common)
add_test(NAME test_esp_compat COMMAND test_esp_compat)

add_executable(test_esp_i2c components/bk_esp_compat/tests/test_esp_i2c.c)
target_link_libraries(test_esp_i2c PRIVATE bk_esp_compat bk_port bk_common)
add_test(NAME test_esp_i2c COMMAND test_esp_i2c)

add_executable(test_esp_qrcode components/esp_qrcode/tests/test_esp_qrcode.c)
target_link_libraries(test_esp_qrcode PRIVATE esp_qrcode bk_esp_compat bk_port bk_common)
add_test(NAME test_esp_qrcode COMMAND test_esp_qrcode)

add_executable(test_esp_schedule components/esp_schedule/tests/test_esp_schedule.c)
target_link_libraries(test_esp_schedule PRIVATE esp_schedule bk_esp_compat bk_storage bk_port bk_common)
add_test(NAME test_esp_schedule COMMAND test_esp_schedule)

add_executable(test_modem_uart components/bk_modem_uart/tests/test_modem_uart.c)
target_link_libraries(test_modem_uart PRIVATE bk_modem_uart bk_port bk_common pthread)
add_test(NAME test_modem_uart COMMAND test_modem_uart)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_net_diag/src/bk_net_diag.c")
    add_executable(test_net_diag components/bk_net_diag/tests/test_net_diag.c)
    target_link_libraries(test_net_diag PRIVATE bk_net_diag bk_port bk_common pthread)
    add_test(NAME test_net_diag COMMAND test_net_diag)
else()
    set(_net_diag_hdr_test "${CMAKE_CURRENT_BINARY_DIR}/test_net_diag_headers.c")
    file(WRITE "${_net_diag_hdr_test}"
        "#include \"bk_net_diag.h\"\n"
        "int main(void) {\n"
        "    bk_net_diag_check_cfg_t c = {0};\n"
        "    bk_net_diag_dl_cfg_t d = {0};\n"
        "    return (sizeof(c) > 0 && sizeof(d) > 0) ? 0 : 1;\n"
        "}\n"
    )
    add_executable(test_net_diag_headers "${_net_diag_hdr_test}")
    target_link_libraries(test_net_diag_headers PRIVATE bk_net_diag bk_common)
    add_test(NAME test_net_diag_headers COMMAND test_net_diag_headers)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_carplay/src/bk_carplay_session.c")
    add_executable(test_bk_carplay components/bk_carplay/tests/test_bk_carplay.c)
    target_link_libraries(test_bk_carplay PRIVATE bk_carplay bk_port bk_common)
    add_test(NAME test_bk_carplay COMMAND test_bk_carplay)

    add_executable(example_carplay examples/carplay/main.c)
    target_link_libraries(example_carplay PRIVATE bk_carplay bk_port bk_common)
    add_test(NAME example_carplay COMMAND example_carplay)
else()
    set(_carplay_hdr_test "${CMAKE_CURRENT_BINARY_DIR}/test_bk_carplay_headers.c")
    file(WRITE "${_carplay_hdr_test}"
        "#include \"bk_carplay.h\"\n"
        "#include \"bk_carplay_airplay.h\"\n"
        "#include \"bk_carplay_display.h\"\n"
        "#include \"bk_carplay_iap2.h\"\n"
        "#include \"bk_carplay_lockdown.h\"\n"
        "#include \"bk_carplay_ncm.h\"\n"
        "#include \"bk_carplay_pcm.h\"\n"
        "#include \"bk_carplay_usbmux.h\"\n"
        "#include \"bk_carplay_video_hw.h\"\n"
        "#include \"bk_carplay_video_queue.h\"\n"
        "int main(void) {\n"
        "    bk_cp_config_t cfg = {0};\n"
        "    bk_cp_status_t st = {0};\n"
        "    return (sizeof(cfg) > 0 && sizeof(st) > 0) ? 0 : 1;\n"
        "}\n"
    )
    add_executable(test_bk_carplay_headers "${_carplay_hdr_test}")
    target_link_libraries(test_bk_carplay_headers PRIVATE bk_carplay bk_common)
    add_test(NAME test_bk_carplay_headers COMMAND test_bk_carplay_headers)
endif()

add_executable(test_robot_link
    examples/xiaozhi_robot/tests/test_robot_link.c
    examples/xiaozhi_robot/app/robot_link.c)
target_include_directories(test_robot_link PRIVATE examples/xiaozhi_robot/app)
target_link_libraries(test_robot_link PRIVATE bk_port bk_common pthread)
add_test(NAME test_robot_link COMMAND test_robot_link)

# Compile & verify ALL BK7259 target code paths (bk_port_bk7259.c + mbedTLS wss:// + <modules/opus.h> + all components & robot product)
add_executable(test_bk7259_target_adapter
    tests/test_bk7259_target_adapter.c
    components/bk_port/bk7259_v4/bk_port_bk7259.c
    components/bk_ai_agent/transport_websocket/src/bk_ws_transport.c
    components/bk_ai_agent/protocol_xiaozhi/src/bk_protocol_xiaozhi.c
    components/bk_audio_session/src/bk_audio_session.c
    components/bk_audio_mixer/src/bk_audio_mixer.c
    components/bk_video_frame_pool/src/bk_video_frame_pool.c
    components/bk_ui_core/src/bk_ui_core.c
    components/bk_board/src/bk_board.c
    components/bk_health/src/bk_health.c
    components/bk_button/src/bk_button.c
    components/bk_led_effect/src/bk_led_effect.c
    components/bk_net/src/bk_net.c
    components/bk_net/src/bk_provision.c
    components/bk_net/src/bk_lan.c
    components/bk_storage/src/bk_storage.c
    components/bk_core_event/src/bk_core_event.c
    components/bk_ota/src/bk_ota.c
    components/bk_esp_compat/src/bk_esp_compat.c
    product_components/bk_motion/src/bk_motion.c
    product_components/bk_robot_face/src/bk_robot_face.c
    product_components/bk_battery_policy/src/bk_battery_policy.c
    plugins/plugin_agora/src/bk_plugin_agora.c
    products/bk7259_robot/src/bk_robot_product.c
)
target_compile_definitions(test_bk7259_target_adapter PRIVATE BK_OF_BUILDING_TARGET_BK7259=1)
target_include_directories(test_bk7259_target_adapter PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/armino_sdk_stub/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_port/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_ai_agent/transport_websocket/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_ai_agent/protocol_xiaozhi/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_audio_session/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_audio_mixer/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_video_frame_pool/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_ui_core/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_board/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_health/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_button/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_led_effect/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_net/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_storage/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_core_event/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_ota/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/components/bk_esp_compat/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/product_components/bk_motion/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/product_components/bk_robot_face/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/product_components/bk_battery_policy/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/plugins/plugin_agora/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/products/bk7259_robot/include"
)
target_link_libraries(test_bk7259_target_adapter PRIVATE bk_common pthread)
add_test(NAME test_bk7259_target_adapter COMMAND test_bk7259_target_adapter)
