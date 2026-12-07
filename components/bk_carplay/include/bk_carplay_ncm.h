/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * USB CarPlay descriptor discovery (USBMUX + CDC-NCM) and NTB16 codec.
 * Adapted from CarPlay-Tab5 (main/core/ncm_descriptor.{h,c}, ntb16.h).
 */
#ifndef BK_CARPLAY_NCM_H
#define BK_CARPLAY_NCM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t control_intf;
    uint8_t data_intf;
    uint8_t data_alt;
    uint8_t ep_in;
    uint8_t ep_out;
    uint8_t ep_notify;
    uint8_t mac_string_idx;
    uint16_t in_mps;
    uint16_t out_mps;
    uint16_t notify_mps;
} bk_cp_ncm_desc_t;

typedef struct {
    uint8_t intf;
    uint8_t alt;
    uint8_t ep_in;
    uint8_t ep_out;
    uint16_t in_mps;
    uint16_t out_mps;
} bk_cp_usbmux_desc_t;

typedef struct {
    bool has_ncm;
    bool has_usbmux;
    uint8_t config_value;
    bk_cp_ncm_desc_t ncm;
    bk_cp_usbmux_desc_t usbmux;
} bk_cp_usb_endpoints_t;

typedef bool (*bk_cp_ntb16_frame_cb_t)(const uint8_t *frame, size_t len, void *ctx);

bool bk_cp_ncm_discover(const uint8_t *config_desc, size_t len, bk_cp_ncm_desc_t *out);
bool bk_cp_usbmux_discover(const uint8_t *config_desc, size_t len, bk_cp_usbmux_desc_t *out);
bool bk_cp_usb_scan_config(const uint8_t *config_desc, size_t len, bk_cp_usb_endpoints_t *out);

size_t bk_cp_ntb16_build(uint8_t *out,
                         size_t capacity,
                         const uint8_t *eth_frame,
                         size_t eth_len,
                         uint16_t sequence,
                         uint16_t usb_mps);

bool bk_cp_ntb16_parse(const uint8_t *block,
                       size_t block_len,
                       bk_cp_ntb16_frame_cb_t on_frame,
                       void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* BK_CARPLAY_NCM_H */
