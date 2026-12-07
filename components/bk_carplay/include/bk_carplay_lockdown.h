/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Apple Lockdown XML plist helpers, PairRecord schema, and target
 * Pairing + TLS 1.2 + StartService(com.apple.carkit.service) worker.
 * Adapted from CarPlay-Tab5 (main/lockdown_xml.h, main/lockdown_client.cpp).
 */
#ifndef BK_CARPLAY_LOCKDOWN_H
#define BK_CARPLAY_LOCKDOWN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bk_carplay.h"
#include "bk_carplay_iap2.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BK_CP_PAIR_RECORD_MAGIC 0x43505232U /* "CPR2" */

typedef struct {
    uint32_t magic;
    uint8_t trusted;
    uint8_t phone_key_hash[32];
    char host_id[37];
    char buid[37];
    char root_key[2048];
    char root_cert[1536];
    char host_cert[1536];
    char device_cert[1536];
} bk_cp_pair_record_t;

typedef enum {
    BK_CP_LOCKDOWN_EVT_TRUST_PENDING = 0,
    BK_CP_LOCKDOWN_EVT_PAIRED,
    BK_CP_LOCKDOWN_EVT_TLS_READY,
    BK_CP_LOCKDOWN_EVT_CARKIT_READY,
    BK_CP_LOCKDOWN_EVT_ERROR,
} bk_cp_lockdown_evt_t;

typedef void (*bk_cp_lockdown_cb_t)(bk_cp_lockdown_evt_t evt,
                                    uint32_t generation,
                                    uint16_t carkit_port,
                                    bool carkit_ssl,
                                    const char *detail,
                                    void *ctx);

/* Pure C11 XML plist helpers (host-testable). */
bool bk_cp_plist_get_text(const char *xml,
                          const char *key,
                          const char *type,
                          char *out,
                          size_t cap);
bool bk_cp_plist_get_bool(const char *xml, const char *key, bool *out);
bool bk_cp_plist_get_error(const char *xml, char *out, size_t cap);
bool bk_cp_plist_get_uint16(const char *xml, const char *key, uint16_t *out);

bool bk_cp_pair_record_valid(const bk_cp_pair_record_t *rec);
void bk_cp_pair_record_storage_key(const uint8_t phone_key_hash[32], char out_key[16]);
void bk_cp_uuid_v4_from_bytes(const uint8_t rand16[16], char out[37]);

/* Single-slot flash has no second copy. Erase is allowed only when that
 * slot does not already hold a valid record. Two slots erase the inactive one. */
bool bk_cp_pair_save_may_erase(uint32_t nslots, bool only_slot_has_valid_record);

/* One 32-bit atomic word (avoids 64-bit __atomic_*_8 on 32-bit ARM Cortex-M):
 * bit 31 is busy (running/pending), bits 30..0 are the queued generation.
 * start() returns true when the caller must create the worker.
 * take() returns the queued generation, or 0 after moving to idle. */
bool bk_cp_ld_gate_start(uint32_t *word, uint32_t gen);
uint32_t bk_cp_ld_gate_take(uint32_t *word, uint32_t self_gen);
void bk_cp_ld_gate_abandon(uint32_t *word);
bool bk_cp_ld_gate_busy(uint32_t word);

/* Target Lockdown Pairing + TLS + CarKit + iAP2 worker (BK7259 target). */
void bk_carplay_lockdown_set_cb(bk_cp_lockdown_cb_t cb, void *ctx);
void bk_carplay_lockdown_set_iap2_cfg(int ncm_interface,
                                      const bk_cp_auth_provider_t *auth_provider,
                                      void (*on_iap2_event)(bk_cp_iap2_evt_t evt,
                                                            uint32_t generation,
                                                            const char *detail,
                                                            void *ctx),
                                      void *iap2_ctx);
bool bk_carplay_lockdown_start(uint32_t mux_generation);
bool bk_carplay_lockdown_is_running(void);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_LOCKDOWN_H */
