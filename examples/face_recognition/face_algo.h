/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_FACE_ALGO_H
#define BK_FACE_ALGO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BK_FACE_KEYPOINT_COUNT           5U
#define BK_FACE_EMBEDDING_DIM            512U
#define BK_FACE_MAX_PROFILES             16U
#define BK_FACE_MAX_SAMPLES_PER_PROFILE  3U

/* Detect path (ISP SP) vs verify path (ISP MP) geometry. */
#define BK_FACE_SP_W                     320U
#define BK_FACE_SP_H                     320U
#define BK_FACE_MP_W                     1280U
#define BK_FACE_MP_H                     720U

#define BK_FACE_DB_MAGIC                 0x424B4643U /* 'BKFC' */
#define BK_FACE_DB_VERSION               1U
/* Best-sample cosine gate (stricter than demo 0.68 to cut false accepts). */
#define BK_FACE_DEFAULT_MATCH_THRESHOLD      0.75f
/* Mean cosine across that profile's samples; blocks one-lucky-sample FA. */
#define BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD  0.65f

#define BK_FACE_DB_HEADER_BYTES          16U
#define BK_FACE_DB_PROFILE_BYTES         (8U + BK_FACE_MAX_SAMPLES_PER_PROFILE * BK_FACE_EMBEDDING_DIM * 4U)
#define BK_FACE_DB_FOOTER_BYTES          4U
#define BK_FACE_DB_MAX_SERIALIZED_BYTES  (BK_FACE_DB_HEADER_BYTES + \
                                          BK_FACE_MAX_PROFILES * BK_FACE_DB_PROFILE_BYTES + \
                                          BK_FACE_DB_FOOTER_BYTES)

typedef struct {
    float x;
    float y;
} bk_face_point_t;

typedef struct {
    uint32_t profile_id;
    uint32_t sample_count;
    float embeddings[BK_FACE_MAX_SAMPLES_PER_PROFILE][BK_FACE_EMBEDDING_DIM];
} bk_face_profile_t;

typedef struct {
    uint32_t profile_count;
    bk_face_profile_t profiles[BK_FACE_MAX_PROFILES];
} bk_face_db_t;

typedef struct {
    bool matched;
    uint32_t profile_id;
    float score;     /* best sample cosine in the winning profile */
    float avg_score; /* mean cosine across that profile's samples */
} bk_face_match_t;

/**
 * @brief Estimate 2D similarity transform (4-DOF: scale, rotation, translation)
 *        mapping 5 detected facial landmarks to the 112x112 ArcFace reference.
 *
 * Output matrix layout (row-major 2x3 affine matrix):
 *   x' = out_matrix[0]*x + out_matrix[1]*y + out_matrix[2]
 *   y' = out_matrix[3]*x + out_matrix[4]*y + out_matrix[5]
 *
 * @return true on success, false if inputs are NULL or degenerate.
 */
bool bk_face_estimate_similarity(const bk_face_point_t src[BK_FACE_KEYPOINT_COUNT],
                                 float out_matrix[6]);

/**
 * @brief Map 5 landmarks from ISP SP 320x320 into ISP MP 1280x720.
 *
 * Assumes SP is a full-FOV anisotropic resize of the same view as MP
 * (x*=4, y*=2.25), which undoes the square-path squash before ArcFace align.
 * If the ISP instead center-crops SP, this mapping must be revisited.
 */
bool bk_face_map_keypoints_sp_to_mp(const bk_face_point_t sp[BK_FACE_KEYPOINT_COUNT],
                                    bk_face_point_t mp_out[BK_FACE_KEYPOINT_COUNT]);

/**
 * @brief L2-normalize a vector of length @p dim. Supports in-place operation.
 * @return true on success, false if inputs are invalid or norm <= 0 / non-finite.
 */
bool bk_face_l2_normalize(const float *in_vec, float *out_vec, size_t dim);

/**
 * @brief Compute dot product (cosine similarity) of two L2-normalized vectors.
 */
float bk_face_cosine_similarity(const float *a, const float *b, size_t dim);

/**
 * @brief Standard IEEE 802.3 CRC-32 checksum.
 */
uint32_t bk_face_crc32(const void *data, size_t len);

/**
 * @brief Initialize an empty in-memory face archive.
 */
void bk_face_db_init(bk_face_db_t *db);

/**
 * @brief Return the smallest unused profile ID (>= 1).
 */
uint32_t bk_face_db_next_id(const bk_face_db_t *db);

/**
 * @brief Enroll a normalized (or raw) 512-dim embedding under @p profile_id.
 *
 * If @p profile_id already exists, appends up to BK_FACE_MAX_SAMPLES_PER_PROFILE
 * samples (overwriting the oldest sample once full).
 *
 * @return 0 on success, negative error code on invalid args or full DB.
 */
int bk_face_db_enroll(bk_face_db_t *db,
                      uint32_t profile_id,
                      const float embedding[BK_FACE_EMBEDDING_DIM]);

/**
 * @brief Delete a profile by ID.
 * @return 0 on success, -1 if not found or invalid args.
 */
int bk_face_db_delete(bk_face_db_t *db, uint32_t profile_id);

/**
 * @brief Clear all profiles from the archive.
 */
void bk_face_db_clear(bk_face_db_t *db);

/**
 * @brief Perform 1:N cosine-similarity match against all enrolled profiles.
 *
 * Accepts only among profiles that clear both gates (best >= @p threshold and
 * mean >= min(BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD, threshold)); ranks passers
 * by best then avg. Reject logs still report the nearest non-passing ID.
 *
 * @return true if a match meeting both gates was found.
 */
bool bk_face_db_match(const bk_face_db_t *db,
                      const float query[BK_FACE_EMBEDDING_DIM],
                      float threshold,
                      bk_face_match_t *out_match);

/**
 * @brief Return serialized byte length for @p db.
 */
size_t bk_face_db_serialized_size(const bk_face_db_t *db);

/**
 * @brief Serialize @p db into little-endian binary format with trailing CRC-32.
 * @return 0 on success, negative error code on invalid args or small buffer.
 */
int bk_face_db_serialize(const bk_face_db_t *db,
                         uint8_t *buf,
                         size_t buf_cap,
                         size_t *out_len);

/**
 * @brief Deserialize and validate binary face archive (magic, version, bounds, CRC-32).
 * @return 0 on success, negative error code on corruption or invalid format.
 */
int bk_face_db_deserialize(const uint8_t *buf,
                           size_t buf_len,
                           bk_face_db_t *out_db);

/* ---- Smart-Lock Quality Gate & Auto-Verify FSM ---- */

#define BK_FACE_DEFAULT_QUALITY_SCORE    0.65f
#define BK_FACE_DEFAULT_MIN_BOX_PX       60.0f
#define BK_FACE_LOCK_REQUIRED_HITS       2U
#define BK_FACE_LOCK_HIT_WINDOW_MS       2000U
#define BK_FACE_LOCK_UNLOCK_COOLDOWN_MS  4000U
#define BK_FACE_LOCK_DENY_COOLDOWN_MS    2000U

typedef enum {
    BK_LOCK_STATE_IDLE = 0,
    BK_LOCK_STATE_COOLDOWN = 1,
} bk_face_lock_state_t;

typedef enum {
    BK_LOCK_ACTION_NONE = 0,
    BK_LOCK_ACTION_UNLOCK = 1,
    BK_LOCK_ACTION_DENY = 2,
} bk_face_lock_action_t;

typedef struct {
    bk_face_lock_state_t state;
    uint32_t cooldown_start_ms;
    uint32_t cooldown_duration_ms;
    uint32_t candidate_id;
    uint32_t match_streak;
    uint32_t deny_streak;
    uint32_t last_hit_ms;
    uint32_t required_hits;
    uint32_t hit_window_ms;
    uint32_t unlock_cooldown_ms;
    uint32_t deny_cooldown_ms;
} bk_face_lock_fsm_t;

/**
 * @brief Check whether a single detected face meets quality requirements
 *        (minimum detection confidence and bounding box width/height).
 */
bool bk_face_is_quality_ok(float score,
                           float x1,
                           float y1,
                           float x2,
                           float y2,
                           float min_score,
                           float min_box_px);

/**
 * @brief Initialize smart-lock auto-recognition FSM with default thresholds.
 */
void bk_face_lock_fsm_init(bk_face_lock_fsm_t *fsm);

/**
 * @brief Reset transient match/deny streaks (e.g. when no face or multiple faces appear).
 */
void bk_face_lock_fsm_reset_streak(bk_face_lock_fsm_t *fsm);

/**
 * @brief Advance cooldown timer; returns true if FSM is currently in cooldown.
 */
bool bk_face_lock_fsm_in_cooldown(bk_face_lock_fsm_t *fsm, uint32_t now_ms);

/**
 * @brief Feed a 1:N verification result into the smart-lock FSM.
 *
 * Requires @c required_hits consecutive matches for the same profile ID within
 * @c hit_window_ms to emit BK_LOCK_ACTION_UNLOCK, or @c required_hits consecutive
 * non-matches within @c hit_window_ms to emit BK_LOCK_ACTION_DENY.
 */
bk_face_lock_action_t bk_face_lock_fsm_on_verify(bk_face_lock_fsm_t *fsm,
                                                 const bk_face_match_t *match,
                                                 uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* BK_FACE_ALGO_H */
