set(incs .)
set(srcs ap_main.c)

set(priv_req
    bk_board
    bk_audio_session
    bk_audio_mixer
    bk_cli
    audio_pipeline
    raw_stream
    onboard_speaker_stream
    onboard_mic_stream
    media_service
)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")
