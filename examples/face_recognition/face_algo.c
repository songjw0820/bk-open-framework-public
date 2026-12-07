/* SPDX-License-Identifier: Apache-2.0 */
#include "face_algo.h"

#include <math.h>
#include <string.h>

/* ArcFace 5-point reference landmarks in 112x112 aligned coordinates */
static const bk_face_point_t k_arcface_ref[BK_FACE_KEYPOINT_COUNT] = {
    { 38.2946f, 51.6963f }, /* left eye */
    { 73.5318f, 51.5014f }, /* right eye */
    { 56.0252f, 71.7366f }, /* nose tip */
    { 41.5493f, 92.3655f }, /* left mouth corner */
    { 70.7299f, 92.2041f }, /* right mouth corner */
};

static void write_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t read_u32_le(const uint8_t *p)
{
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void write_f32_le(uint8_t *p, float v)
{
    uint32_t bits = 0U;
    memcpy(&bits, &v, sizeof(bits));
    write_u32_le(p, bits);
}

static float read_f32_le(const uint8_t *p)
{
    uint32_t bits = read_u32_le(p);
    float v = 0.0f;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

bool bk_face_map_keypoints_sp_to_mp(const bk_face_point_t sp[BK_FACE_KEYPOINT_COUNT],
                                    bk_face_point_t mp_out[BK_FACE_KEYPOINT_COUNT])
{
    if (sp == NULL || mp_out == NULL) {
        return false;
    }

    const float sx = (float)BK_FACE_MP_W / (float)BK_FACE_SP_W; /* 4.0 */
    const float sy = (float)BK_FACE_MP_H / (float)BK_FACE_SP_H; /* 2.25 */
    const float max_x = (float)BK_FACE_MP_W;
    const float max_y = (float)BK_FACE_MP_H;

    for (size_t i = 0U; i < BK_FACE_KEYPOINT_COUNT; i++) {
        if (!isfinite(sp[i].x) || !isfinite(sp[i].y)) {
            return false;
        }
        float x = sp[i].x * sx;
        float y = sp[i].y * sy;
        if (x < 0.0f) {
            x = 0.0f;
        } else if (x > max_x) {
            x = max_x;
        }
        if (y < 0.0f) {
            y = 0.0f;
        } else if (y > max_y) {
            y = max_y;
        }
        mp_out[i].x = x;
        mp_out[i].y = y;
    }
    return true;
}

bool bk_face_estimate_similarity(const bk_face_point_t src[BK_FACE_KEYPOINT_COUNT],
                                 float out_matrix[6])
{
    if (src == NULL || out_matrix == NULL) {
        return false;
    }

    float src_cx = 0.0f;
    float src_cy = 0.0f;
    float dst_cx = 0.0f;
    float dst_cy = 0.0f;

    for (size_t i = 0U; i < BK_FACE_KEYPOINT_COUNT; i++) {
        if (!isfinite(src[i].x) || !isfinite(src[i].y)) {
            return false;
        }
        src_cx += src[i].x;
        src_cy += src[i].y;
        dst_cx += k_arcface_ref[i].x;
        dst_cy += k_arcface_ref[i].y;
    }

    const float inv_n = 1.0f / (float)BK_FACE_KEYPOINT_COUNT;
    src_cx *= inv_n;
    src_cy *= inv_n;
    dst_cx *= inv_n;
    dst_cy *= inv_n;

    float denom = 0.0f;
    float num_a = 0.0f;
    float num_b = 0.0f;

    for (size_t i = 0U; i < BK_FACE_KEYPOINT_COUNT; i++) {
        const float xs = src[i].x - src_cx;
        const float ys = src[i].y - src_cy;
        const float xd = k_arcface_ref[i].x - dst_cx;
        const float yd = k_arcface_ref[i].y - dst_cy;

        denom += xs * xs + ys * ys;
        num_a += xs * xd + ys * yd;
        num_b += xs * yd - ys * xd;
    }

    if (denom <= 1e-10f || !isfinite(denom)) {
        return false;
    }

    const float a = num_a / denom;
    const float b = num_b / denom;

    out_matrix[0] = a;
    out_matrix[1] = -b;
    out_matrix[2] = dst_cx - a * src_cx + b * src_cy;
    out_matrix[3] = b;
    out_matrix[4] = a;
    out_matrix[5] = dst_cy - b * src_cx - a * src_cy;
    return true;
}

bool bk_face_l2_normalize(const float *in_vec, float *out_vec, size_t dim)
{
    if (in_vec == NULL || out_vec == NULL || dim == 0U) {
        return false;
    }

    float sum_sq = 0.0f;
    for (size_t i = 0U; i < dim; i++) {
        if (!isfinite(in_vec[i])) {
            return false;
        }
        sum_sq += in_vec[i] * in_vec[i];
    }

    const float norm = sqrtf(sum_sq);
    if (norm <= 0.0f || !isfinite(norm)) {
        return false;
    }

    const float inv_norm = 1.0f / norm;
    for (size_t i = 0U; i < dim; i++) {
        out_vec[i] = in_vec[i] * inv_norm;
    }
    return true;
}

float bk_face_cosine_similarity(const float *a, const float *b, size_t dim)
{
    if (a == NULL || b == NULL || dim == 0U) {
        return 0.0f;
    }

    float dot = 0.0f;
    for (size_t i = 0U; i < dim; i++) {
        dot += a[i] * b[i];
    }
    return dot;
}

uint32_t bk_face_crc32(const void *data, size_t len)
{
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFU;

    for (size_t i = 0U; i < len; i++) {
        crc ^= (uint32_t)bytes[i];
        for (int bit = 0; bit < 8; bit++) {
            const uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

void bk_face_db_init(bk_face_db_t *db)
{
    if (db == NULL) {
        return;
    }
    memset(db, 0, sizeof(*db));
}

uint32_t bk_face_db_next_id(const bk_face_db_t *db)
{
    if (db == NULL) {
        return 1U;
    }
    for (uint32_t cand = 1U; cand <= BK_FACE_MAX_PROFILES + 1U; cand++) {
        bool used = false;
        for (uint32_t i = 0U; i < db->profile_count && i < BK_FACE_MAX_PROFILES; i++) {
            if (db->profiles[i].profile_id == cand) {
                used = true;
                break;
            }
        }
        if (!used) {
            return cand;
        }
    }
    return 1U;
}

int bk_face_db_enroll(bk_face_db_t *db,
                      uint32_t profile_id,
                      const float embedding[BK_FACE_EMBEDDING_DIM])
{
    if (db == NULL || profile_id == 0U || embedding == NULL) {
        return -1;
    }

    float norm_emb[BK_FACE_EMBEDDING_DIM];
    if (!bk_face_l2_normalize(embedding, norm_emb, BK_FACE_EMBEDDING_DIM)) {
        return -2;
    }

    bk_face_profile_t *slot = NULL;
    for (uint32_t i = 0U; i < db->profile_count && i < BK_FACE_MAX_PROFILES; i++) {
        if (db->profiles[i].profile_id == profile_id) {
            slot = &db->profiles[i];
            break;
        }
    }

    if (slot == NULL) {
        if (db->profile_count >= BK_FACE_MAX_PROFILES) {
            return -3;
        }
        slot = &db->profiles[db->profile_count];
        memset(slot, 0, sizeof(*slot));
        slot->profile_id = profile_id;
        slot->sample_count = 0U;
        db->profile_count++;
    }

    if (slot->sample_count < BK_FACE_MAX_SAMPLES_PER_PROFILE) {
        memcpy(slot->embeddings[slot->sample_count], norm_emb, sizeof(norm_emb));
        slot->sample_count++;
    } else {
        /* Shift older samples left and append the newest sample. */
        memmove(slot->embeddings[0], slot->embeddings[1], sizeof(norm_emb));
        memmove(slot->embeddings[1], slot->embeddings[2], sizeof(norm_emb));
        memcpy(slot->embeddings[BK_FACE_MAX_SAMPLES_PER_PROFILE - 1U],
               norm_emb, sizeof(norm_emb));
    }

    return 0;
}

int bk_face_db_delete(bk_face_db_t *db, uint32_t profile_id)
{
    if (db == NULL || profile_id == 0U) {
        return -1;
    }

    for (uint32_t i = 0U; i < db->profile_count && i < BK_FACE_MAX_PROFILES; i++) {
        if (db->profiles[i].profile_id == profile_id) {
            const uint32_t last = db->profile_count - 1U;
            if (i < last) {
                memmove(&db->profiles[i], &db->profiles[i + 1U],
                        (size_t)(last - i) * sizeof(bk_face_profile_t));
            }
            memset(&db->profiles[last], 0, sizeof(bk_face_profile_t));
            db->profile_count--;
            return 0;
        }
    }
    return -1;
}

void bk_face_db_clear(bk_face_db_t *db)
{
    bk_face_db_init(db);
}

bool bk_face_db_match(const bk_face_db_t *db,
                      const float query[BK_FACE_EMBEDDING_DIM],
                      float threshold,
                      bk_face_match_t *out_match)
{
    if (out_match != NULL) {
        out_match->matched = false;
        out_match->profile_id = 0U;
        out_match->score = -1.0f;
        out_match->avg_score = -1.0f;
    }
    if (db == NULL || query == NULL || db->profile_count == 0U) {
        return false;
    }

    float norm_q[BK_FACE_EMBEDDING_DIM];
    if (!bk_face_l2_normalize(query, norm_q, BK_FACE_EMBEDDING_DIM)) {
        return false;
    }

    float nearest_best = -2.0f;
    float nearest_avg = -2.0f;
    uint32_t nearest_id = 0U;
    float pass_best = -2.0f;
    float pass_avg = -2.0f;
    uint32_t pass_id = 0U;
    /* Keep avg gate from exceeding the caller's best gate (never looser than best). */
    const float avg_threshold =
        (BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD < threshold)
            ? BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD
            : threshold;

    for (uint32_t i = 0U; i < db->profile_count && i < BK_FACE_MAX_PROFILES; i++) {
        const bk_face_profile_t *p = &db->profiles[i];
        const uint32_t sc = (p->sample_count <= BK_FACE_MAX_SAMPLES_PER_PROFILE)
                                ? p->sample_count
                                : BK_FACE_MAX_SAMPLES_PER_PROFILE;
        if (sc == 0U) {
            continue;
        }

        float profile_best = -2.0f;
        float profile_sum = 0.0f;
        for (uint32_t s = 0U; s < sc; s++) {
            const float score = bk_face_cosine_similarity(norm_q,
                                                          p->embeddings[s],
                                                          BK_FACE_EMBEDDING_DIM);
            profile_sum += score;
            if (score > profile_best) {
                profile_best = score;
            }
        }
        const float profile_avg = profile_sum / (float)sc;

        /* Nearest (for reject logs) still tracks raw best sample. */
        if (profile_best > nearest_best) {
            nearest_best = profile_best;
            nearest_avg = profile_avg;
            nearest_id = p->profile_id;
        }

        /* Accept only among IDs that clear BOTH gates; rank by best then avg. */
        if ((profile_best >= threshold) && (profile_avg >= avg_threshold)) {
            if ((profile_best > pass_best) ||
                (profile_best == pass_best && profile_avg > pass_avg)) {
                pass_best = profile_best;
                pass_avg = profile_avg;
                pass_id = p->profile_id;
            }
        }
    }

    const bool matched = (pass_id != 0U);
    if (out_match != NULL) {
        out_match->matched = matched;
        if (matched) {
            out_match->profile_id = pass_id;
            out_match->score = pass_best;
            out_match->avg_score = pass_avg;
        } else {
            out_match->profile_id = nearest_id;
            out_match->score = nearest_best;
            out_match->avg_score = nearest_avg;
        }
    }
    return matched;
}

size_t bk_face_db_serialized_size(const bk_face_db_t *db)
{
    if (db == NULL || db->profile_count > BK_FACE_MAX_PROFILES) {
        return 0U;
    }
    return BK_FACE_DB_HEADER_BYTES +
           (size_t)db->profile_count * BK_FACE_DB_PROFILE_BYTES +
           BK_FACE_DB_FOOTER_BYTES;
}

int bk_face_db_serialize(const bk_face_db_t *db,
                         uint8_t *buf,
                         size_t buf_cap,
                         size_t *out_len)
{
    if (db == NULL || buf == NULL || db->profile_count > BK_FACE_MAX_PROFILES) {
        return -1;
    }

    const size_t total = bk_face_db_serialized_size(db);
    if (buf_cap < total) {
        return -2;
    }

    uint8_t *p = buf;
    write_u32_le(p, BK_FACE_DB_MAGIC);
    p += 4;
    write_u32_le(p, BK_FACE_DB_VERSION);
    p += 4;
    write_u32_le(p, db->profile_count);
    p += 4;
    write_u32_le(p, 0U); /* reserved */
    p += 4;

    for (uint32_t i = 0U; i < db->profile_count; i++) {
        const bk_face_profile_t *prof = &db->profiles[i];
        if (prof->profile_id == 0U ||
            prof->sample_count == 0U ||
            prof->sample_count > BK_FACE_MAX_SAMPLES_PER_PROFILE) {
            return -3;
        }
        write_u32_le(p, prof->profile_id);
        p += 4;
        write_u32_le(p, prof->sample_count);
        p += 4;

        for (uint32_t s = 0U; s < BK_FACE_MAX_SAMPLES_PER_PROFILE; s++) {
            for (uint32_t d = 0U; d < BK_FACE_EMBEDDING_DIM; d++) {
                const float val = (s < prof->sample_count) ? prof->embeddings[s][d] : 0.0f;
                write_f32_le(p, val);
                p += 4;
            }
        }
    }

    const uint32_t crc = bk_face_crc32(buf, total - BK_FACE_DB_FOOTER_BYTES);
    write_u32_le(p, crc);

    if (out_len != NULL) {
        *out_len = total;
    }
    return 0;
}

int bk_face_db_deserialize(const uint8_t *buf,
                           size_t buf_len,
                           bk_face_db_t *out_db)
{
    if (buf == NULL || out_db == NULL) {
        return -1;
    }
    if (buf_len < BK_FACE_DB_HEADER_BYTES + BK_FACE_DB_FOOTER_BYTES) {
        return -2;
    }

    const uint32_t magic = read_u32_le(buf);
    const uint32_t version = read_u32_le(buf + 4);
    const uint32_t count = read_u32_le(buf + 8);

    if (magic != BK_FACE_DB_MAGIC || version != BK_FACE_DB_VERSION) {
        return -3;
    }
    if (count > BK_FACE_MAX_PROFILES) {
        return -4;
    }

    const size_t expected = BK_FACE_DB_HEADER_BYTES +
                            (size_t)count * BK_FACE_DB_PROFILE_BYTES +
                            BK_FACE_DB_FOOTER_BYTES;
    if (buf_len != expected) {
        return -5;
    }

    const uint32_t stored_crc = read_u32_le(buf + expected - BK_FACE_DB_FOOTER_BYTES);
    const uint32_t calc_crc = bk_face_crc32(buf, expected - BK_FACE_DB_FOOTER_BYTES);
    if (stored_crc != calc_crc) {
        return -6;
    }

    /* Pass 1: validate all profile records directly from buf (zero large stack frame) */
    const uint8_t *p = buf + BK_FACE_DB_HEADER_BYTES;
    for (uint32_t i = 0U; i < count; i++) {
        const uint32_t pid = read_u32_le(p);
        p += 4;
        const uint32_t sc = read_u32_le(p);
        p += 4;
        if (pid == 0U || sc == 0U || sc > BK_FACE_MAX_SAMPLES_PER_PROFILE) {
            return -7;
        }
        for (uint32_t s = 0U; s < BK_FACE_MAX_SAMPLES_PER_PROFILE; s++) {
            for (uint32_t d = 0U; d < BK_FACE_EMBEDDING_DIM; d++) {
                const float v = read_f32_le(p);
                p += 4;
                if (!isfinite(v)) {
                    return -8;
                }
            }
        }
    }

    /* Pass 2: populate out_db in place after full validation succeeded */
    bk_face_db_init(out_db);
    out_db->profile_count = count;
    p = buf + BK_FACE_DB_HEADER_BYTES;
    for (uint32_t i = 0U; i < count; i++) {
        bk_face_profile_t *prof = &out_db->profiles[i];
        prof->profile_id = read_u32_le(p);
        p += 4;
        prof->sample_count = read_u32_le(p);
        p += 4;
        for (uint32_t s = 0U; s < BK_FACE_MAX_SAMPLES_PER_PROFILE; s++) {
            for (uint32_t d = 0U; d < BK_FACE_EMBEDDING_DIM; d++) {
                prof->embeddings[s][d] = read_f32_le(p);
                p += 4;
            }
        }
    }

    return 0;
}

bool bk_face_is_quality_ok(float score,
                           float x1,
                           float y1,
                           float x2,
                           float y2,
                           float min_score,
                           float min_box_px)
{
    if (!isfinite(score) || !isfinite(x1) || !isfinite(y1) ||
        !isfinite(x2) || !isfinite(y2)) {
        return false;
    }
    const float w = x2 - x1;
    const float h = y2 - y1;
    return (score >= min_score) && (w >= min_box_px) && (h >= min_box_px);
}

void bk_face_lock_fsm_init(bk_face_lock_fsm_t *fsm)
{
    if (fsm == NULL) {
        return;
    }
    memset(fsm, 0, sizeof(*fsm));
    fsm->state = BK_LOCK_STATE_IDLE;
    fsm->required_hits = BK_FACE_LOCK_REQUIRED_HITS;
    fsm->hit_window_ms = BK_FACE_LOCK_HIT_WINDOW_MS;
    fsm->unlock_cooldown_ms = BK_FACE_LOCK_UNLOCK_COOLDOWN_MS;
    fsm->deny_cooldown_ms = BK_FACE_LOCK_DENY_COOLDOWN_MS;
}

void bk_face_lock_fsm_reset_streak(bk_face_lock_fsm_t *fsm)
{
    if (fsm == NULL) {
        return;
    }
    fsm->candidate_id = 0U;
    fsm->match_streak = 0U;
    fsm->deny_streak = 0U;
}

bool bk_face_lock_fsm_in_cooldown(bk_face_lock_fsm_t *fsm, uint32_t now_ms)
{
    if (fsm == NULL) {
        return false;
    }
    if (fsm->state == BK_LOCK_STATE_COOLDOWN) {
        if ((uint32_t)(now_ms - fsm->cooldown_start_ms) >= fsm->cooldown_duration_ms) {
            fsm->state = BK_LOCK_STATE_IDLE;
            bk_face_lock_fsm_reset_streak(fsm);
            return false;
        }
        return true;
    }
    return false;
}

bk_face_lock_action_t bk_face_lock_fsm_on_verify(bk_face_lock_fsm_t *fsm,
                                                 const bk_face_match_t *match,
                                                 uint32_t now_ms)
{
    if (fsm == NULL || match == NULL) {
        return BK_LOCK_ACTION_NONE;
    }
    if (bk_face_lock_fsm_in_cooldown(fsm, now_ms)) {
        return BK_LOCK_ACTION_NONE;
    }

    const uint32_t req_hits = (fsm->required_hits > 0U) ? fsm->required_hits : 1U;
    const bool expired = (fsm->match_streak > 0U || fsm->deny_streak > 0U) &&
                         ((uint32_t)(now_ms - fsm->last_hit_ms) > fsm->hit_window_ms);
    if (expired) {
        bk_face_lock_fsm_reset_streak(fsm);
    }

    fsm->last_hit_ms = now_ms;

    if (match->matched && match->profile_id != 0U) {
        fsm->deny_streak = 0U;
        if (fsm->candidate_id == match->profile_id) {
            fsm->match_streak++;
        } else {
            fsm->candidate_id = match->profile_id;
            fsm->match_streak = 1U;
        }
        if (fsm->match_streak >= req_hits) {
            fsm->state = BK_LOCK_STATE_COOLDOWN;
            fsm->cooldown_start_ms = now_ms;
            fsm->cooldown_duration_ms = fsm->unlock_cooldown_ms;
            bk_face_lock_fsm_reset_streak(fsm);
            return BK_LOCK_ACTION_UNLOCK;
        }
        return BK_LOCK_ACTION_NONE;
    }

    fsm->candidate_id = 0U;
    fsm->match_streak = 0U;
    fsm->deny_streak++;
    if (fsm->deny_streak >= req_hits) {
        fsm->state = BK_LOCK_STATE_COOLDOWN;
        fsm->cooldown_start_ms = now_ms;
        fsm->cooldown_duration_ms = fsm->deny_cooldown_ms;
        bk_face_lock_fsm_reset_streak(fsm);
        return BK_LOCK_ACTION_DENY;
    }
    return BK_LOCK_ACTION_NONE;
}
