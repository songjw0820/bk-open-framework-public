/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_port_mem.h"
#include "bk_storage.h"

#include "../../../tests/host_check.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static size_t committed_record_end(const uint8_t *flash, size_t n, int *put_count, int *tomb_count);

static bool mem_contains_substr(const uint8_t *haystack, size_t hlen, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0 || hlen < nlen) {
        return false;
    }
    for (size_t i = 0; i + nlen <= hlen; ++i) {
        if (memcmp(haystack + i, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

static void test_sensitive_credential_encryption_and_scrubbing(void)
{
    uint8_t flash_sim[4096];
    memset(flash_sim, 0, sizeof(flash_sim));

    bk_storage_config_t cfg = {
        .flash_sim_buf = flash_sim,
        .flash_sim_size = sizeof(flash_sim),
    };
    bk_storage_handle_t st = NULL;
    CHECK(bk_storage_open(&cfg, &st) == BK_OK);

    const char *secret_psk = "SuperSecretWiFiPassword_2026!";
    CHECK(bk_storage_set_blob(st,
                               "wifi",
                               "psk0",
                               secret_psk,
                               strlen(secret_psk) + 1U,
                               BK_STORAGE_FLAG_SENSITIVE) == BK_OK);

    /* Raw flash buffer must NOT contain plaintext password */
    CHECK(!mem_contains_substr(flash_sim, sizeof(flash_sim), secret_psk));

    /* Reopen from flash_sim and verify decryption */
    bk_storage_close(st);
    st = NULL;
    CHECK(bk_storage_open(&cfg, &st) == BK_OK);

    char out_buf[64] = {0};
    size_t out_len = sizeof(out_buf);
    uint32_t out_flags = 0;
    CHECK(bk_storage_get_blob(st, "wifi", "psk0", out_buf, &out_len, &out_flags) == BK_OK);
    CHECK(strcmp(out_buf, secret_psk) == 0);
    CHECK((out_flags & BK_STORAGE_FLAG_SENSITIVE) != 0U);

    /* Erase commits a tombstone, then scrubs PUT payloads. The image is not all zeros. */
    CHECK(bk_storage_erase_ns(st, "wifi") == BK_OK);
    CHECK(!mem_contains_substr(flash_sim, sizeof(flash_sim), secret_psk));
    int puts = 0;
    int tombs = 0;
    (void)committed_record_end(flash_sim, sizeof(flash_sim), &puts, &tombs);
    CHECK(puts == 0 && tombs == 1);
    bk_storage_close(st);
    st = NULL;
    CHECK(bk_storage_open(&cfg, &st) == BK_OK);
    out_len = sizeof(out_buf);
    CHECK(bk_storage_get_blob(st, "wifi", "psk0", out_buf, &out_len, NULL) == BK_ERR_NOT_FOUND);

    bk_storage_close(st);
}

static void test_power_loss_half_record_rollback(void)
{
    uint8_t flash_sim[4096];
    memset(flash_sim, 0, sizeof(flash_sim));

    bk_storage_config_t cfg = {
        .flash_sim_buf = flash_sim,
        .flash_sim_size = sizeof(flash_sim),
    };
    bk_storage_handle_t st = NULL;
    CHECK(bk_storage_open(&cfg, &st) == BK_OK);

    const char *v1 = "stable_v1";
    CHECK(bk_storage_set_blob(st, "sys", "boot_cfg", v1, strlen(v1) + 1U, BK_STORAGE_FLAG_NONE) == BK_OK);

    /* Snapshot offset after first valid record */
    uint8_t snap[4096];
    memcpy(snap, flash_sim, sizeof(flash_sim));

    const char *v2 = "interrupted_v2_record";
    CHECK(bk_storage_set_blob(st, "sys", "boot_cfg", v2, strlen(v2) + 1U, BK_STORAGE_FLAG_NONE) == BK_OK);
    bk_storage_close(st);

    /* Corrupt the commit trailer of the second record to simulate mid-write power loss */
    for (size_t i = sizeof(flash_sim) - 1U; i > 0; --i) {
        if (flash_sim[i] != 0U) {
            flash_sim[i] ^= 0xFFU;
            break;
        }
    }

    st = NULL;
    CHECK(bk_storage_open(&cfg, &st) == BK_OK);
    CHECK(bk_storage_get_recovered_tail_records(st) == 1U);

    char out_buf[64] = {0};
    size_t out_len = sizeof(out_buf);
    CHECK(bk_storage_get_blob(st, "sys", "boot_cfg", out_buf, &out_len, NULL) == BK_OK);
    CHECK(strcmp(out_buf, v1) == 0);

    bk_storage_close(st);
}

/* On-disk layout mirrored from bk_storage.c. Not a second log implementation. */
#define TEST_REC_MAGIC  0x424B5354U
#define TEST_COMMIT_TAG 0x434D4954U
#define TEST_OP_PUT     1U
#define TEST_OP_TOMB    2U

typedef struct {
    uint32_t magic;
    uint8_t op;
    uint8_t reserved[3];
    uint32_t flags;
    char ns[BK_STORAGE_MAX_NS_LEN];
    char key[BK_STORAGE_MAX_KEY_LEN];
    uint32_t val_len;
    uint32_t payload_crc32;
} test_rec_hdr_t;

typedef struct {
    uint32_t header_crc32;
    uint32_t commit_tag;
} test_rec_tail_t;

_Static_assert(sizeof(test_rec_hdr_t) == 68U, "storage record header gained padding");
_Static_assert(sizeof(test_rec_tail_t) == 8U, "storage record tail gained padding");

static int g_fail;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fail = 1;
    } else {
        printf("OK: %s\n", msg);
    }
}

static bk_storage_handle_t open_image(uint8_t *flash, size_t n)
{
    bk_storage_config_t cfg = {
        .flash_sim_buf = flash,
        .flash_sim_size = n,
    };
    bk_storage_handle_t st = NULL;
    if (bk_storage_open(&cfg, &st) != BK_OK) {
        return NULL;
    }
    return st;
}

static int flash_has(const uint8_t *flash, size_t n, const void *needle, size_t nlen)
{
    if (nlen == 0U || n < nlen) {
        return 0;
    }
    for (size_t i = 0; i + nlen <= n; ++i) {
        if (memcmp(flash + i, needle, nlen) == 0) {
            return 1;
        }
    }
    return 0;
}

static size_t committed_record_end(const uint8_t *flash, size_t n, int *put_count, int *tomb_count)
{
    size_t off = 0U;
    if (put_count != NULL) {
        *put_count = 0;
    }
    if (tomb_count != NULL) {
        *tomb_count = 0;
    }
    while (off + sizeof(test_rec_hdr_t) <= n) {
        test_rec_hdr_t hdr;
        memcpy(&hdr, flash + off, sizeof(hdr));
        if (hdr.magic == 0U || hdr.magic == 0xFFFFFFFFU) {
            size_t probe = off;
            while (probe < n && (flash[probe] == 0U || flash[probe] == 0xFFU)) {
                probe++;
            }
            if (probe >= n || probe + sizeof(test_rec_hdr_t) > n) {
                break;
            }
            uint32_t next_magic = 0U;
            memcpy(&next_magic, flash + probe, sizeof(next_magic));
            if (next_magic != TEST_REC_MAGIC) {
                break;
            }
            off = probe;
            continue;
        }
        if (hdr.magic != TEST_REC_MAGIC || hdr.val_len > BK_STORAGE_MAX_VAL_LEN) {
            break;
        }
        size_t rec_total = sizeof(test_rec_hdr_t) + (size_t)hdr.val_len + sizeof(test_rec_tail_t);
        if (off + rec_total > n) {
            break;
        }
        const uint8_t *payload = flash + off + sizeof(test_rec_hdr_t);
        test_rec_tail_t tail;
        memcpy(&tail, payload + hdr.val_len, sizeof(tail));
        if (tail.commit_tag != TEST_COMMIT_TAG ||
            tail.header_crc32 != bk_storage_crc32(&hdr, sizeof(hdr)) ||
            hdr.payload_crc32 != bk_storage_crc32(payload, hdr.val_len)) {
            break;
        }
        if (hdr.op == TEST_OP_PUT && put_count != NULL) {
            *put_count += 1;
        }
        if (hdr.op == TEST_OP_TOMB && tomb_count != NULL) {
            *tomb_count += 1;
        }
        off += rec_total;
    }
    return off;
}

static void write_raw_put(uint8_t *flash,
                          size_t *off,
                          const char *ns,
                          const char *key,
                          const void *value,
                          uint32_t val_len)
{
    test_rec_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = TEST_REC_MAGIC;
    hdr.op = TEST_OP_PUT;
    hdr.flags = BK_STORAGE_FLAG_NONE;
    strncpy(hdr.ns, ns, BK_STORAGE_MAX_NS_LEN - 1U);
    strncpy(hdr.key, key, BK_STORAGE_MAX_KEY_LEN - 1U);
    hdr.val_len = val_len;
    hdr.payload_crc32 = bk_storage_crc32(value, val_len);
    test_rec_tail_t tail;
    tail.header_crc32 = bk_storage_crc32(&hdr, sizeof(hdr));
    tail.commit_tag = TEST_COMMIT_TAG;
    memcpy(flash + *off, &hdr, sizeof(hdr));
    if (val_len > 0U) {
        memcpy(flash + *off + sizeof(hdr), value, val_len);
    }
    memcpy(flash + *off + sizeof(hdr) + val_len, &tail, sizeof(tail));
    *off += sizeof(hdr) + (size_t)val_len + sizeof(tail);
}

static void test_delete_reopen_histories(void)
{
    uint8_t flash[4096];
    char buf[64];
    size_t len;

    memset(flash, 0, sizeof(flash));
    bk_storage_handle_t st = open_image(flash, sizeof(flash));
    expect(st != NULL, "open nonsensitive image");
    expect(bk_storage_set_blob(st, "cfg", "token", "OLDVALUE", 9, BK_STORAGE_FLAG_NONE) == BK_OK,
           "set OLDVALUE");
    expect(bk_storage_set_blob(st, "cfg", "token", "NEWVALUE", 9, BK_STORAGE_FLAG_NONE) == BK_OK,
           "set NEWVALUE");
    expect(bk_storage_delete_key(st, "cfg", "token") == BK_OK, "delete nonsensitive token");
    len = sizeof(buf);
    expect(bk_storage_get_blob(st, "cfg", "token", buf, &len, NULL) == BK_ERR_NOT_FOUND,
           "in-process get after delete is NOT_FOUND");
    bk_storage_close(st);
    st = open_image(flash, sizeof(flash));
    len = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    bk_err_t err = bk_storage_get_blob(st, "cfg", "token", buf, &len, NULL);
    expect(err == BK_ERR_NOT_FOUND, "nonsensitive delete stays gone across reopen");
    expect(!flash_has(flash, sizeof(flash), "OLDVALUE", 8) &&
               !flash_has(flash, sizeof(flash), "NEWVALUE", 8),
           "nonsensitive history plaintext is gone from the image");
    int puts = 0;
    int tombs = 0;
    (void)committed_record_end(flash, sizeof(flash), &puts, &tombs);
    expect(puts == 0 && tombs == 1, "nonsensitive delete leaves a tombstone and no PUT");
    bk_storage_close(st);

    memset(flash, 0, sizeof(flash));
    st = open_image(flash, sizeof(flash));
    expect(bk_storage_set_blob(st, "wifi", "psk", "secret-v1", 10, BK_STORAGE_FLAG_SENSITIVE) == BK_OK,
           "sensitive v1");
    expect(bk_storage_set_blob(st, "wifi", "psk", "secret-v2", 10, BK_STORAGE_FLAG_SENSITIVE) == BK_OK,
           "sensitive v2");
    expect(bk_storage_delete_key(st, "wifi", "psk") == BK_OK, "delete sensitive");
    bk_storage_close(st);
    st = open_image(flash, sizeof(flash));
    len = sizeof(buf);
    expect(bk_storage_get_blob(st, "wifi", "psk", buf, &len, NULL) == BK_ERR_NOT_FOUND,
           "sensitive-only history stays deleted across reopen");
    expect(!flash_has(flash, sizeof(flash), "secret-v1", 9) &&
               !flash_has(flash, sizeof(flash), "secret-v2", 9),
           "sensitive plaintext never resides in the image");
    bk_storage_close(st);

    const char *plain = "PLAINTEXT_PASSWORD";
    memset(flash, 0, sizeof(flash));
    st = open_image(flash, sizeof(flash));
    expect(bk_storage_set_blob(st, "sec", "psk", plain, strlen(plain) + 1U, BK_STORAGE_FLAG_NONE) == BK_OK,
           "store plaintext first");
    expect(bk_storage_set_blob(st, "sec", "psk", "NEWSECRET", 10, BK_STORAGE_FLAG_SENSITIVE) == BK_OK,
           "overwrite plaintext with sensitive");
    expect(flash_has(flash, sizeof(flash), plain, strlen(plain)),
           "nonsensitive predecessor stays in the image until a committed delete");
    expect(bk_storage_delete_key(st, "sec", "psk") == BK_OK, "delete mixed key");
    bk_storage_close(st);
    st = open_image(flash, sizeof(flash));
    len = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    err = bk_storage_get_blob(st, "sec", "psk", buf, &len, NULL);
    expect(err == BK_ERR_NOT_FOUND, "mixed history stays deleted across reopen");
    expect(!flash_has(flash, sizeof(flash), plain, strlen(plain)) &&
               !flash_has(flash, sizeof(flash), "NEWSECRET", 9),
           "mixed history plaintext is gone from the image");
    bk_storage_close(st);
}

static void test_erase_replay_and_repeat(void)
{
    uint8_t flash[4096];
    memset(flash, 0, sizeof(flash));
    bk_storage_handle_t st = open_image(flash, sizeof(flash));
    expect(bk_storage_set_blob(st, "cfg", "a", "alpha-old", 10, BK_STORAGE_FLAG_NONE) == BK_OK, "erase set a1");
    expect(bk_storage_set_blob(st, "cfg", "a", "alpha-new", 10, BK_STORAGE_FLAG_NONE) == BK_OK, "erase set a2");
    expect(bk_storage_set_blob(st, "cfg", "b", "beta-val", 9, BK_STORAGE_FLAG_SENSITIVE) == BK_OK, "erase set b");
    expect(bk_storage_set_blob(st, "other", "c", "keep-me", 8, BK_STORAGE_FLAG_NONE) == BK_OK, "other ns stays");
    expect(bk_storage_erase_ns(st, "cfg") == BK_OK, "erase cfg");
    uint8_t after_erase[4096];
    memcpy(after_erase, flash, sizeof(flash));
    expect(bk_storage_erase_ns(st, "cfg") == BK_OK, "erase cfg again");
    expect(memcmp(after_erase, flash, sizeof(flash)) == 0, "second erase appends nothing");
    char buf[32];
    size_t len = sizeof(buf);
    expect(bk_storage_get_blob(st, "cfg", "a", buf, &len, NULL) == BK_ERR_NOT_FOUND, "a gone in process");
    len = sizeof(buf);
    expect(bk_storage_get_blob(st, "other", "c", buf, &len, NULL) == BK_OK, "other ns survives erase");
    bk_storage_close(st);

    st = open_image(flash, sizeof(flash));
    len = sizeof(buf);
    expect(bk_storage_get_blob(st, "cfg", "a", buf, &len, NULL) == BK_ERR_NOT_FOUND, "erase a stays gone");
    len = sizeof(buf);
    expect(bk_storage_get_blob(st, "cfg", "b", buf, &len, NULL) == BK_ERR_NOT_FOUND, "erase b stays gone");
    len = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    expect(bk_storage_get_blob(st, "other", "c", buf, &len, NULL) == BK_OK && strcmp(buf, "keep-me") == 0,
           "other ns replays through scrubbed holes");
    expect(!flash_has(flash, sizeof(flash), "alpha-old", 9) &&
               !flash_has(flash, sizeof(flash), "alpha-new", 9) &&
               !flash_has(flash, sizeof(flash), "beta-val", 8),
           "erased namespace history plaintext is gone");
    int puts = 0;
    int tombs = 0;
    (void)committed_record_end(flash, sizeof(flash), &puts, &tombs);
    expect(puts == 1 && tombs == 2, "erase leaves the other PUT and one tombstone per live key");
    bk_storage_close(st);

    memset(flash, 0, sizeof(flash));
    st = open_image(flash, sizeof(flash));
    uint8_t before[256];
    expect(bk_storage_delete_key(st, "missing", "nope") == BK_ERR_NOT_FOUND, "absent delete");
    memcpy(before, flash, sizeof(before));
    expect(bk_storage_delete_key(st, "missing", "nope") == BK_ERR_NOT_FOUND, "repeat absent delete");
    expect(memcmp(before, flash, sizeof(before)) == 0, "absent delete does not write");
    bk_storage_close(st);
}

static void test_log_full_delete_is_unchanged(void)
{
    /* 3 records of 85 bytes fill 255/256, leaving one byte: a 76-byte tombstone must not fit. */
    uint8_t flash[256];
    memset(flash, 0, sizeof(flash));
    bk_storage_handle_t st = open_image(flash, sizeof(flash));
    expect(st != NULL, "open full-log image");
    const char *vals[3] = {"value-aa", "value-bb", "value-cc"};
    const char *keys[3] = {"k1", "k2", "k3"};
    for (int i = 0; i < 3; ++i) {
        expect(bk_storage_set_blob(st, "ns", keys[i], vals[i], 9, BK_STORAGE_FLAG_NONE) == BK_OK,
               "fill record");
    }
    expect(bk_storage_set_blob(st, "ns", "k4", "value-dd", 9, BK_STORAGE_FLAG_NONE) == BK_ERR_NO_MEM,
           "image is full");
    uint8_t before[256];
    memcpy(before, flash, sizeof(before));
    expect(bk_storage_delete_key(st, "ns", "k1") == BK_ERR_NO_MEM, "delete reports no log space");
    expect(memcmp(before, flash, sizeof(before)) == 0, "failed delete does not change the image");
    char buf[16];
    size_t len = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    expect(bk_storage_get_blob(st, "ns", "k1", buf, &len, NULL) == BK_OK && strcmp(buf, "value-aa") == 0,
           "failed delete keeps the live value");
    bk_storage_close(st);
    st = open_image(flash, sizeof(flash));
    len = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    expect(bk_storage_get_blob(st, "ns", "k1", buf, &len, NULL) == BK_OK && strcmp(buf, "value-aa") == 0,
           "failed delete is unchanged across reopen");
    bk_storage_close(st);

    memset(flash, 0, sizeof(flash));
    st = open_image(flash, sizeof(flash));
    expect(bk_storage_set_blob(st, "ns", "k1", "value-aa", 9, BK_STORAGE_FLAG_NONE) == BK_OK, "preflight k1");
    expect(bk_storage_set_blob(st, "ns", "k2", "value-bb", 9, BK_STORAGE_FLAG_NONE) == BK_OK, "preflight k2");
    memcpy(before, flash, sizeof(before));
    expect(bk_storage_erase_ns(st, "ns") == BK_ERR_NO_MEM,
           "erase_ns refuses when every live tombstone does not fit");
    expect(memcmp(before, flash, sizeof(before)) == 0, "failed erase_ns does not change the image");
    len = sizeof(buf);
    expect(bk_storage_get_blob(st, "ns", "k1", buf, &len, NULL) == BK_OK, "preflight keeps k1");
    len = sizeof(buf);
    expect(bk_storage_get_blob(st, "ns", "k2", buf, &len, NULL) == BK_OK, "preflight keeps k2");
    bk_storage_close(st);
}

static void test_torn_tombstone_before_commit(void)
{
    /*
     * Interruption is built at the uncommitted tail, before any scrub.
     * A committed tombstone whose PUT payloads were already scrubbed is not
     * expected to yield the old value if that tombstone is later damaged.
     */
    uint8_t flash[512];
    memset(flash, 0, sizeof(flash));
    bk_storage_handle_t st = open_image(flash, sizeof(flash));
    expect(bk_storage_set_blob(st, "cfg", "token", "KEEPVALUE", 10, BK_STORAGE_FLAG_NONE) == BK_OK,
           "value before torn append");
    bk_storage_close(st);

    size_t end = committed_record_end(flash, sizeof(flash), NULL, NULL);
    expect(end + sizeof(test_rec_hdr_t) + sizeof(test_rec_tail_t) < sizeof(flash), "room for a torn tail");
    expect(flash_has(flash, sizeof(flash), "KEEPVALUE", 9), "committed value still present before the tear");
    test_rec_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = TEST_REC_MAGIC;
    hdr.op = TEST_OP_TOMB;
    strncpy(hdr.ns, "cfg", BK_STORAGE_MAX_NS_LEN - 1U);
    strncpy(hdr.key, "token", BK_STORAGE_MAX_KEY_LEN - 1U);
    hdr.payload_crc32 = bk_storage_crc32(NULL, 0U);
    memcpy(flash + end, &hdr, sizeof(hdr));
    test_rec_tail_t tail;
    tail.header_crc32 = bk_storage_crc32(&hdr, sizeof(hdr));
    tail.commit_tag = 0U;
    memcpy(flash + end + sizeof(hdr), &tail, sizeof(tail));

    st = open_image(flash, sizeof(flash));
    expect(bk_storage_get_recovered_tail_records(st) == 1U, "torn uncommitted tombstone rolls back");
    char buf[16];
    size_t len = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    expect(bk_storage_get_blob(st, "cfg", "token", buf, &len, NULL) == BK_OK && strcmp(buf, "KEEPVALUE") == 0,
           "uncommitted tombstone does not delete");
    bk_storage_close(st);
}

static void test_old_log_and_hole_replay(void)
{
    uint8_t flash[1024];
    memset(flash, 0, sizeof(flash));
    size_t off = 0U;
    write_raw_put(flash, &off, "cfg", "token", "OLDVALUE", 9U);
    write_raw_put(flash, &off, "cfg", "token", "NEWVALUE", 9U);
    bk_storage_handle_t st = open_image(flash, sizeof(flash));
    char buf[16];
    size_t len = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    expect(bk_storage_get_blob(st, "cfg", "token", buf, &len, NULL) == BK_OK && strcmp(buf, "NEWVALUE") == 0,
           "old log without tombstones replays the newest PUT");
    expect(bk_storage_delete_key(st, "cfg", "token") == BK_OK, "delete old-log key");
    uint8_t once[1024];
    memcpy(once, flash, sizeof(once));
    expect(bk_storage_delete_key(st, "cfg", "token") == BK_ERR_NOT_FOUND, "second delete is NOT_FOUND");
    expect(memcmp(once, flash, sizeof(once)) == 0, "second delete does not write");
    bk_storage_close(st);
    st = open_image(flash, sizeof(flash));
    len = sizeof(buf);
    expect(bk_storage_get_blob(st, "cfg", "token", buf, &len, NULL) == BK_ERR_NOT_FOUND,
           "old-log delete stays gone across reopen");
    expect(!flash_has(flash, sizeof(flash), "OLDVALUE", 8) && !flash_has(flash, sizeof(flash), "NEWVALUE", 8),
           "old-log history plaintext is gone after delete");
    bk_storage_close(st);

    memset(flash, 0, sizeof(flash));
    off = 0U;
    write_raw_put(flash, &off, "cfg", "token", "FIRST", 6U);
    memset(flash + off, 0, 76U);
    off += 76U;
    write_raw_put(flash, &off, "cfg", "token", "SECOND", 7U);
    st = open_image(flash, sizeof(flash));
    len = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    expect(bk_storage_get_blob(st, "cfg", "token", buf, &len, NULL) == BK_OK && strcmp(buf, "SECOND") == 0,
           "replay skips a zero hole and keeps the later PUT");
    bk_storage_close(st);
}

int main(void)
{
    bk_port_reset_mem_stats();
    test_sensitive_credential_encryption_and_scrubbing();
    test_power_loss_half_record_rollback();
    test_delete_reopen_histories();
    test_erase_replay_and_repeat();
    test_log_full_delete_is_unchanged();
    test_torn_tombstone_before_commit();
    test_old_log_and_hole_replay();
    CHECK(g_fail == 0);

    bk_port_mem_stats_t mstats;
    bk_port_get_mem_stats(&mstats);
    CHECK(mstats.current_allocated_bytes == 0U);
    CHECK(mstats.active_allocations == 0U);

    printf("PASS: test_storage_security (CRC32, power-loss rollback, sensitive credential scrubbing)\n");
    return 0;
}
