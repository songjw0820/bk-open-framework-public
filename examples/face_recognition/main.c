/* SPDX-License-Identifier: Apache-2.0 */
#include "face_algo.h"
#include "face_ui_osd.h"

#include "../../tests/host_check.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool near_f(float a, float b, float eps)
{
    return fabsf(a - b) <= eps;
}

static void test_similarity_transform(void)
{
    /* 1. Identity test on ArcFace reference points */
    const bk_face_point_t ref[BK_FACE_KEYPOINT_COUNT] = {
        { 38.2946f, 51.6963f },
        { 73.5318f, 51.5014f },
        { 56.0252f, 71.7366f },
        { 41.5493f, 92.3655f },
        { 70.7299f, 92.2041f },
    };
    float m[6] = { 0 };
    CHECK(bk_face_estimate_similarity(ref, m));
    CHECK(near_f(m[0], 1.0f, 1e-5f));
    CHECK(near_f(m[1], 0.0f, 1e-5f));
    CHECK(near_f(m[2], 0.0f, 1e-4f));
    CHECK(near_f(m[3], 0.0f, 1e-5f));
    CHECK(near_f(m[4], 1.0f, 1e-5f));
    CHECK(near_f(m[5], 0.0f, 1e-4f));

    /* 2. Synthetic scale (0.5x), 30 deg rotation, and translation in 320x320 space */
    const float theta = 0.52359877f; /* +30 deg */
    const float cos_t = cosf(theta);
    const float sin_t = sinf(theta);
    const float scale = 2.0f; /* src is 2x larger than 112x112 */
    const float tx = 45.0f;
    const float ty = 30.0f;

    bk_face_point_t src[BK_FACE_KEYPOINT_COUNT];
    for (size_t i = 0; i < BK_FACE_KEYPOINT_COUNT; i++) {
        src[i].x = scale * (cos_t * ref[i].x - sin_t * ref[i].y) + tx;
        src[i].y = scale * (sin_t * ref[i].x + cos_t * ref[i].y) + ty;
    }

    CHECK(bk_face_estimate_similarity(src, m));
    for (size_t i = 0; i < BK_FACE_KEYPOINT_COUNT; i++) {
        const float px = m[0] * src[i].x + m[1] * src[i].y + m[2];
        const float py = m[3] * src[i].x + m[4] * src[i].y + m[5];
        CHECK(near_f(px, ref[i].x, 1e-3f));
        CHECK(near_f(py, ref[i].y, 1e-3f));
    }

    /* 3. Degenerate identical points must fail */
    const bk_face_point_t degen[BK_FACE_KEYPOINT_COUNT] = {
        { 100.0f, 100.0f }, { 100.0f, 100.0f }, { 100.0f, 100.0f },
        { 100.0f, 100.0f }, { 100.0f, 100.0f },
    };
    CHECK(!bk_face_estimate_similarity(degen, m));
    CHECK(!bk_face_estimate_similarity(NULL, m));
    CHECK(!bk_face_estimate_similarity(ref, NULL));
}

static void test_sp_to_mp_keypoint_map(void)
{
    const bk_face_point_t sp[BK_FACE_KEYPOINT_COUNT] = {
        { 0.0f, 0.0f },
        { 160.0f, 160.0f },
        { 320.0f, 320.0f },
        { -10.0f, 400.0f }, /* clamps to MP edges */
        { 80.0f, 40.0f },
    };
    bk_face_point_t mp[BK_FACE_KEYPOINT_COUNT];
    CHECK(bk_face_map_keypoints_sp_to_mp(sp, mp));
    CHECK(near_f(mp[0].x, 0.0f, 1e-4f) && near_f(mp[0].y, 0.0f, 1e-4f));
    CHECK(near_f(mp[1].x, 640.0f, 1e-3f) && near_f(mp[1].y, 360.0f, 1e-3f));
    CHECK(near_f(mp[2].x, 1280.0f, 1e-3f) && near_f(mp[2].y, 720.0f, 1e-3f));
    CHECK(near_f(mp[3].x, 0.0f, 1e-4f) && near_f(mp[3].y, 720.0f, 1e-3f));
    CHECK(near_f(mp[4].x, 320.0f, 1e-3f) && near_f(mp[4].y, 90.0f, 1e-3f));
    CHECK(!bk_face_map_keypoints_sp_to_mp(NULL, mp));
    CHECK(!bk_face_map_keypoints_sp_to_mp(sp, NULL));
}

static void make_basis_vec(float out[BK_FACE_EMBEDDING_DIM], size_t seed, float sign)
{
    memset(out, 0, sizeof(float) * BK_FACE_EMBEDDING_DIM);
    for (size_t i = 0; i < 16U; i++) {
        out[(seed * 16U + i) % BK_FACE_EMBEDDING_DIM] = sign * (float)(i + 1U);
    }
}

static void test_l2_and_cosine(void)
{
    float v1[BK_FACE_EMBEDDING_DIM];
    float v2[BK_FACE_EMBEDDING_DIM];
    float v3[BK_FACE_EMBEDDING_DIM];
    float zero[BK_FACE_EMBEDDING_DIM];

    make_basis_vec(v1, 0U, 1.0f);
    make_basis_vec(v2, 1U, 1.0f); /* orthogonal to v1 */
    make_basis_vec(v3, 0U, -1.0f); /* opposite to v1 */
    memset(zero, 0, sizeof(zero));

    CHECK(!bk_face_l2_normalize(zero, zero, BK_FACE_EMBEDDING_DIM));
    CHECK(!bk_face_l2_normalize(NULL, v1, BK_FACE_EMBEDDING_DIM));
    CHECK(bk_face_l2_normalize(v1, v1, BK_FACE_EMBEDDING_DIM));
    CHECK(bk_face_l2_normalize(v2, v2, BK_FACE_EMBEDDING_DIM));
    CHECK(bk_face_l2_normalize(v3, v3, BK_FACE_EMBEDDING_DIM));

    CHECK(near_f(bk_face_cosine_similarity(v1, v1, BK_FACE_EMBEDDING_DIM), 1.0f, 1e-5f));
    CHECK(near_f(bk_face_cosine_similarity(v1, v2, BK_FACE_EMBEDDING_DIM), 0.0f, 1e-5f));
    CHECK(near_f(bk_face_cosine_similarity(v1, v3, BK_FACE_EMBEDDING_DIM), -1.0f, 1e-5f));
}

static void test_db_ops_and_serialization(void)
{
    bk_face_db_t *db = (bk_face_db_t *)calloc(1, sizeof(bk_face_db_t));
    bk_face_db_t *db2 = (bk_face_db_t *)calloc(1, sizeof(bk_face_db_t));
    uint8_t *buf = (uint8_t *)malloc(BK_FACE_DB_MAX_SERIALIZED_BYTES);
    CHECK(db != NULL && db2 != NULL && buf != NULL);

    bk_face_db_init(db);
    CHECK(bk_face_db_next_id(db) == 1U);

    float emb1[BK_FACE_EMBEDDING_DIM];
    float emb2[BK_FACE_EMBEDDING_DIM];
    float emb3[BK_FACE_EMBEDDING_DIM];
    float query1[BK_FACE_EMBEDDING_DIM];

    make_basis_vec(emb1, 0U, 1.0f);
    make_basis_vec(emb2, 2U, 1.0f);
    make_basis_vec(emb3, 4U, 1.0f);

    CHECK(bk_face_db_enroll(db, 1U, emb1) == 0);
    CHECK(bk_face_db_enroll(db, 1U, emb1) == 0);
    CHECK(bk_face_db_enroll(db, 1U, emb1) == 0);
    CHECK(bk_face_db_enroll(db, 1U, emb1) == 0); /* 4th sample rolls window, keeps count=3 */
    CHECK(db->profile_count == 1U);
    CHECK(db->profiles[0].sample_count == BK_FACE_MAX_SAMPLES_PER_PROFILE);

    CHECK(bk_face_db_next_id(db) == 2U);
    CHECK(bk_face_db_enroll(db, 2U, emb2) == 0);
    CHECK(db->profile_count == 2U);

    /* Slight perturbation of emb1 should still match profile 1 */
    memcpy(query1, emb1, sizeof(query1));
    query1[100] = 0.5f;
    bk_face_match_t match = { 0 };
    CHECK(bk_face_db_match(db, query1, BK_FACE_DEFAULT_MATCH_THRESHOLD, &match));
    CHECK(match.matched);
    CHECK(match.profile_id == 1U);
    CHECK(match.score > 0.99f);
    CHECK(match.avg_score > 0.99f);

    /* Unenrolled orthogonal vector should not match */
    CHECK(!bk_face_db_match(db, emb3, BK_FACE_DEFAULT_MATCH_THRESHOLD, &match));
    CHECK(!match.matched);

    /*
     * FAR guard: one lucky sample (best≈1) but low profile mean must reject.
     * Profile 3 = {emb1, emb1, emb3}; query=emb3 → best=1, avg≈0.33 < 0.65.
     */
    CHECK(bk_face_db_enroll(db, 3U, emb1) == 0);
    CHECK(bk_face_db_enroll(db, 3U, emb1) == 0);
    CHECK(bk_face_db_enroll(db, 3U, emb3) == 0);
    CHECK(!bk_face_db_match(db, emb3, BK_FACE_DEFAULT_MATCH_THRESHOLD, &match));
    CHECK(!match.matched);
    CHECK(match.profile_id == 3U);
    CHECK(match.score > 0.99f);
    CHECK(match.avg_score < BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD);
    CHECK(bk_face_db_delete(db, 3U) == 0);

    /*
     * Dual-gate selection: lucky single sample on ID4 must not steal from ID1
     * which clears both gates (old code ranked by best alone then failed avg).
     */
    CHECK(bk_face_db_enroll(db, 4U, emb1) == 0);
    CHECK(bk_face_db_enroll(db, 4U, emb3) == 0);
    CHECK(bk_face_db_enroll(db, 4U, emb3) == 0);
    CHECK(bk_face_db_match(db, emb1, BK_FACE_DEFAULT_MATCH_THRESHOLD, &match));
    CHECK(match.matched);
    CHECK(match.profile_id == 1U);
    CHECK(bk_face_db_delete(db, 4U) == 0);

    /* Serialize & deserialize round-trip */
    size_t ser_len = 0U;
    CHECK(bk_face_db_serialize(db, buf, BK_FACE_DB_MAX_SERIALIZED_BYTES, &ser_len) == 0);
    CHECK(ser_len == bk_face_db_serialized_size(db));
    CHECK(bk_face_db_deserialize(buf, ser_len, db2) == 0);
    CHECK(db2->profile_count == 2U);
    CHECK(db2->profiles[0].profile_id == 1U);
    CHECK(db2->profiles[0].sample_count == 3U);
    CHECK(db2->profiles[1].profile_id == 2U);
    CHECK(bk_face_db_match(db2, emb2, BK_FACE_DEFAULT_MATCH_THRESHOLD, &match));
    CHECK(match.matched);
    CHECK(match.profile_id == 2U);
    CHECK(match.avg_score >= BK_FACE_DEFAULT_AVG_MATCH_THRESHOLD);

    /* CRC corruption must be rejected */
    buf[BK_FACE_DB_HEADER_BYTES + 12U] ^= 0x01U;
    CHECK(bk_face_db_deserialize(buf, ser_len, db2) != 0);
    buf[BK_FACE_DB_HEADER_BYTES + 12U] ^= 0x01U;

    /* Bad magic & truncated buffer must be rejected */
    buf[0] ^= 0xFFU;
    CHECK(bk_face_db_deserialize(buf, ser_len, db2) != 0);
    buf[0] ^= 0xFFU;
    CHECK(bk_face_db_deserialize(buf, ser_len - 1U, db2) != 0);

    /* Delete & clear */
    CHECK(bk_face_db_delete(db, 99U) != 0);
    CHECK(bk_face_db_delete(db, 1U) == 0);
    CHECK(db->profile_count == 1U);
    CHECK(db->profiles[0].profile_id == 2U);
    CHECK(bk_face_db_next_id(db) == 1U);

    bk_face_db_clear(db);
    CHECK(db->profile_count == 0U);
    CHECK(!bk_face_db_match(db, emb2, BK_FACE_DEFAULT_MATCH_THRESHOLD, &match));

    /* Max profile capacity enforcement */
    for (uint32_t id = 1U; id <= BK_FACE_MAX_PROFILES; id++) {
        CHECK(bk_face_db_enroll(db, id, emb1) == 0);
    }
    CHECK(bk_face_db_enroll(db, BK_FACE_MAX_PROFILES + 1U, emb1) != 0);

    free(buf);
    free(db2);
    free(db);
}

static void test_smart_lock_fsm(void)
{
    /* Quality gate checks */
    CHECK(bk_face_is_quality_ok(0.70f, 80.0f, 60.0f, 180.0f, 190.0f,
                                 BK_FACE_DEFAULT_QUALITY_SCORE,
                                 BK_FACE_DEFAULT_MIN_BOX_PX));
    CHECK(!bk_face_is_quality_ok(0.55f, 80.0f, 60.0f, 180.0f, 190.0f,
                                  BK_FACE_DEFAULT_QUALITY_SCORE,
                                  BK_FACE_DEFAULT_MIN_BOX_PX));
    CHECK(!bk_face_is_quality_ok(0.85f, 100.0f, 100.0f, 140.0f, 150.0f,
                                  BK_FACE_DEFAULT_QUALITY_SCORE,
                                  BK_FACE_DEFAULT_MIN_BOX_PX));

    bk_face_lock_fsm_t fsm;
    bk_face_lock_fsm_init(&fsm);

    const bk_face_match_t hit1 = { .matched = true,  .profile_id = 1U, .score = 0.82f };
    const bk_face_match_t hit2 = { .matched = true,  .profile_id = 2U, .score = 0.78f };
    const bk_face_match_t miss = { .matched = false, .profile_id = 1U, .score = 0.35f };

    /* Candidate ID switch resets streak */
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit1, 1000U) == BK_LOCK_ACTION_NONE);
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit2, 1200U) == BK_LOCK_ACTION_NONE);
    /* Second consecutive hit for ID 2 within window triggers UNLOCK */
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit2, 1500U) == BK_LOCK_ACTION_UNLOCK);
    CHECK(bk_face_lock_fsm_in_cooldown(&fsm, 2000U));
    /* Suppressed during 4000ms unlock cooldown */
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit2, 5400U) == BK_LOCK_ACTION_NONE);
    /* Cooldown expires at 1500 + 4000 = 5500 */
    CHECK(!bk_face_lock_fsm_in_cooldown(&fsm, 5500U));

    /* Window expiration (> 2000ms) resets streak */
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit1, 6000U) == BK_LOCK_ACTION_NONE);
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit1, 8500U) == BK_LOCK_ACTION_NONE);
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit1, 9000U) == BK_LOCK_ACTION_UNLOCK);

    /* Cooldown expires at 13000; test stranger DENY (2 consecutive misses) */
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &miss, 13100U) == BK_LOCK_ACTION_NONE);
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &miss, 13400U) == BK_LOCK_ACTION_DENY);
    CHECK(bk_face_lock_fsm_in_cooldown(&fsm, 15000U));
    CHECK(!bk_face_lock_fsm_in_cooldown(&fsm, 15400U));

    /* Explicit streak reset */
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit1, 16000U) == BK_LOCK_ACTION_NONE);
    bk_face_lock_fsm_reset_streak(&fsm);
    CHECK(bk_face_lock_fsm_on_verify(&fsm, &hit1, 16200U) == BK_LOCK_ACTION_NONE);
}

static void test_ui_fsm_and_osd(void)
{
    bk_face_db_t *db = (bk_face_db_t *)calloc(1U, sizeof(bk_face_db_t));
    CHECK(db != NULL);
    bk_face_db_init(db);

    float emb[BK_FACE_EMBEDDING_DIM];
    make_basis_vec(emb, 7U, 1.0f);
    CHECK(bk_face_db_enroll(db, 1U, emb) == 0);
    CHECK(bk_face_db_enroll(db, 2U, emb) == 0);

    bk_face_ui_t ui;
    bk_face_ui_init(&ui);
    CHECK(ui.mode == BK_UI_MODE_LOCK);

    uint32_t target_id = 0U;
    /* LOCK -> S3 triggers manual verify */
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S3_SHORT, db, 100U, &target_id) == BK_UI_CMD_VERIFY_NOW);

    /* LOCK -> S2 enters ENROLL -> S3 triggers CAPTURE -> capture_ok enters CONFIRM -> S2 retakes */
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S2_SHORT, db, 200U, &target_id) == BK_UI_CMD_NONE);
    CHECK(ui.mode == BK_UI_MODE_ENROLL);
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S3_SHORT, db, 300U, &target_id) == BK_UI_CMD_CAPTURE_ENROLL);
    bk_face_ui_on_capture_ok(&ui, 3U, 350U);
    CHECK(ui.mode == BK_UI_MODE_ENROLL_CONFIRM);
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S2_SHORT, db, 400U, &target_id) == BK_UI_CMD_DISCARD_CAPTURED);
    CHECK(ui.mode == BK_UI_MODE_ENROLL);

    /* Capture again and S3 confirms save */
    bk_face_ui_on_capture_ok(&ui, 3U, 500U);
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S3_SHORT, db, 600U, &target_id) == BK_UI_CMD_SAVE_CAPTURED);
    CHECK(target_id == 3U);
    bk_face_ui_on_save_done(&ui, true, 3U, 700U);
    CHECK(ui.mode == BK_UI_MODE_LOCK);

    /* LOCK -> S4 enters MANAGE -> S5 selects ID 2 -> S3 enters DELETE_CONFIRM -> S3 deletes */
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S4_SHORT, db, 800U, &target_id) == BK_UI_CMD_NONE);
    CHECK(ui.mode == BK_UI_MODE_MANAGE && ui.selected_idx == 0U);
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S5_SHORT, db, 850U, &target_id) == BK_UI_CMD_NONE);
    CHECK(ui.selected_idx == 1U);
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S3_SHORT, db, 900U, &target_id) == BK_UI_CMD_NONE);
    CHECK(ui.mode == BK_UI_MODE_DELETE_CONFIRM && ui.pending_profile_id == 2U);
    CHECK(bk_face_ui_on_key(&ui, BK_UI_KEY_S3_SHORT, db, 950U, &target_id) == BK_UI_CMD_DELETE_PROFILE);
    CHECK(target_id == 2U);

    /* Touch tap hit-testing: LOCK -> ENROLL -> CAPTURE -> SAVE, and MANAGE row tap */
    bk_face_ui_init(&ui);
    CHECK(bk_face_ui_on_touch(&ui, 80, 270, db, 1000U, &target_id) == BK_UI_CMD_NONE);
    CHECK(ui.mode == BK_UI_MODE_ENROLL);
    CHECK(bk_face_ui_on_touch(&ui, 270, 270, db, 1050U, &target_id) == BK_UI_CMD_CAPTURE_ENROLL);
    bk_face_ui_on_capture_ok(&ui, 3U, 1100U);
    CHECK(bk_face_ui_on_touch(&ui, 270, 270, db, 1150U, &target_id) == BK_UI_CMD_SAVE_CAPTURED);
    bk_face_ui_on_save_done(&ui, true, 3U, 1200U);
    CHECK(ui.mode == BK_UI_MODE_LOCK);
    /* Tap FACE DB button -> tap row 1 (ID 2) -> tap DELETE -> tap CONFIRM */
    CHECK(bk_face_ui_on_touch(&ui, 300, 270, db, 1250U, &target_id) == BK_UI_CMD_NONE);
    CHECK(ui.mode == BK_UI_MODE_MANAGE && ui.selected_idx == 0U);
    CHECK(bk_face_ui_on_touch(&ui, 150, 90, db, 1300U, &target_id) == BK_UI_CMD_NONE);
    CHECK(ui.selected_idx == 1U);
    CHECK(bk_face_ui_on_touch(&ui, 190, 270, db, 1350U, &target_id) == BK_UI_CMD_NONE);
    CHECK(ui.mode == BK_UI_MODE_DELETE_CONFIRM);
    CHECK(bk_face_ui_on_touch(&ui, 260, 175, db, 1400U, &target_id) == BK_UI_CMD_DELETE_PROFILE);
    CHECK(target_id == 2U);

    /* OSD renderer smoke test (ensures zero OOB under ASan across all modes) */
    uint16_t *fb = (uint16_t *)calloc(BK_OSD_PHYS_W * BK_OSD_PHYS_H, sizeof(uint16_t));
    CHECK(fb != NULL);
    const bk_face_osd_det_t det = {
        .has_face = true, .face_count = 1U, .score = 0.85f,
        .x1 = 60.0f, .y1 = 50.0f, .x2 = 220.0f, .y2 = 230.0f, .quality_ok = true
    };
    const bk_face_ui_mode_t modes[] = {
        BK_UI_MODE_LOCK, BK_UI_MODE_ENROLL, BK_UI_MODE_ENROLL_CONFIRM,
        BK_UI_MODE_MANAGE, BK_UI_MODE_DELETE_CONFIRM, BK_UI_MODE_CLEAR_CONFIRM
    };
    for (size_t i = 0U; i < sizeof(modes) / sizeof(modes[0]); i++) {
        ui.mode = modes[i];
        bk_face_osd_render_rgb565(fb, &ui, db, &det, 960U);
    }
    /* Verify non-zero pixels were rendered */
    size_t non_zero = 0U;
    for (size_t i = 0U; i < BK_OSD_PHYS_W * BK_OSD_PHYS_H; i++) {
        if (fb[i] != 0U) {
            non_zero++;
        }
    }
    CHECK(non_zero > 5000U);

    free(fb);
    free(db);
}

int main(void)
{
    test_similarity_transform();
    test_sp_to_mp_keypoint_map();
    test_l2_and_cosine();
    test_db_ops_and_serialization();
    test_smart_lock_fsm();
    test_ui_fsm_and_osd();

    printf("PASS: example face_recognition (similarity + SP->MP map + L2/cosine + CRC32 archive + 1:N match + smart_lock FSM + UI/OSD)\n");
    return 0;
}
