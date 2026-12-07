/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_FACE_NPU_ENGINE_H
#define BK_FACE_NPU_ENGINE_H

#include "face_algo.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BK_FACE_DETECT_MODEL_PATH   "1:/tflite/face_detection_int8_vela.tflite"
#define BK_FACE_VERIFY_MODEL_PATH   "1:/tflite/face_verify_int8_vela.tflite"

#define BK_FACE_FRAME_W             BK_FACE_SP_W
#define BK_FACE_FRAME_H             BK_FACE_SP_H
#define BK_FACE_FRAME_BPP           4U
#define BK_FACE_FRAME_BYTES         (BK_FACE_FRAME_W * BK_FACE_FRAME_H * BK_FACE_FRAME_BPP)
#define BK_FACE_MP_NV12_BYTES       (BK_FACE_MP_W * BK_FACE_MP_H * 3U / 2U)

#define BK_FACE_ALIGNED_W           112U
#define BK_FACE_ALIGNED_H           112U
#define BK_FACE_ALIGNED_RGB_BYTES   (BK_FACE_ALIGNED_W * BK_FACE_ALIGNED_H * 3U)

#define BK_FACE_MAX_DETECTIONS      32U

typedef struct {
    float x1;
    float y1;
    float x2;
    float y2;
    float score;
    bk_face_point_t keypoints[BK_FACE_KEYPOINT_COUNT];
} bk_face_detection_t;

typedef struct {
    bool initialized;
    uint32_t detect_model_size;
    uint32_t verify_model_size;
    uint32_t arena_size;
    uint32_t last_detect_ms;
    uint32_t last_verify_ms;
} bk_face_engine_stats_t;

/**
 * @brief Load detection & verification Vela TFLite models from FatFs into PSRAM
 *        and initialize the Arm Ethos-U65 NPU + shared TFLM tensor arena.
 *
 * @return 0 on success, negative error code on failure.
 */
int bk_face_engine_init(const char *detect_model_path, const char *verify_model_path);

/**
 * @brief Release interpreters, Ethos-U NPU, arena, and model buffers.
 */
void bk_face_engine_deinit(void);

/**
 * @brief Run face detection on a 320x320 BGRX8888 frame.
 *
 * Not thread-safe; invoke from a single dedicated NN worker task.
 *
 * @return 0 on success, negative error code on failure.
 */
int bk_face_engine_detect(const uint8_t *bgrx320,
                          bk_face_detection_t *out_dets,
                          size_t max_dets,
                          size_t *out_count);

/**
 * @brief Align face using VG-Lite GPU (112x112 RGB888) and extract an L2-normalized
 *        512-dim embedding using the verification model.
 *
 * Releases the active detector interpreter before allocating the verifier in the
 * shared tensor arena, and releases the verifier right after inference.
 *
 * @return 0 on success, negative error code on failure.
 */
int bk_face_engine_extract(const uint8_t *bgrx320,
                           const bk_face_detection_t *det,
                           float out_embedding[BK_FACE_EMBEDDING_DIM]);

/**
 * @brief Prefer HD verify: map SP landmarks to MP, align from 1280x720 NV12.
 *
 * @p sp_det keypoints are in SP 320x320 space; they are anisotropically mapped
 * to MP before ArcFace similarity warp. Falls through only via caller fallback.
 */
int bk_face_engine_extract_from_mp(const uint8_t *nv12_mp,
                                   uint32_t mp_w,
                                   uint32_t mp_h,
                                   const bk_face_detection_t *sp_det,
                                   float out_embedding[BK_FACE_EMBEDDING_DIM]);

/**
 * @brief Query engine initialization status, model sizes, and last latencies.
 */
void bk_face_engine_get_stats(bk_face_engine_stats_t *out_stats);

#ifdef __cplusplus
}
#endif

#endif /* BK_FACE_NPU_ENGINE_H */
