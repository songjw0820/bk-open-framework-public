set(FACE_EX_DIR "${CMAKE_CURRENT_LIST_DIR}/..")
if(NOT EXISTS "${FACE_EX_DIR}/face_algo.c" AND EXISTS "/work/framework/examples/face_recognition/face_algo.c")
    set(FACE_EX_DIR "/work/framework/examples/face_recognition")
endif()

set(FACE_APP_DIR "${CMAKE_CURRENT_LIST_DIR}")
if(NOT EXISTS "${FACE_APP_DIR}/face_npu_engine.cc" AND EXISTS "${FACE_EX_DIR}/app/face_npu_engine.cc")
    set(FACE_APP_DIR "${FACE_EX_DIR}/app")
endif()

set(incs
    .
    "${FACE_EX_DIR}"
)

set(srcs
    ap_main.c
    "${FACE_APP_DIR}/face_npu_engine.cc"
    "${FACE_APP_DIR}/face_wifi_stream.c"
    "${FACE_EX_DIR}/face_algo.c"
    "${FACE_EX_DIR}/face_ui_osd.c"
)

set(priv_req
    bk_board
    bk_video_frame_pool
    bk_ui_core
    bk_cli
    bk_camera
    bk_display
    bk_encoder
    lwip_intf_v2_1
    avdk_driver
    avdk_utils
    bk_peripheral
    bk_frame_buffer
    bk_gpu
    bk_tflite_micro
    adc_key
    audio_pipeline
    raw_stream
    onboard_speaker_stream
    media_service
    fatfs
)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    TF_LITE_STATIC_MEMORY
    TF_LITE_DISABLE_X86_NEON
    TF_LITE_USE_CTIME
    TF_LITE_USE_GLOBAL_CMATH_FUNCTIONS
    CMSIS_NN
    KERNELS_OPTIMIZED_FOR_SPEED
)
