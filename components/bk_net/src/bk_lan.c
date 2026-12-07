/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_of_net.h"

#include <stdio.h>

static bool json_escape_str(const char *src, char *dst, size_t dst_size)
{
    size_t j = 0U;
    for (size_t i = 0U; src[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (j + 2U >= dst_size) {
                return false;
            }
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c < 0x20U) {
            if (j + 6U >= dst_size) {
                return false;
            }
            snprintf(dst + j, dst_size - j, "\\u%04x", (unsigned int)c);
            j += 6U;
        } else {
            if (j + 1U >= dst_size) {
                return false;
            }
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
    return true;
}

bk_err_t bk_lan_format_announce(const char *device_id,
                                uint32_t ipv4_addr_be,
                                char *out_json,
                                size_t out_size)
{
    if (device_id == NULL || out_json == NULL || out_size < 64U) {
        return BK_ERR_INVALID_ARG;
    }
    char escaped_id[192];
    if (!json_escape_str(device_id, escaped_id, sizeof(escaped_id))) {
        return BK_ERR_PAYLOAD_TOO_LARGE;
    }
    unsigned int b0 = (ipv4_addr_be >> 24U) & 0xFFU;
    unsigned int b1 = (ipv4_addr_be >> 16U) & 0xFFU;
    unsigned int b2 = (ipv4_addr_be >> 8U) & 0xFFU;
    unsigned int b3 = ipv4_addr_be & 0xFFU;

    int n = snprintf(out_json,
                     out_size,
                     "{\"type\":\"lan_announce\",\"device_id\":\"%s\",\"ip\":\"%u.%u.%u.%u\"}",
                     escaped_id,
                     b0,
                     b1,
                     b2,
                     b3);
    if (n < 0 || (size_t)n >= out_size) {
        return BK_ERR_PAYLOAD_TOO_LARGE;
    }
    return BK_OK;
}
