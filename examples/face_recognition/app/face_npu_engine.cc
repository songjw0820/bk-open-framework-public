/* SPDX-License-Identifier: Apache-2.0 */
#include "face_npu_engine.h"

#include <math.h>
#include <new>
#include <stdint.h>
#include <string.h>

#if defined(__ARM_FEATURE_MVE)
#include <arm_mve.h>
#endif

extern "C" {
#include <cache.h>
#include <components/bk_frame_buffer.h>
#include <components/bk_gpu.h>
#include <components/log.h>
#include <modules/vg_lite_gpu/vg_lite.h>
#include <os/mem.h>
#include <os/os.h>

#include "bk_ethosu.h"
#include "ff.h"
#include "gpu_core.h"
}

#include "tensorflow/lite/c/common.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"

static char kTag[] = "face_npu";
#define TAG kTag
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

namespace {

constexpr uint32_t kEthosUScratchBytes     = 80U * 1024U;
constexpr uint32_t kSharedArenaBytes       = 750U * 1024U;
constexpr uint32_t kFileReadChunkBytes     = 4096U;
constexpr float    kDetectThreshold        = 0.5f;
constexpr float    kNmsThreshold           = 0.4f;
constexpr size_t   kDetectTopkCandidates   = 32U;
constexpr int      kDetectNumAnchors       = 2;
constexpr int      kDetectStrides[3]       = { 8, 16, 32 };
constexpr int      kDetectFeatureCounts[3] = { 3200, 800, 200 };

struct StrideTensors {
    const TfLiteTensor *score     = nullptr;
    const TfLiteTensor *bbox      = nullptr;
    const TfLiteTensor *keypoints = nullptr;
};

struct Candidate {
    bk_face_detection_t det;
    uint32_t order;
};

struct EngineState {
    bool initialized = false;
    bool ethosu_ready = false;

    uint8_t *detect_model_buf = nullptr;
    uint32_t detect_model_size = 0U;
    const tflite::Model *detect_model = nullptr;

    uint8_t *verify_model_buf = nullptr;
    uint32_t verify_model_size = 0U;
    const tflite::Model *verify_model = nullptr;

    void *scratch_raw = nullptr;
    uint8_t *scratch_aligned = nullptr;

    void *arena_raw = nullptr;
    uint8_t *arena_aligned = nullptr;

    Candidate *candidates = nullptr;
    uint8_t *aligned_rgb = nullptr;

    alignas(tflite::MicroMutableOpResolver<5>) uint8_t resolver_storage[sizeof(tflite::MicroMutableOpResolver<5>)];
    tflite::MicroMutableOpResolver<5> *resolver = nullptr;

    alignas(tflite::MicroInterpreter) uint8_t interp_storage[sizeof(tflite::MicroInterpreter)];
    tflite::MicroInterpreter *active_interp = nullptr;
    bool active_is_detector = false;

    StrideTensors detect_heads[3];

    uint32_t last_detect_ms = 0U;
    uint32_t last_verify_ms = 0U;
};

static EngineState s_eng;

static uint8_t *align16(void *ptr)
{
    uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    return reinterpret_cast<uint8_t *>((addr + 15U) & ~static_cast<uintptr_t>(15U));
}

static void *alloc_ethosu_scratch(size_t bytes)
{
#if defined(CONFIG_ROBOT_R2) && CONFIG_ROBOT_R2
    return bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, static_cast<uint32_t>(bytes));
#else
    return hsram_malloc(bytes);
#endif
}

static void free_ethosu_scratch(void *ptr)
{
    if (ptr == nullptr) {
        return;
    }
#if defined(CONFIG_ROBOT_R2) && CONFIG_ROBOT_R2
    bk_frame_buffer_free(ptr);
#else
    hsram_free(ptr);
#endif
}

static void release_active_interpreter()
{
    if (s_eng.active_interp != nullptr) {
        s_eng.active_interp->~MicroInterpreter();
        s_eng.active_interp = nullptr;
        s_eng.active_is_detector = false;
    }
    for (int i = 0; i < 3; i++) {
        s_eng.detect_heads[i] = StrideTensors{};
    }
}

static int load_model_from_sd(const char *path, uint8_t **out_buf, uint32_t *out_size)
{
    if (path == nullptr || out_buf == nullptr || out_size == nullptr) {
        return -1;
    }

    FIL *fp = static_cast<FIL *>(os_malloc(sizeof(FIL)));
    if (fp == nullptr) {
        LOGE("os_malloc(FIL) failed for %s\r\n", path);
        return -2;
    }

    FRESULT fr = f_open(fp, path, FA_READ);
    if (fr != FR_OK) {
        LOGE("f_open(%s) failed fr=%d (ensure model exists on SD-NAND)\r\n", path, static_cast<int>(fr));
        os_free(fp);
        return -3;
    }

    const FSIZE_t fsize = f_size(fp);
    if (fsize == 0U || fsize > (8U * 1024U * 1024U)) {
        LOGE("invalid model size %u for %s\r\n", static_cast<unsigned>(fsize), path);
        (void)f_close(fp);
        os_free(fp);
        return -4;
    }

    uint8_t *buf = static_cast<uint8_t *>(
        bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, static_cast<uint32_t>(fsize)));
    if (buf == nullptr) {
        LOGE("PSRAM malloc %u bytes failed for %s\r\n", static_cast<unsigned>(fsize), path);
        (void)f_close(fp);
        os_free(fp);
        return -5;
    }

    uint32_t total_read = 0U;
    while (total_read < static_cast<uint32_t>(fsize)) {
        const uint32_t remain = static_cast<uint32_t>(fsize) - total_read;
        const UINT to_read = (remain > kFileReadChunkBytes) ? kFileReadChunkBytes : remain;
        UINT br = 0U;
        fr = f_read(fp, buf + total_read, to_read, &br);
        if (fr != FR_OK || br == 0U) {
            LOGE("f_read(%s) failed fr=%d read=%u/%u\r\n",
                 path, static_cast<int>(fr),
                 static_cast<unsigned>(total_read),
                 static_cast<unsigned>(fsize));
            bk_frame_buffer_free(buf);
            (void)f_close(fp);
            os_free(fp);
            return -6;
        }
        total_read += static_cast<uint32_t>(br);
    }

    (void)f_close(fp);
    os_free(fp);

    *out_buf = buf;
    *out_size = total_read;
    LOGI("loaded %s (%u bytes, free_psram=%u)\r\n",
         path, static_cast<unsigned>(total_read),
         static_cast<unsigned>(rtos_get_psram_free_heap_size()));
    return 0;
}

static inline float tensor_value(const TfLiteTensor *t, int idx)
{
    if (t->type == kTfLiteInt8) {
        return (static_cast<float>(t->data.int8[idx]) -
                static_cast<float>(t->params.zero_point)) *
               t->params.scale;
    }
    return t->data.f[idx];
}

static inline float keypoint_tensor_value(const TfLiteTensor *t, int idx, int channel, int stride)
{
    int flat_index = idx * 10 + channel;
    const int H = static_cast<int>(BK_FACE_FRAME_H) / stride;
    const int W = static_cast<int>(BK_FACE_FRAME_W) / stride;
    const int C_pre = kDetectNumAnchors * 10; /* 20 */

    /* Stride-16 layout quirk: H == W == C_pre == 20 */
    if (H == W && W == C_pre) {
        const int h = flat_index / (W * C_pre);
        const int rem = flat_index % (W * C_pre);
        const int w = rem / C_pre;
        const int c = rem % C_pre;
        flat_index = (c * H + h) * W + w;
    }
    return tensor_value(t, flat_index);
}

static void convert_bgrx320_to_rgb_int8(const uint8_t *src, int8_t *dst)
{
    const size_t num_pixels = static_cast<size_t>(BK_FACE_FRAME_W) * BK_FACE_FRAME_H;
    size_t i = 0U;

#if defined(__ARM_FEATURE_MVE)
    static const uint8_t k_offsets[16] = {
        0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, 42, 45
    };
    const uint8x16_t offs = vld1q_u8(k_offsets);
    uint8_t *udst = reinterpret_cast<uint8_t *>(dst);

    for (; i + 16U <= num_pixels; i += 16U) {
        uint8x16x4_t px = vld4q_u8(src + i * 4U);
        uint8x16_t b = vsubq_n_u8(px.val[0], 128U);
        uint8x16_t g = vsubq_n_u8(px.val[1], 128U);
        uint8x16_t r = vsubq_n_u8(px.val[2], 128U);

        uint8_t *out = udst + i * 3U;
        vstrbq_scatter_offset_u8(out + 0U, offs, r);
        vstrbq_scatter_offset_u8(out + 1U, offs, g);
        vstrbq_scatter_offset_u8(out + 2U, offs, b);
    }
#endif

    for (; i < num_pixels; i++) {
        const uint8_t *s = src + i * 4U;
        int8_t *d = dst + i * 3U;
        d[0] = static_cast<int8_t>(static_cast<int>(s[2]) - 128); /* R */
        d[1] = static_cast<int8_t>(static_cast<int>(s[1]) - 128); /* G */
        d[2] = static_cast<int8_t>(static_cast<int>(s[0]) - 128); /* B */
    }
}

static void convert_rgb_u8_to_int8(const uint8_t *src, int8_t *dst, size_t nbytes)
{
    size_t i = 0U;
    uint8_t *udst = reinterpret_cast<uint8_t *>(dst);

#if defined(__ARM_FEATURE_MVE)
    for (; i + 16U <= nbytes; i += 16U) {
        uint8x16_t v = vld1q_u8(src + i);
        vst1q_u8(udst + i, vsubq_n_u8(v, 128U));
    }
#endif

    for (; i < nbytes; i++) {
        udst[i] = static_cast<uint8_t>(static_cast<int>(src[i]) - 128);
    }
}

static bool bind_detector_outputs(tflite::MicroInterpreter *interp)
{
    if (interp->outputs_size() != 9U) {
        LOGE("detector expected 9 outputs, got %u\r\n", static_cast<unsigned>(interp->outputs_size()));
        return false;
    }

    for (int i = 0; i < 3; i++) {
        s_eng.detect_heads[i] = StrideTensors{};
    }

    for (size_t i = 0U; i < interp->outputs_size(); i++) {
        const TfLiteTensor *t = interp->output(i);
        if (t == nullptr || t->dims == nullptr || t->dims->size != 3) {
            continue;
        }
        const int feat = t->dims->data[1];
        const int ch = t->dims->data[2];

        for (int s = 0; s < 3; s++) {
            if (feat == kDetectFeatureCounts[s]) {
                if (ch == 1) {
                    s_eng.detect_heads[s].score = t;
                } else if (ch == 4) {
                    s_eng.detect_heads[s].bbox = t;
                } else if (ch == 10) {
                    s_eng.detect_heads[s].keypoints = t;
                }
                break;
            }
        }
    }

    for (int s = 0; s < 3; s++) {
        if (s_eng.detect_heads[s].score == nullptr ||
            s_eng.detect_heads[s].bbox == nullptr ||
            s_eng.detect_heads[s].keypoints == nullptr) {
            LOGE("detector failed to bind stride %d output tensors\r\n", kDetectStrides[s]);
            return false;
        }
    }
    return true;
}

static int ensure_detector_active()
{
    if (s_eng.active_interp != nullptr && s_eng.active_is_detector) {
        return 0;
    }
    release_active_interpreter();

    s_eng.active_interp = new (s_eng.interp_storage) tflite::MicroInterpreter(
        s_eng.detect_model, *s_eng.resolver, s_eng.arena_aligned, kSharedArenaBytes);

    if (s_eng.active_interp->AllocateTensors() != kTfLiteOk) {
        LOGE("detector AllocateTensors() failed\r\n");
        release_active_interpreter();
        return -1;
    }

    const TfLiteTensor *in = s_eng.active_interp->input(0);
    if (in == nullptr || in->type != kTfLiteInt8 ||
        in->dims == nullptr || in->dims->size != 4 ||
        in->dims->data[1] != static_cast<int>(BK_FACE_FRAME_H) ||
        in->dims->data[2] != static_cast<int>(BK_FACE_FRAME_W) ||
        in->dims->data[3] != 3) {
        LOGE("detector input tensor shape/type mismatch\r\n");
        release_active_interpreter();
        return -2;
    }

    if (!bind_detector_outputs(s_eng.active_interp)) {
        release_active_interpreter();
        return -3;
    }

    s_eng.active_is_detector = true;
    return 0;
}

static float calc_iou(const bk_face_detection_t &a, const bk_face_detection_t &b)
{
    const float x1 = (a.x1 > b.x1) ? a.x1 : b.x1;
    const float y1 = (a.y1 > b.y1) ? a.y1 : b.y1;
    const float x2 = (a.x2 < b.x2) ? a.x2 : b.x2;
    const float y2 = (a.y2 < b.y2) ? a.y2 : b.y2;

    const float w = (x2 - x1 + 1.0f > 0.0f) ? (x2 - x1 + 1.0f) : 0.0f;
    const float h = (y2 - y1 + 1.0f > 0.0f) ? (y2 - y1 + 1.0f) : 0.0f;
    const float inter = w * h;

    const float aw = (a.x2 - a.x1 + 1.0f > 0.0f) ? (a.x2 - a.x1 + 1.0f) : 0.0f;
    const float ah = (a.y2 - a.y1 + 1.0f > 0.0f) ? (a.y2 - a.y1 + 1.0f) : 0.0f;
    const float bw = (b.x2 - b.x1 + 1.0f > 0.0f) ? (b.x2 - b.x1 + 1.0f) : 0.0f;
    const float bh = (b.y2 - b.y1 + 1.0f > 0.0f) ? (b.y2 - b.y1 + 1.0f) : 0.0f;

    const float denom = aw * ah + bw * bh - inter;
    return (denom > 1e-6f) ? (inter / denom) : 0.0f;
}

static float clampf(float v, float lo, float hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static int align_face_vg_lite(const uint8_t *src_pixels,
                              uint32_t src_w,
                              uint32_t src_h,
                              vg_lite_buffer_format_t src_format,
                              vg_lite_buffer_format_t dst_format,
                              const bk_face_point_t keypoints[BK_FACE_KEYPOINT_COUNT],
                              uint8_t *dst_rgb112)
{
    float m[6] = { 0 };
    if (!bk_face_estimate_similarity(keypoints, m)) {
        LOGE("similarity transform failed (degenerate keypoints)\r\n");
        return -1;
    }

    vg_lite_matrix_t vg_mat;
    os_memset(&vg_mat, 0, sizeof(vg_mat));
    vg_mat.m[0][0] = m[0]; vg_mat.m[0][1] = m[1]; vg_mat.m[0][2] = m[2];
    vg_mat.m[1][0] = m[3]; vg_mat.m[1][1] = m[4]; vg_mat.m[1][2] = m[5];
    vg_mat.m[2][0] = 0.0f; vg_mat.m[2][1] = 0.0f; vg_mat.m[2][2] = 1.0f;

    if (bk_gpu_global_lock() != BK_OK) {
        LOGE("bk_gpu_global_lock failed\r\n");
        return -2;
    }

    vg_lite_buffer_t src_buf;
    vg_lite_buffer_t dst_buf;
    os_memset(&src_buf, 0, sizeof(src_buf));
    os_memset(&dst_buf, 0, sizeof(dst_buf));

    src_buf.width = src_w;
    src_buf.height = src_h;
    src_buf.format = src_format;
    src_buf.tiled = VG_LITE_LINEAR;
    src_buf.image_mode = VG_LITE_NORMAL_IMAGE_MODE;
    src_buf.compress_mode = VG_LITE_DEC_DISABLE;
    if (src_format == VG_LITE_NV12) {
        src_buf.stride = static_cast<vg_lite_int32_t>(src_w);
        src_buf.yuv.uv_stride = src_w;
        src_buf.yuv.uv_height = src_h / 2U;
    }

    dst_buf.width = BK_FACE_ALIGNED_W;
    dst_buf.height = BK_FACE_ALIGNED_H;
    /* SDK maps BK RGB888 -> VG_LITE_BGR888 (CPU [R,G,B]); SP BGRX path keeps RGB888. */
    dst_buf.format = dst_format;
    dst_buf.tiled = VG_LITE_LINEAR;
    dst_buf.image_mode = VG_LITE_NORMAL_IMAGE_MODE;
    dst_buf.compress_mode = VG_LITE_DEC_DISABLE;

    bool src_alloc = false;
    bool dst_alloc = false;
    int rc = 0;
    void *y_plane = const_cast<uint8_t *>(src_pixels);
    void *uv_plane = nullptr;
    if (src_format == VG_LITE_NV12) {
        uv_plane = const_cast<uint8_t *>(src_pixels + (src_w * src_h));
    }

    vg_lite_error_t err = vg_lite_allocate_with_data(
        &src_buf, y_plane, uv_plane, nullptr, nullptr);
    if (err != VG_LITE_SUCCESS) {
        LOGE("vg_lite_allocate_with_data(src) err=%d fmt=%d\r\n",
             static_cast<int>(err), static_cast<int>(src_format));
        rc = -3;
        goto cleanup;
    }
    src_alloc = true;

    err = vg_lite_allocate_with_data(&dst_buf, dst_rgb112, nullptr, nullptr, nullptr);
    if (err != VG_LITE_SUCCESS) {
        LOGE("vg_lite_allocate_with_data(dst) err=%d\r\n", static_cast<int>(err));
        rc = -4;
        goto cleanup;
    }
    dst_alloc = true;

    /* Ensure no dirty cache lines overwrite GPU DMA output in dst_rgb112 */
    (void)arch_dcache_flush_range(dst_rgb112, BK_FACE_ALIGNED_RGB_BYTES);

    err = vg_lite_blit(&dst_buf, &src_buf, &vg_mat,
                       VG_LITE_BLEND_NONE, 0, VG_LITE_FILTER_LINEAR);
    if (err != VG_LITE_SUCCESS) {
        LOGE("vg_lite_blit err=%d\r\n", static_cast<int>(err));
        rc = -5;
        goto cleanup;
    }

    err = vg_lite_finish();
    if (err != VG_LITE_SUCCESS) {
        LOGE("vg_lite_finish err=%d\r\n", static_cast<int>(err));
        rc = -6;
        goto cleanup;
    }

    /* Invalidate D-Cache so CPU reads fresh GPU-aligned 112x112 RGB pixels from PSRAM */
    (void)arch_dcache_invd_range(dst_rgb112, BK_FACE_ALIGNED_RGB_BYTES);

cleanup:
    if (dst_alloc) {
        (void)vg_lite_free_without_free_data(&dst_buf);
    }
    if (src_alloc) {
        (void)vg_lite_free_without_free_data(&src_buf);
    }
    if (bk_gpu_global_unlock() != BK_OK) {
        LOGW("bk_gpu_global_unlock failed\r\n");
    }
    return rc;
}

static int run_verify_on_aligned_rgb(float out_embedding[BK_FACE_EMBEDDING_DIM])
{
    /* Release detector before instantiating verifier in the shared 750 KiB arena */
    release_active_interpreter();

    s_eng.active_interp = new (s_eng.interp_storage) tflite::MicroInterpreter(
        s_eng.verify_model, *s_eng.resolver, s_eng.arena_aligned, kSharedArenaBytes);

    int rc = 0;
    TfLiteTensor *in = nullptr;
    const TfLiteTensor *out = nullptr;
    size_t elem_count = 1U;

    if (s_eng.active_interp->AllocateTensors() != kTfLiteOk) {
        LOGE("verifier AllocateTensors() failed\r\n");
        rc = -3;
        goto done;
    }

    in = s_eng.active_interp->input(0);
    if (in == nullptr || in->type != kTfLiteInt8 ||
        in->dims == nullptr || in->dims->size != 4 ||
        in->bytes != BK_FACE_ALIGNED_RGB_BYTES) {
        LOGE("verifier input tensor mismatch (bytes=%u)\r\n",
             in ? static_cast<unsigned>(in->bytes) : 0U);
        rc = -4;
        goto done;
    }

    convert_rgb_u8_to_int8(s_eng.aligned_rgb, in->data.int8, BK_FACE_ALIGNED_RGB_BYTES);

    if (s_eng.active_interp->Invoke() != kTfLiteOk) {
        LOGE("verifier Invoke() failed\r\n");
        rc = -5;
        goto done;
    }

    out = s_eng.active_interp->output(0);
    if (out == nullptr || out->dims == nullptr) {
        LOGE("verifier output tensor missing\r\n");
        rc = -6;
        goto done;
    }

    for (int d = 0; d < out->dims->size; d++) {
        elem_count *= static_cast<size_t>(out->dims->data[d]);
    }
    if (elem_count != BK_FACE_EMBEDDING_DIM) {
        LOGE("verifier output dim mismatch: got %u expected %u\r\n",
             static_cast<unsigned>(elem_count),
             static_cast<unsigned>(BK_FACE_EMBEDDING_DIM));
        rc = -7;
        goto done;
    }

    for (size_t i = 0U; i < BK_FACE_EMBEDDING_DIM; i++) {
        out_embedding[i] = tensor_value(out, static_cast<int>(i));
    }

    if (!bk_face_l2_normalize(out_embedding, out_embedding, BK_FACE_EMBEDDING_DIM)) {
        LOGE("verifier embedding L2 normalization failed\r\n");
        rc = -8;
        goto done;
    }

done:
    release_active_interpreter();
    return rc;
}

} /* namespace */

extern "C" int bk_face_engine_init(const char *detect_model_path, const char *verify_model_path)
{
    if (s_eng.initialized) {
        return 0;
    }
    if (detect_model_path == nullptr || verify_model_path == nullptr) {
        return -1;
    }

    if (load_model_from_sd(detect_model_path, &s_eng.detect_model_buf, &s_eng.detect_model_size) != 0) {
        bk_face_engine_deinit();
        return -2;
    }
    if (load_model_from_sd(verify_model_path, &s_eng.verify_model_buf, &s_eng.verify_model_size) != 0) {
        bk_face_engine_deinit();
        return -3;
    }

    s_eng.detect_model = tflite::GetModel(s_eng.detect_model_buf);
    s_eng.verify_model = tflite::GetModel(s_eng.verify_model_buf);
    if (s_eng.detect_model == nullptr || s_eng.detect_model->version() != TFLITE_SCHEMA_VERSION ||
        s_eng.verify_model == nullptr || s_eng.verify_model->version() != TFLITE_SCHEMA_VERSION) {
        LOGE("TFLite schema version mismatch (expected %d)\r\n", static_cast<int>(TFLITE_SCHEMA_VERSION));
        bk_face_engine_deinit();
        return -4;
    }

    s_eng.scratch_raw = alloc_ethosu_scratch(kEthosUScratchBytes + 16U);
    if (s_eng.scratch_raw == nullptr) {
        LOGE("Ethos-U scratch alloc %u bytes failed\r\n", static_cast<unsigned>(kEthosUScratchBytes));
        bk_face_engine_deinit();
        return -5;
    }
    s_eng.scratch_aligned = align16(s_eng.scratch_raw);

    if (bk_ethosu_init(s_eng.scratch_aligned, kEthosUScratchBytes) != 0) {
        LOGE("bk_ethosu_init failed\r\n");
        bk_face_engine_deinit();
        return -6;
    }
    s_eng.ethosu_ready = true;

    s_eng.arena_raw = bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, kSharedArenaBytes + 16U);
    if (s_eng.arena_raw == nullptr) {
        LOGE("shared tensor arena alloc %u bytes failed\r\n", static_cast<unsigned>(kSharedArenaBytes));
        bk_face_engine_deinit();
        return -7;
    }
    s_eng.arena_aligned = align16(s_eng.arena_raw);

    s_eng.candidates = static_cast<Candidate *>(
        bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, kDetectTopkCandidates * sizeof(Candidate)));
    s_eng.aligned_rgb = static_cast<uint8_t *>(
        bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, BK_FACE_ALIGNED_RGB_BYTES));
    if (s_eng.candidates == nullptr || s_eng.aligned_rgb == nullptr) {
        LOGE("PSRAM scratch buffers alloc failed\r\n");
        bk_face_engine_deinit();
        return -8;
    }

    if (s_eng.resolver == nullptr) {
        s_eng.resolver = new (s_eng.resolver_storage) tflite::MicroMutableOpResolver<5>();
        if (s_eng.resolver->AddEthosU() != kTfLiteOk) {
            LOGE("AddEthosU op registration failed\r\n");
            s_eng.resolver = nullptr;
            bk_face_engine_deinit();
            return -9;
        }
    }

    if (ensure_detector_active() != 0) {
        bk_face_engine_deinit();
        return -10;
    }

    s_eng.initialized = true;
    LOGI("NPU engine ready: det=%uB ver=%uB arena=%uB scratch=%uB free_psram=%uB\r\n",
         static_cast<unsigned>(s_eng.detect_model_size),
         static_cast<unsigned>(s_eng.verify_model_size),
         static_cast<unsigned>(kSharedArenaBytes),
         static_cast<unsigned>(kEthosUScratchBytes),
         static_cast<unsigned>(rtos_get_psram_free_heap_size()));
    return 0;
}

extern "C" void bk_face_engine_deinit(void)
{
    release_active_interpreter();

    if (s_eng.ethosu_ready) {
        bk_ethosu_deinit();
        s_eng.ethosu_ready = false;
    }

    if (s_eng.aligned_rgb != nullptr) {
        bk_frame_buffer_free(s_eng.aligned_rgb);
        s_eng.aligned_rgb = nullptr;
    }
    if (s_eng.candidates != nullptr) {
        bk_frame_buffer_free(s_eng.candidates);
        s_eng.candidates = nullptr;
    }
    if (s_eng.arena_raw != nullptr) {
        bk_frame_buffer_free(s_eng.arena_raw);
        s_eng.arena_raw = nullptr;
        s_eng.arena_aligned = nullptr;
    }
    if (s_eng.scratch_raw != nullptr) {
        free_ethosu_scratch(s_eng.scratch_raw);
        s_eng.scratch_raw = nullptr;
        s_eng.scratch_aligned = nullptr;
    }
    if (s_eng.verify_model_buf != nullptr) {
        bk_frame_buffer_free(s_eng.verify_model_buf);
        s_eng.verify_model_buf = nullptr;
        s_eng.verify_model_size = 0U;
        s_eng.verify_model = nullptr;
    }
    if (s_eng.detect_model_buf != nullptr) {
        bk_frame_buffer_free(s_eng.detect_model_buf);
        s_eng.detect_model_buf = nullptr;
        s_eng.detect_model_size = 0U;
        s_eng.detect_model = nullptr;
    }
    s_eng.initialized = false;
}

extern "C" int bk_face_engine_detect(const uint8_t *bgrx320,
                                     bk_face_detection_t *out_dets,
                                     size_t max_dets,
                                     size_t *out_count)
{
    if (out_count != nullptr) {
        *out_count = 0U;
    }
    if (!s_eng.initialized || bgrx320 == nullptr || out_dets == nullptr || max_dets == 0U) {
        return -1;
    }

    if (ensure_detector_active() != 0) {
        return -2;
    }

    const uint32_t t0 = rtos_get_time();

    TfLiteTensor *in = s_eng.active_interp->input(0);
    convert_bgrx320_to_rgb_int8(bgrx320, in->data.int8);

    if (s_eng.active_interp->Invoke() != kTfLiteOk) {
        LOGE("detector Invoke() failed\r\n");
        return -3;
    }

    size_t cand_count = 0U;
    uint32_t order_seq = 0U;

    for (int s_idx = 0; s_idx < 3; s_idx++) {
        const int stride = kDetectStrides[s_idx];
        const int feat_cnt = kDetectFeatureCounts[s_idx];
        const int cols = static_cast<int>(BK_FACE_FRAME_W) / stride;
        const StrideTensors &head = s_eng.detect_heads[s_idx];

        for (int idx = 0; idx < feat_cnt; idx++) {
            const float score = tensor_value(head.score, idx);
            if (score < kDetectThreshold) {
                continue;
            }

            size_t slot = cand_count;
            if (cand_count >= kDetectTopkCandidates) {
                size_t min_idx = 0U;
                for (size_t k = 1U; k < kDetectTopkCandidates; k++) {
                    if (s_eng.candidates[k].det.score < s_eng.candidates[min_idx].det.score) {
                        min_idx = k;
                    }
                }
                if (score <= s_eng.candidates[min_idx].det.score) {
                    continue;
                }
                slot = min_idx;
            } else {
                cand_count++;
            }

            const int grid_index = idx / kDetectNumAnchors;
            const int r = grid_index / cols;
            const int c = grid_index % cols;
            const float cx = static_cast<float>(c * stride);
            const float cy = static_cast<float>(r * stride);
            const float sf = static_cast<float>(stride);

            bk_face_detection_t det;
            det.score = score;
            det.x1 = cx - tensor_value(head.bbox, idx * 4 + 0) * sf;
            det.y1 = cy - tensor_value(head.bbox, idx * 4 + 1) * sf;
            det.x2 = cx + tensor_value(head.bbox, idx * 4 + 2) * sf;
            det.y2 = cy + tensor_value(head.bbox, idx * 4 + 3) * sf;

            for (int kp = 0; kp < static_cast<int>(BK_FACE_KEYPOINT_COUNT); kp++) {
                det.keypoints[kp].x = cx + keypoint_tensor_value(head.keypoints, idx, kp * 2 + 0, stride) * sf;
                det.keypoints[kp].y = cy + keypoint_tensor_value(head.keypoints, idx, kp * 2 + 1, stride) * sf;
            }

            s_eng.candidates[slot].det = det;
            s_eng.candidates[slot].order = ++order_seq;
        }
    }

    /* Sort candidates descending by score (tie-break: higher order first) */
    for (size_t i = 1U; i < cand_count; i++) {
        Candidate key = s_eng.candidates[i];
        size_t j = i;
        while (j > 0U) {
            const Candidate &prev = s_eng.candidates[j - 1U];
            const bool key_better = (key.det.score > prev.det.score) ||
                                    (key.det.score == prev.det.score && key.order > prev.order);
            if (!key_better) {
                break;
            }
            s_eng.candidates[j] = prev;
            j--;
        }
        s_eng.candidates[j] = key;
    }

    /* NMS & clamping */
    size_t kept = 0U;
    const size_t limit = (max_dets < BK_FACE_MAX_DETECTIONS) ? max_dets : BK_FACE_MAX_DETECTIONS;

    for (size_t i = 0U; i < cand_count && kept < limit; i++) {
        const bk_face_detection_t &cand = s_eng.candidates[i].det;
        bool suppressed = false;
        for (size_t k = 0U; k < kept; k++) {
            if (calc_iou(cand, out_dets[k]) > kNmsThreshold) {
                suppressed = true;
                break;
            }
        }
        if (suppressed) {
            continue;
        }

        bk_face_detection_t clamped = cand;
        clamped.x1 = clampf(clamped.x1, 0.0f, static_cast<float>(BK_FACE_FRAME_W));
        clamped.y1 = clampf(clamped.y1, 0.0f, static_cast<float>(BK_FACE_FRAME_H));
        clamped.x2 = clampf(clamped.x2, 0.0f, static_cast<float>(BK_FACE_FRAME_W));
        clamped.y2 = clampf(clamped.y2, 0.0f, static_cast<float>(BK_FACE_FRAME_H));

        if (clamped.x2 <= clamped.x1 || clamped.y2 <= clamped.y1) {
            continue;
        }
        out_dets[kept++] = clamped;
    }

    s_eng.last_detect_ms = rtos_get_time() - t0;
    if (out_count != nullptr) {
        *out_count = kept;
    }
    return 0;
}

extern "C" int bk_face_engine_extract(const uint8_t *bgrx320,
                                      const bk_face_detection_t *det,
                                      float out_embedding[BK_FACE_EMBEDDING_DIM])
{
    if (!s_eng.initialized || bgrx320 == nullptr || det == nullptr || out_embedding == nullptr) {
        return -1;
    }

    const uint32_t t0 = rtos_get_time();

    if (align_face_vg_lite(bgrx320,
                           BK_FACE_FRAME_W,
                           BK_FACE_FRAME_H,
                           VG_LITE_BGRX8888,
                           VG_LITE_RGB888, /* proven with BGRX source */
                           det->keypoints,
                           s_eng.aligned_rgb) != 0) {
        return -2;
    }

    const int rc = run_verify_on_aligned_rgb(out_embedding);
    if (rc == 0) {
        s_eng.last_verify_ms = rtos_get_time() - t0;
    }
    return rc;
}

extern "C" int bk_face_engine_extract_from_mp(const uint8_t *nv12_mp,
                                              uint32_t mp_w,
                                              uint32_t mp_h,
                                              const bk_face_detection_t *sp_det,
                                              float out_embedding[BK_FACE_EMBEDDING_DIM])
{
    if (!s_eng.initialized || nv12_mp == nullptr || sp_det == nullptr ||
        out_embedding == nullptr || mp_w == 0U || mp_h == 0U) {
        return -1;
    }
    if (mp_w != BK_FACE_MP_W || mp_h != BK_FACE_MP_H) {
        LOGE("MP size mismatch: got %ux%u expected %ux%u\r\n",
             (unsigned)mp_w, (unsigned)mp_h,
             (unsigned)BK_FACE_MP_W, (unsigned)BK_FACE_MP_H);
        return -9;
    }

    bk_face_point_t mp_kps[BK_FACE_KEYPOINT_COUNT];
    if (!bk_face_map_keypoints_sp_to_mp(sp_det->keypoints, mp_kps)) {
        LOGE("SP->MP keypoint map failed\r\n");
        return -10;
    }

    const uint32_t t0 = rtos_get_time();

    /*
     * NV12 -> aligned face: use VG_LITE_BGR888 so CPU memory is [R,G,B]
     * (matches bk_gpu_overlay: BK_PIXEL_FORMAT_RGB888 -> VG_LITE_BGR888).
     * Source buffer is a complete ISP frame handed off by pointer swap; no
     * full-frame flush/invd needed here (UNCACHED PSRAM / already coherent).
     */
    if (align_face_vg_lite(nv12_mp,
                           mp_w,
                           mp_h,
                           VG_LITE_NV12,
                           VG_LITE_BGR888,
                           mp_kps,
                           s_eng.aligned_rgb) != 0) {
        return -2;
    }

    /* Skin-tone sanity: center pixel should look like R >= G >= B if channel order OK */
    {
        const uint32_t cx = BK_FACE_ALIGNED_W / 2U;
        const uint32_t cy = BK_FACE_ALIGNED_H / 2U;
        const uint8_t *px = s_eng.aligned_rgb + (cy * BK_FACE_ALIGNED_W + cx) * 3U;
        LOGI("align112 center RGB=(%u,%u,%u) dst=BGR888 (expect R>=G>=B on skin)\r\n",
             (unsigned)px[0], (unsigned)px[1], (unsigned)px[2]);
    }

    const int rc = run_verify_on_aligned_rgb(out_embedding);
    if (rc == 0) {
        s_eng.last_verify_ms = rtos_get_time() - t0;
        LOGI("verify via MP %ux%u NV12 ok (%ums)\r\n",
             (unsigned)mp_w, (unsigned)mp_h, (unsigned)s_eng.last_verify_ms);
    }
    return rc;
}

extern "C" void bk_face_engine_get_stats(bk_face_engine_stats_t *out_stats)
{
    if (out_stats == nullptr) {
        return;
    }
    out_stats->initialized = s_eng.initialized;
    out_stats->detect_model_size = s_eng.detect_model_size;
    out_stats->verify_model_size = s_eng.verify_model_size;
    out_stats->arena_size = s_eng.initialized ? kSharedArenaBytes : 0U;
    out_stats->last_detect_ms = s_eng.last_detect_ms;
    out_stats->last_verify_ms = s_eng.last_verify_ms;
}
