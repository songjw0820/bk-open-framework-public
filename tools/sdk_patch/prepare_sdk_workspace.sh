#!/usr/bin/env bash
set -euo pipefail

# Prepare a self-contained patched SDK workspace under .build/sdk/bk_avdk_smp
# (inside the framework root so it is visible inside Docker /work/framework).

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

SDK_DIR=""
PROFILE="bk7259_usb_4g_ecm"
BOARD="bk7259_qfn128b_evb_v1"
EXAMPLE="usb_4g_ecm"
WORKSPACE_DIR="$REPO_ROOT/.build/sdk/bk_avdk_smp"
CHECK_ONLY=0
UPDATE_ONLY=0

usage() {
    cat <<'EOF'
Usage: prepare_sdk_workspace.sh --sdk-dir PATH [options]

Options:
  --sdk-dir PATH        Clean bk_avdk_smp checkout matching locked SHA
  --profile NAME        Platform profile (default: bk7259_usb_4g_ecm)
  --board NAME          Board directory under boards/ (default: bk7259_qfn128b_evb_v1)
  --example NAME        Example directory under examples/ (default: usb_4g_ecm)
  --workspace PATH      Output patched SDK path (default: .build/sdk/bk_avdk_smp)
  --check-only          Only verify SDK + patches + board GPIO conflict without creating workspace
  -h, --help            Show help
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --sdk-dir) SDK_DIR="${2:?missing value}"; shift 2 ;;
        --profile) PROFILE="${2:?missing value}"; shift 2 ;;
        --board) BOARD="${2:?missing value}"; shift 2 ;;
        --example) EXAMPLE="${2:?missing value}"; shift 2 ;;
        --workspace) WORKSPACE_DIR="${2:?missing value}"; shift 2 ;;
        --check-only) CHECK_ONLY=1; shift ;;
        --update-only) UPDATE_ONLY=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "ERROR: unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

if [ -z "$SDK_DIR" ]; then
    echo "ERROR: --sdk-dir is required" >&2
    exit 2
fi

SDK_DIR="$(cd "$SDK_DIR" && pwd)"
BOARD_DIR="$REPO_ROOT/boards/$BOARD"
EXAMPLE_DIR="$REPO_ROOT/examples/$EXAMPLE"
PATCH_MANIFEST="$REPO_ROOT/sdk_patches/bk_avdk_smp/manifest.yaml"
CHIP="bk7259"
CONFIG_FILE_NAME="defconfig"
if [[ "$BOARD" == bk7258* ]]; then
    CHIP="bk7258"
    CONFIG_FILE_NAME="config"
fi

# 1. Validate profile and clean SDK checkout
python3 "$REPO_ROOT/tools/bk" doctor --profile "$PROFILE" --sdk-dir "$SDK_DIR"

# 2. Check AP/CP GPIO32 ownership conflict
if [ -f "$BOARD_DIR/cp/usr_gpio_cfg.h" ] && grep -q "GPIO_32" "$BOARD_DIR/cp/usr_gpio_cfg.h"; then
    echo "ERROR: CP usr_gpio_cfg.h must not claim GPIO_32 (VBUS UVC_ON belongs exclusively to AP)" >&2
    exit 3
fi

# 3. Check patches against clean SDK (only for BK7259 v4.0.1.11)
if [ "$CHIP" = "bk7259" ] && [ "$UPDATE_ONLY" -eq 0 ]; then
    python3 "$SCRIPT_DIR/apply_sdk_patches.py" --manifest "$PATCH_MANIFEST" --sdk-dir "$SDK_DIR" --check
fi

if [ "$CHECK_ONLY" -eq 1 ]; then
    echo "Check-only succeeded for $PROFILE"
    exit 0
fi

# 4. Create self-contained temporary SDK workspace (no host-absolute symlinks or alternates)
if [ "$UPDATE_ONLY" -eq 1 ] && [ -d "$WORKSPACE_DIR/.git" ]; then
    echo "[UPDATE ONLY] Reusing existing workspace: $WORKSPACE_DIR"
else
    rm -rf "$WORKSPACE_DIR"
    mkdir -p "$(dirname "$WORKSPACE_DIR")"
    git clone --no-hardlinks "$SDK_DIR" "$WORKSPACE_DIR"

    # 5. Apply patches in manifest order (BK7259 v4.0.1.11)
    if [ "$CHIP" = "bk7259" ] && [ "$UPDATE_ONLY" -eq 0 ]; then
        python3 "$SCRIPT_DIR/apply_sdk_patches.py" --manifest "$PATCH_MANIFEST" --sdk-dir "$WORKSPACE_DIR" --apply
    elif [ "$CHIP" = "bk7258" ] && [ "$EXAMPLE" = "usb_4g_ecm" ]; then
    python3 - "$WORKSPACE_DIR" <<'PY_V311_USB'
import pathlib
import sys

ws = pathlib.Path(sys.argv[1])

# 1) ap/components/bk_usb/Kconfig: add USBH_CDC_ECM and USB_HOST_FIFO_LAYOUT_4BULK
kconfig = ws / "ap/components/bk_usb/Kconfig"
ktext = kconfig.read_text(encoding="utf-8")
if "config USBH_CDC_ECM" not in ktext:
    needle = "\t\tconfig USB_CDC\n\t\t\tbool \"Enable Usb Cdc\"\n\t\t\tdefault n\n"
    add = needle + """
\t\tconfig USBH_CDC_ECM
\t\t\tdepends on USB_HOST
\t\t\tbool "Enable Usb Host CDC ECM"
\t\t\tdefault n

\t\tconfig USB_HOST_FIFO_LAYOUT_4BULK
\t\t\tdepends on USB_HOST
\t\t\tbool "Enable 4x512B bulk FIFO layout for composite 4G modems"
\t\t\tdefault n
"""
    assert needle in ktext, f"missing USB_CDC block in {kconfig}"
    kconfig.write_text(ktext.replace(needle, add, 1), encoding="utf-8")

# 2) ap/components/bk_usb/CMakeLists.txt: compile usbh_cdc_ecm.c when CONFIG_USBH_CDC_ECM
cmake = ws / "ap/components/bk_usb/CMakeLists.txt"
ctext = cmake.read_text(encoding="utf-8")
if "usbh_cdc_ecm.c" not in ctext:
    needle = "\t\tif (CONFIG_USB_CDC)\n\t\t\tlist(APPEND srcs\n\t\t\t\tCherryUSB/class/cdc/usbh_cdc_acm.c\n\t\t\t)\n\t\tendif() # CONFIG_USB_CDC\n"
    add = needle + """
\t\tif (CONFIG_USBH_CDC_ECM)
\t\t\tlist(APPEND incs
\t\t\t\t../../include/components/cherryusb
\t\t\t)
\t\t\tlist(APPEND srcs
\t\t\t\tCherryUSB/class/cdc/usbh_cdc_ecm.c
\t\t\t)
\t\tendif() # CONFIG_USBH_CDC_ECM
"""
    assert needle in ctext, f"missing CONFIG_USB_CDC block in {cmake}"
    ctext = ctext.replace(needle, add, 1)
    ctext = ctext.replace(
        "PRIV_REQUIRES bk_common driver bk_vfs)",
        "PRIV_REQUIRES bk_common driver bk_vfs lwip_intf_v2_1)",
        1,
    )
    cmake.write_text(ctext, encoding="utf-8")

# 3) ap/components/bk_usb/CherryUSB/port/beken_musb/usb_hc_beken_musb.c: 4BULK FIFO layout
musb = ws / "ap/components/bk_usb/CherryUSB/port/beken_musb/usb_hc_beken_musb.c"
mtext = musb.read_text(encoding="utf-8")
if "CONFIG_USB_HOST_FIFO_LAYOUT_4BULK" not in mtext:
    old_defs = """/* 
 * 1024bytes & 512bytes:
 */
#define SZ_512_TO_1024_EP_BASE_INDEX 1
#define SZ_512_TO_1024_EP_MAX_INDEX USBEPToIndex(USB_EP_4)
#define SZ_512_TO_1024_E_OFFSET 1024

/*
 * 64bytes:
 */
#define SZ_8_TO_64_EP_BASE_INDEX USBEPToIndex(USB_EP_4)
#define SZ_8_TO_64_EP_MAX_INDEX CONIFG_USB_MUSB_PIPE_NUM
#define SZ_8_TO_64_E_OFFSET 64"""
    new_defs = """#if CONFIG_USB_HOST_FIFO_LAYOUT_4BULK
#define SZ_512_TO_1024_EP_BASE_INDEX 1
#define SZ_512_TO_1024_EP_MAX_INDEX 5
#define SZ_512_TO_1024_E_OFFSET 512
#define SZ_512_TO_1024_TXFIFOSZ USB_TXFIFOSZ_SIZE_512
#define SZ_512_TO_1024_RXFIFOSZ USB_RXFIFOSZ_SIZE_512

#define SZ_8_TO_64_EP_BASE_INDEX 5
#define SZ_8_TO_64_EP_MAX_INDEX 8
#define SZ_8_TO_64_E_OFFSET 64
#define SZ_8_TO_64_TXFIFOSZ USB_TXFIFOSZ_SIZE_64
#define SZ_8_TO_64_RXFIFOSZ USB_RXFIFOSZ_SIZE_64
#else
/* 
 * 1024bytes & 512bytes:
 */
#define SZ_512_TO_1024_EP_BASE_INDEX 1
#define SZ_512_TO_1024_EP_MAX_INDEX USBEPToIndex(USB_EP_4)
#define SZ_512_TO_1024_E_OFFSET 1024
#define SZ_512_TO_1024_TXFIFOSZ USB_TXFIFOSZ_SIZE_1024
#define SZ_512_TO_1024_RXFIFOSZ USB_RXFIFOSZ_SIZE_1024

/*
 * 64bytes:
 */
#define SZ_8_TO_64_EP_BASE_INDEX USBEPToIndex(USB_EP_4)
#define SZ_8_TO_64_EP_MAX_INDEX CONIFG_USB_MUSB_PIPE_NUM
#define SZ_8_TO_64_E_OFFSET 64
#define SZ_8_TO_64_TXFIFOSZ USB_TXFIFOSZ_SIZE_128
#define SZ_8_TO_64_RXFIFOSZ USB_RXFIFOSZ_SIZE_128
#endif"""
    assert old_defs in mtext, f"missing FIFO defs in {musb}"
    mtext = mtext.replace(old_defs, new_defs, 1)

    old_init = """        if(i < SZ_512_TO_1024_EP_MAX_INDEX) {
            fifo_offset += 128;
            HWREGB(USB_BASE + MUSB_TXFIFOSZ_OFFSET) = USB_TXFIFOSZ_SIZE_1024;
            HWREGH(USB_BASE + MUSB_TXFIFOADD_OFFSET) = fifo_offset;
            HWREGB(USB_BASE + MUSB_RXFIFOSZ_OFFSET) = USB_RXFIFOSZ_SIZE_1024;
            HWREGH(USB_BASE + MUSB_RXFIFOADD_OFFSET) = fifo_offset;
            fifo_offset += SZ_512_TO_1024_E_OFFSET;
        } else if(i < SZ_8_TO_64_EP_MAX_INDEX){
            fifo_offset += 16;
            HWREGB(USB_BASE + MUSB_TXFIFOSZ_OFFSET) = USB_TXFIFOSZ_SIZE_128;
            HWREGH(USB_BASE + MUSB_TXFIFOADD_OFFSET) = fifo_offset;
            HWREGB(USB_BASE + MUSB_RXFIFOSZ_OFFSET) = USB_RXFIFOSZ_SIZE_128;
            HWREGH(USB_BASE + MUSB_RXFIFOADD_OFFSET) = fifo_offset;
            fifo_offset += SZ_8_TO_64_E_OFFSET;"""
    new_init = """        if(i < SZ_512_TO_1024_EP_MAX_INDEX) {
            fifo_offset += 128;
            HWREGB(USB_BASE + MUSB_TXFIFOSZ_OFFSET) = SZ_512_TO_1024_TXFIFOSZ;
            HWREGH(USB_BASE + MUSB_TXFIFOADD_OFFSET) = fifo_offset;
            HWREGB(USB_BASE + MUSB_RXFIFOSZ_OFFSET) = SZ_512_TO_1024_RXFIFOSZ;
            HWREGH(USB_BASE + MUSB_RXFIFOADD_OFFSET) = fifo_offset;
            fifo_offset += SZ_512_TO_1024_E_OFFSET;
        } else if(i < SZ_8_TO_64_EP_MAX_INDEX){
            fifo_offset += 16;
            HWREGB(USB_BASE + MUSB_TXFIFOSZ_OFFSET) = SZ_8_TO_64_TXFIFOSZ;
            HWREGH(USB_BASE + MUSB_TXFIFOADD_OFFSET) = fifo_offset;
            HWREGB(USB_BASE + MUSB_RXFIFOSZ_OFFSET) = SZ_8_TO_64_RXFIFOSZ;
            HWREGH(USB_BASE + MUSB_RXFIFOADD_OFFSET) = fifo_offset;
            fifo_offset += SZ_8_TO_64_E_OFFSET;"""
    assert old_init in mtext, f"missing FIFO init in {musb}"
    mtext = mtext.replace(old_init, new_init, 1)
    old_ep_chk = "    if (ep_idx > CONIFG_USB_MUSB_PIPE_NUM) {"
    new_ep_chk = "    if (ep_idx > 15) {"
    assert old_ep_chk in mtext, f"missing ep_idx check in {musb}"
    mtext = mtext.replace(old_ep_chk, new_ep_chk, 1)
    for bad_rx in (
        """                        if ((size < pipe->ep_mps && size != 0) || (urb->transfer_buffer_length == 0)) {
                            urb->errorcode = 0;
                            musb_pipe_waitup(pipe);
                            if(urb->transfer_buffer_length > 0) {
                                pipe->urb = urb;
                                HWREGB(USB_BASE + MUSB_IND_RXCSRL_OFFSET) |= USB_RXCSRL1_REQPKT;
                            }
                        }""",
        """        if ((urb->actual_length < pipe->ep_mps) || (urb->transfer_buffer_length == 0)) {
            urb->errorcode = 0;
            musb_pipe_waitup(pipe);
            if(urb->transfer_buffer_length > 0) {
                pipe->urb = urb;
                HWREGB(USB_BASE + MUSB_IND_RXCSRL_OFFSET) |= USB_RXCSRL1_REQPKT;
            }
        }""",
    ):
        assert bad_rx in mtext, f"missing short-packet rx re-arm block in {musb}"
        mtext = mtext.replace(
            bad_rx,
            bad_rx.replace(
                "\n                            if(urb->transfer_buffer_length > 0) {\n"
                "                                pipe->urb = urb;\n"
                "                                HWREGB(USB_BASE + MUSB_IND_RXCSRL_OFFSET) |= USB_RXCSRL1_REQPKT;\n"
                "                            }",
                "",
            ).replace(
                "\n            if(urb->transfer_buffer_length > 0) {\n"
                "                pipe->urb = urb;\n"
                "                HWREGB(USB_BASE + MUSB_IND_RXCSRL_OFFSET) |= USB_RXCSRL1_REQPKT;\n"
                "            }",
                "",
            ),
            1,
        )
    musb.write_text(mtext, encoding="utf-8")

# 4) ap/include/components/cherryusb/usbh_cdc_ecm.h & usbh_cdc_ecm.c: port to v3.1.1.10 CherryUSB API + fallback MAC
ecm_h = ws / "ap/include/components/cherryusb/usbh_cdc_ecm.h"
ehtext = ecm_h.read_text(encoding="utf-8")
ehtext = ehtext.replace(
    "    struct usb_endpoint_descriptor *bulkin;  /* Bulk IN endpoint */\n"
    "    struct usb_endpoint_descriptor *bulkout; /* Bulk OUT endpoint */\n"
    "    struct usb_endpoint_descriptor *intin;   /* Interrupt IN endpoint */",
    "    usbh_pipe_t bulkin;  /* Bulk IN endpoint */\n"
    "    usbh_pipe_t bulkout; /* Bulk OUT endpoint */\n"
    "    usbh_pipe_t intin;   /* Interrupt IN endpoint */",
    1,
)
ecm_h.write_text(ehtext, encoding="utf-8")

ecm = ws / "ap/components/bk_usb/CherryUSB/class/cdc/usbh_cdc_ecm.c"
ecm.write_text("""/*
 * Copyright (c) 2024, sakumisu
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdlib.h>
#include <os/os.h>
#include "usbh_core.h"
#include "usbh_cdc_ecm.h"

#undef USB_DBG_TAG
#define USB_DBG_TAG "usbh_cdc_ecm"
#include "usb_log.h"

#define DEV_FORMAT "/dev/cdc_ether"

#define DESC_bLength            0
#define DESC_bDescriptorType    1
#define DESC_bDescriptorSubType 2

#define INTF_DESC_bInterfaceNumber  2
#define INTF_DESC_bAlternateSetting 3

#define CONFIG_USBHOST_CDC_ECM_PKT_FILTER     0x000C
#define CONFIG_USBHOST_CDC_ECM_ETH_MAX_SEGSZE 1514U
#define CDC_ECM_RX_BUF_SIZE                   2048U
#define ECM_WAIT_FOREVER                      0xFFFFFFFFU

static USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_cdc_ecm_rx_buffer[CDC_ECM_RX_BUF_SIZE];
static USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_cdc_ecm_tx_buffer[CONFIG_USBHOST_CDC_ECM_ETH_MAX_SEGSZE];
static USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_cdc_ecm_inttx_buffer[16];
static USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_cdc_ecm_str_buffer[64];

static struct usbh_cdc_ecm g_cdc_ecm_class;
static uint16_t g_cdc_ecm_bulkin_mps = 512U;
static volatile bool g_cdc_ecm_rx_running = false;
static volatile bool g_cdc_ecm_rx_active = false;
static beken_semaphore_t g_cdc_ecm_rx_exit_sem = NULL;

static int usbh_cdc_ecm_set_eth_packet_filter(struct usbh_cdc_ecm *cdc_ecm_class, uint16_t filter_value)
{
    struct usb_setup_packet *setup = &cdc_ecm_class->hport->setup;

    setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_INTERFACE;
    setup->bRequest = CDC_REQUEST_SET_ETHERNET_PACKET_FILTER;
    setup->wValue = filter_value;
    setup->wIndex = cdc_ecm_class->ctrl_intf;
    setup->wLength = 0;

    return usbh_control_transfer(cdc_ecm_class->hport->ep0, setup, NULL);
}

static int usbh_cdc_ecm_set_interface(struct usbh_hubport *hport, uint8_t intf, uint8_t altsetting)
{
    struct usb_setup_packet *setup = &hport->setup;

    setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_STANDARD | USB_REQUEST_RECIPIENT_INTERFACE;
    setup->bRequest = USB_REQUEST_SET_INTERFACE;
    setup->wValue = altsetting;
    setup->wIndex = intf;
    setup->wLength = 0;

    return usbh_control_transfer(hport->ep0, setup, NULL);
}

static int usbh_cdc_ecm_read_mac_string(struct usbh_hubport *hport, uint8_t str_idx, char *out_ascii)
{
    struct usb_setup_packet *setup = &hport->setup;
    int ret;

    memset(g_cdc_ecm_str_buffer, 0, sizeof(g_cdc_ecm_str_buffer));
    setup->bmRequestType = USB_REQUEST_DIR_IN | USB_REQUEST_STANDARD | USB_REQUEST_RECIPIENT_DEVICE;
    setup->bRequest = USB_REQUEST_GET_DESCRIPTOR;
    setup->wValue = (uint16_t)((USB_DESCRIPTOR_TYPE_STRING << 8) | str_idx);
    setup->wIndex = 0x0409U;
    setup->wLength = sizeof(g_cdc_ecm_str_buffer);

    ret = usbh_control_transfer(hport->ep0, setup, g_cdc_ecm_str_buffer);
    if (ret < 0 || g_cdc_ecm_str_buffer[0] < 26) {
        return -1;
    }
    for (int i = 0; i < 12; i++) {
        out_ascii[i] = (char)g_cdc_ecm_str_buffer[2 + i * 2];
    }
    return 0;
}

int usbh_cdc_ecm_get_connect_status(struct usbh_cdc_ecm *cdc_ecm_class)
{
    int ret;

    memset(g_cdc_ecm_inttx_buffer, 0, sizeof(g_cdc_ecm_inttx_buffer));
    usbh_int_urb_fill(&cdc_ecm_class->intin_urb, cdc_ecm_class->intin, g_cdc_ecm_inttx_buffer, 16, 100U, NULL, NULL);
    ret = usbh_submit_urb(&cdc_ecm_class->intin_urb);
    if (ret < 0) {
        return ret;
    }

    if (g_cdc_ecm_inttx_buffer[1] == CDC_ECM_NOTIFY_CODE_NETWORK_CONNECTION) {
        if (g_cdc_ecm_inttx_buffer[2] == CDC_ECM_NET_CONNECTED) {
            cdc_ecm_class->connect_status = true;
        } else {
            cdc_ecm_class->connect_status = false;
        }
    } else if (g_cdc_ecm_inttx_buffer[1] == CDC_ECM_NOTIFY_CODE_CONNECTION_SPEED_CHANGE) {
        memcpy(cdc_ecm_class->speed, &g_cdc_ecm_inttx_buffer[8], 8);
    }
    return 0;
}

static int usbh_cdc_ecm_connect(struct usbh_hubport *hport, uint8_t intf)
{
    struct usb_endpoint_descriptor *ep_desc;
    int ret;
    uint8_t altsetting = 0;
    char mac_buffer[12];
    uint8_t *p;
    uint8_t cur_iface = 0xff;
    uint8_t mac_str_idx = 0xff;

    struct usbh_cdc_ecm *cdc_ecm_class = &g_cdc_ecm_class;

    memset(cdc_ecm_class, 0, sizeof(struct usbh_cdc_ecm));
    g_cdc_ecm_bulkin_mps = 512U;

    cdc_ecm_class->hport = hport;
    cdc_ecm_class->ctrl_intf = intf;
    cdc_ecm_class->data_intf = intf + 1;

    hport->config.intf[intf].priv = cdc_ecm_class;
    hport->config.intf[intf + 1].priv = NULL;

    p = hport->raw_config_desc;
    while (p[DESC_bLength]) {
        switch (p[DESC_bDescriptorType]) {
            case USB_DESCRIPTOR_TYPE_INTERFACE:
                cur_iface = p[INTF_DESC_bInterfaceNumber];
                break;
            case CDC_CS_INTERFACE:
                if ((cur_iface == cdc_ecm_class->ctrl_intf) && p[DESC_bDescriptorSubType] == CDC_FUNC_DESC_ETHERNET_NETWORKING) {
                    struct cdc_eth_descriptor *desc = (struct cdc_eth_descriptor *)p;
                    mac_str_idx = desc->iMACAddress;
                    cdc_ecm_class->max_segment_size = desc->wMaxSegmentSize;
                    goto get_mac;
                }
                break;
            default:
                break;
        }
        p += p[DESC_bLength];
    }

get_mac:
    if (mac_str_idx != 0xff && mac_str_idx != 0x00 &&
        usbh_cdc_ecm_read_mac_string(hport, mac_str_idx, mac_buffer) == 0) {
        for (int i = 0, j = 0; i < 12; i += 2, j++) {
            char byte_str[3];
            byte_str[0] = mac_buffer[i];
            byte_str[1] = mac_buffer[i + 1];
            byte_str[2] = '\\0';
            cdc_ecm_class->mac[j] = (unsigned char)strtoul(byte_str, NULL, 16);
        }
    } else {
        USB_LOG_WRN("CDC ECM iMACAddress missing/unreadable, using fallback MAC\\r\\n");
        cdc_ecm_class->mac[0] = 0x02;
        cdc_ecm_class->mac[1] = 0x00;
        cdc_ecm_class->mac[2] = 0x00;
        cdc_ecm_class->mac[3] = 0x00;
        cdc_ecm_class->mac[4] = 0x00;
        cdc_ecm_class->mac[5] = 0x01;
    }

    ep_desc = &hport->config.intf[intf].altsetting[0].ep[0].ep_desc;
    usbh_hport_activate_epx(&cdc_ecm_class->intin, hport, ep_desc);

    if (hport->config.intf[intf + 1].altsetting_num > 1) {
        altsetting = hport->config.intf[intf + 1].altsetting_num - 1;
        for (uint8_t i = 0; i < hport->config.intf[intf + 1].altsetting[altsetting].intf_desc.bNumEndpoints; i++) {
            ep_desc = &hport->config.intf[intf + 1].altsetting[altsetting].ep[i].ep_desc;
            if (ep_desc->bEndpointAddress & 0x80) {
                g_cdc_ecm_bulkin_mps = ep_desc->wMaxPacketSize & 0x7ffU;
                usbh_hport_activate_epx(&cdc_ecm_class->bulkin, hport, ep_desc);
            } else {
                usbh_hport_activate_epx(&cdc_ecm_class->bulkout, hport, ep_desc);
            }
        }
        (void)usbh_cdc_ecm_set_interface(cdc_ecm_class->hport, cdc_ecm_class->data_intf, altsetting);
    } else {
        for (uint8_t i = 0; i < hport->config.intf[intf + 1].altsetting[0].intf_desc.bNumEndpoints; i++) {
            ep_desc = &hport->config.intf[intf + 1].altsetting[0].ep[i].ep_desc;
            if (ep_desc->bEndpointAddress & 0x80) {
                g_cdc_ecm_bulkin_mps = ep_desc->wMaxPacketSize & 0x7ffU;
                usbh_hport_activate_epx(&cdc_ecm_class->bulkin, hport, ep_desc);
            } else {
                usbh_hport_activate_epx(&cdc_ecm_class->bulkout, hport, ep_desc);
            }
        }
    }

    ret = usbh_cdc_ecm_set_eth_packet_filter(cdc_ecm_class, CONFIG_USBHOST_CDC_ECM_PKT_FILTER);
    if (ret < 0) {
        return ret;
    }

    snprintf(hport->config.intf[intf].devname, CONFIG_USBHOST_DEV_NAMELEN, "%s", DEV_FORMAT);
    USB_LOG_INFO("Register CDC ECM Class:%s\\r\\n", hport->config.intf[intf].devname);

    if (g_cdc_ecm_rx_exit_sem == NULL) {
        (void)rtos_init_semaphore(&g_cdc_ecm_rx_exit_sem, 1);
    }
    g_cdc_ecm_rx_running = true;
    usbh_cdc_ecm_run(cdc_ecm_class);
    return ret;
}

static int usbh_cdc_ecm_disconnect(struct usbh_hubport *hport, uint8_t intf)
{
    struct usbh_cdc_ecm *cdc_ecm_class = (struct usbh_cdc_ecm *)hport->config.intf[intf].priv;

    g_cdc_ecm_rx_running = false;
    if (cdc_ecm_class) {
        if (cdc_ecm_class->bulkin) {
            usbh_pipe_free(cdc_ecm_class->bulkin);
            cdc_ecm_class->bulkin = NULL;
        }
        if (cdc_ecm_class->bulkout) {
            usbh_pipe_free(cdc_ecm_class->bulkout);
            cdc_ecm_class->bulkout = NULL;
        }
        if (cdc_ecm_class->intin) {
            usbh_pipe_free(cdc_ecm_class->intin);
            cdc_ecm_class->intin = NULL;
        }
        if (g_cdc_ecm_rx_active && g_cdc_ecm_rx_exit_sem != NULL) {
            (void)rtos_get_semaphore(&g_cdc_ecm_rx_exit_sem, 1000U);
        }
        if (g_cdc_ecm_rx_exit_sem != NULL) {
            (void)rtos_deinit_semaphore(&g_cdc_ecm_rx_exit_sem);
            g_cdc_ecm_rx_exit_sem = NULL;
        }
        if (hport->config.intf[intf].devname[0] != '\\0') {
            USB_LOG_INFO("Unregister CDC ECM Class:%s\\r\\n", hport->config.intf[intf].devname);
            usbh_cdc_ecm_stop(cdc_ecm_class);
        }
        memset(cdc_ecm_class, 0, sizeof(struct usbh_cdc_ecm));
    }
    return 0;
}

__WEAK void usbh_cdc_ecm_notify_link(struct netif *netif, bool up)
{
    (void)netif;
    (void)up;
}

void usbh_cdc_ecm_rx_thread(void *argument)
{
    uint32_t g_cdc_ecm_rx_length;
    uint32_t max_rx_len;
    bool rx_drop;
    int ret;
    err_t err;
    struct pbuf *p;
    struct netif *netif = (struct netif *)argument;

    g_cdc_ecm_rx_active = true;

find_class:
    g_cdc_ecm_class.connect_status = false;
    if (!g_cdc_ecm_rx_running || usbh_find_class_instance("/dev/cdc_ether") == NULL) {
        goto delete;
    }

    while (g_cdc_ecm_rx_running && !g_cdc_ecm_class.connect_status) {
        ret = usbh_cdc_ecm_get_connect_status(&g_cdc_ecm_class);
        if (ret < 0) {
            g_cdc_ecm_class.connect_status = true;
            break;
        }
        if (!g_cdc_ecm_class.connect_status) {
            usbh_cdc_ecm_notify_link(netif, false);
            usb_osal_msleep(200);
        }
    }
    if (!g_cdc_ecm_rx_running) {
        goto delete;
    }
    usbh_cdc_ecm_notify_link(netif, true);

    max_rx_len = CONFIG_USBHOST_CDC_ECM_ETH_MAX_SEGSZE;
    if (g_cdc_ecm_class.max_segment_size > 0U &&
        g_cdc_ecm_class.max_segment_size < CONFIG_USBHOST_CDC_ECM_ETH_MAX_SEGSZE) {
        max_rx_len = g_cdc_ecm_class.max_segment_size;
    }

    g_cdc_ecm_rx_length = 0;
    rx_drop = false;
    while (g_cdc_ecm_rx_running) {
        uint32_t rx_offset = g_cdc_ecm_rx_length;
        if (rx_offset + g_cdc_ecm_bulkin_mps > sizeof(g_cdc_ecm_rx_buffer)) {
            rx_offset = 0;
            rx_drop = true;
        }
        usbh_bulk_urb_fill(&g_cdc_ecm_class.bulkin_urb, g_cdc_ecm_class.bulkin,
                           &g_cdc_ecm_rx_buffer[rx_offset],
                           g_cdc_ecm_bulkin_mps, ECM_WAIT_FOREVER, NULL, NULL);
        ret = usbh_submit_urb(&g_cdc_ecm_class.bulkin_urb);
        if (ret < 0) {
            if (!g_cdc_ecm_rx_running) {
                break;
            }
            goto find_class;
        }

        if (!rx_drop) {
            g_cdc_ecm_rx_length += g_cdc_ecm_class.bulkin_urb.actual_length;
            if (g_cdc_ecm_rx_length > max_rx_len) {
                USB_LOG_ERR("CDC ECM rx frame overflow (%lu > %lu)\\r\\n",
                            (unsigned long)g_cdc_ecm_rx_length, (unsigned long)max_rx_len);
                rx_drop = true;
            }
        }

        if (g_cdc_ecm_class.bulkin_urb.actual_length != g_cdc_ecm_bulkin_mps) {
            if (!rx_drop && g_cdc_ecm_rx_length > 0U) {
                p = pbuf_alloc(PBUF_RAW, g_cdc_ecm_rx_length, PBUF_POOL);
                if (p != NULL) {
                    pbuf_take(p, (const void *)g_cdc_ecm_rx_buffer, g_cdc_ecm_rx_length);
                    err = netif->input(p, netif);
                    if (err != ERR_OK) {
                        pbuf_free(p);
                    }
                } else {
                    USB_LOG_ERR("No memory to alloc pbuf for cdc ecm rx\\r\\n");
                }
            }
            g_cdc_ecm_rx_length = 0;
            rx_drop = false;
        }
    }

delete:
    g_cdc_ecm_rx_active = false;
    if (g_cdc_ecm_rx_exit_sem != NULL) {
        (void)rtos_set_semaphore(&g_cdc_ecm_rx_exit_sem);
    }
    usb_osal_thread_delete(NULL);
}

err_t usbh_cdc_ecm_linkoutput(struct netif *netif, struct pbuf *p)
{
    int ret;
    struct pbuf *q;
    uint8_t *buffer = g_cdc_ecm_tx_buffer;
    (void)netif;

    if (g_cdc_ecm_class.connect_status == false) {
        return ERR_BUF;
    }

    for (q = p; q != NULL; q = q->next) {
        memcpy(buffer, q->payload, q->len);
        buffer += q->len;
    }

    usbh_bulk_urb_fill(&g_cdc_ecm_class.bulkout_urb, g_cdc_ecm_class.bulkout,
                       g_cdc_ecm_tx_buffer, p->tot_len, ECM_WAIT_FOREVER, NULL, NULL);
    ret = usbh_submit_urb(&g_cdc_ecm_class.bulkout_urb);
    if (ret < 0) {
        return ERR_BUF;
    }

    return ERR_OK;
}

__WEAK void usbh_cdc_ecm_run(struct usbh_cdc_ecm *cdc_ecm_class)
{
    (void)cdc_ecm_class;
}

__WEAK void usbh_cdc_ecm_stop(struct usbh_cdc_ecm *cdc_ecm_class)
{
    (void)cdc_ecm_class;
}

const struct usbh_class_driver cdc_ecm_class_driver = {
    .driver_name = "cdc_ecm",
    .connect = usbh_cdc_ecm_connect,
    .disconnect = usbh_cdc_ecm_disconnect
};

CLASS_INFO_DEFINE const struct usbh_class_info cdc_ecm_class_info = {
    .match_flags = USB_CLASS_MATCH_INTF_CLASS | USB_CLASS_MATCH_INTF_SUBCLASS | USB_CLASS_MATCH_INTF_PROTOCOL,
    .class = USB_DEVICE_CLASS_CDC,
    .subclass = CDC_ETHERNET_NETWORKING_CONTROL_MODEL,
    .protocol = CDC_COMMON_PROTOCOL_NONE,
    .vid = 0x00,
    .pid = 0x00,
    .class_driver = &cdc_ecm_class_driver
};

void usbh_cdc_ecm_register(void)
{
    usbh_register_class_driver(0 /* USB_HOST_MODE */, (void *)&cdc_ecm_class_info);
}
""", encoding="utf-8")

# 5) ap/components/bk_usb/CherryUSB/driver/usb_driver.c: register cdc_ecm when CONFIG_USBH_CDC_ECM
drv = ws / "ap/components/bk_usb/CherryUSB/driver/usb_driver.c"
dtext = drv.read_text(encoding="utf-8")
if "usbh_cdc_ecm_register" not in dtext:
    needle = "#if CONFIG_USBH_SERIAL_CH340\n\tusbh_class_serial_ch340_register_driver();\n#endif\n"
    add = needle + """#if CONFIG_USBH_CDC_ECM
\textern void usbh_cdc_ecm_register(void);
\tusbh_cdc_ecm_register();
#endif
"""
    assert needle in dtext, f"missing registration anchor in {drv}"
    drv.write_text(dtext.replace(needle, add, 1), encoding="utf-8")

# 6) ap/components/bk_usb/CherryUSB/core/usbh_core.c: enlarge class info table for composite modems
ucore = ws / "ap/components/bk_usb/CherryUSB/core/usbh_core.c"
utext = ucore.read_text(encoding="utf-8")
utext = utext.replace(
    "static uint8_t usbh_class_info_table[64];",
    "static uint8_t usbh_class_info_table[256];",
    1,
)
ucore.write_text(utext, encoding="utf-8")
print("[PATCH v3.1.1] Applied USB CDC-ECM + 4BULK patches for bk7258")
PY_V311_USB
fi
fi

# 6. Inject board & example overlays into temporary SDK projects/app
TARGET_PROJ="$WORKSPACE_DIR/projects/app"
AP_CONFIG_FILE="$TARGET_PROJ/ap/config/${CHIP}_ap/${CONFIG_FILE_NAME}"
inject_file() {
    local src="$1"
    local dst="$2"
    mkdir -p "$(dirname "$dst")"
    cp "$src" "$dst"
    local sha
    sha=$(sha256sum "$dst" | awk '{print $1}')
    echo "[INJECT] $src -> $dst (sha256=$sha)"
}

[ -f "$BOARD_DIR/defconfig" ] && inject_file "$BOARD_DIR/defconfig" "$AP_CONFIG_FILE"
[ -f "$BOARD_DIR/usr_gpio_cfg.h" ] && inject_file "$BOARD_DIR/usr_gpio_cfg.h" "$TARGET_PROJ/ap/config/${CHIP}_ap/usr_gpio_cfg.h"
[ -f "$BOARD_DIR/pins.h" ] && inject_file "$BOARD_DIR/pins.h" "$TARGET_PROJ/ap/board_pins.h"
if [ -f "$BOARD_DIR/cp/defconfig" ]; then
    inject_file "$BOARD_DIR/cp/defconfig" "$TARGET_PROJ/cp/config/${CHIP}/${CONFIG_FILE_NAME}"
fi
if [ -f "$BOARD_DIR/cp/usr_gpio_cfg.h" ]; then
    inject_file "$BOARD_DIR/cp/usr_gpio_cfg.h" "$TARGET_PROJ/cp/config/${CHIP}/usr_gpio_cfg.h"
fi
for csv in "$BOARD_DIR/partitions/"*.csv; do
    [ -f "$csv" ] && inject_file "$csv" "$TARGET_PROJ/partitions/${CHIP}/$(basename "$csv")"
done
for src in "$EXAMPLE_DIR/app/"*.c "$EXAMPLE_DIR/app/"*.h; do
    [ -f "$src" ] && inject_file "$src" "$TARGET_PROJ/ap/$(basename "$src")"
done

mkdir -p "$TARGET_PROJ/ap/components"
PREBUILT_DIR="${BK_PREBUILT_DIR:-$REPO_ROOT/external/bk_prebuilt}"
for comp in bk_port bk_board bk_core_event bk_storage bk_net bk_net_diag bk_button bk_led_effect bk_audio_session bk_audio_mixer bk_video_frame_pool bk_ui_core bk_ai_agent bk_modem_ecm bk_esp_compat esp_qrcode esp_schedule bk_modem_uart bk_carplay; do
    rm -rf "$TARGET_PROJ/ap/components/$comp"
    cp -R "$REPO_ROOT/components/$comp" "$TARGET_PROJ/ap/components/$comp"
    echo "[INJECT COMP] $REPO_ROOT/components/$comp -> $TARGET_PROJ/ap/components/$comp"
    if [ ! -d "$REPO_ROOT/components/$comp/src" ]; then
        rm -rf "$WORKSPACE_DIR/.probe_work/"*"/projects/app/ap/components/$comp/src" \
               "$WORKSPACE_DIR/.probe_work/"*"/projects/app/ap/components/$comp/airplay" \
               "$WORKSPACE_DIR/.probe_work/"*"/projects/app/ap/components/$comp/airplay_compat"
        prebuilt_lib="$PREBUILT_DIR/$CHIP/$comp/lib${comp}.a"
        if [ -f "$prebuilt_lib" ]; then
            mkdir -p "$TARGET_PROJ/ap/components/$comp/prebuilt/$CHIP"
            cp "$prebuilt_lib" "$TARGET_PROJ/ap/components/$comp/prebuilt/$CHIP/lib${comp}.a"
            if [ -f "$PREBUILT_DIR/$CHIP/$comp/abi_manifest.json" ]; then
                cp "$PREBUILT_DIR/$CHIP/$comp/abi_manifest.json" "$TARGET_PROJ/ap/components/$comp/prebuilt/$CHIP/abi_manifest.json"
            fi
            echo "[INJECT PREBUILT] $prebuilt_lib -> $TARGET_PROJ/ap/components/$comp/prebuilt/$CHIP/lib${comp}.a"
        elif [ -f "$REPO_ROOT/prebuilt/manifest.yaml" ] && grep -Eq "^[[:space:]]+${comp}:[[:space:]]*$" "$REPO_ROOT/prebuilt/manifest.yaml"; then
            echo "ERROR: component '$comp' has no src/ and missing prebuilt archive at $prebuilt_lib" >&2
            echo "HINT: run './tools/bk fetch-prebuilt --component $comp' first." >&2
            exit 1
        fi
    fi
done
for pcomp in bk_robot_face; do
    rm -rf "$TARGET_PROJ/ap/components/$pcomp"
    cp -R "$REPO_ROOT/product_components/$pcomp" "$TARGET_PROJ/ap/components/$pcomp"
    echo "[INJECT COMP] $REPO_ROOT/product_components/$pcomp -> $TARGET_PROJ/ap/components/$pcomp"
done
# Do not shadow SDK's own bk_common component; copy framework-only headers into bk_port/include
cp "$REPO_ROOT/components/bk_common/include/"*.h "$TARGET_PROJ/ap/components/bk_port/include/"

# Keep SDK bk_common intact while exposing the framework porting headers. The SDK
# bk_rtos target also needs the POSIX include tree and implementations on v4.0.1.11.
if [ "$CHIP" = "bk7259" ] && [ "$UPDATE_ONLY" -eq 0 ]; then
    for side in ap cp; do
        python3 - "$WORKSPACE_DIR/$side/components/bk_rtos/CMakeLists.txt" "$side" <<'PY_INNER'
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
side = sys.argv[2]
text = path.read_text(encoding="utf-8")
needle = "set(priv_incs)"
extra = f'''set(priv_incs
    $ENV{{ARMINO_PATH}}/middleware/driver/include
    $ENV{{ARMINO_PATH}}/middleware/driver/include/bk_private
    $ENV{{ARMINO_PATH}}/components/bk_common/include
    $ENV{{ARMINO_PATH}}/components/bk_cli/include
    $ENV{{ARMINO_PATH}}/components/bk_rtos/freertos/posix/include
    $ENV{{ARMINO_PATH}}/components/bk_rtos/freertos/posix/include/private
    $ENV{{ARMINO_PATH}}/components/bk_rtos/freertos/posix/freertos_impl/include
    $ENV{{ARMINO_PATH}}/components/bk_rtos/freertos/posix/freertos_impl/include/portable
    $ENV{{ARMINO_PATH}}/middleware/driver/spinlock
    $ENV{{ARMINO_PATH}}/middleware/arch/cortex-m
    $ENV{{ARMINO_PATH}}/middleware/arch/cortex-m/include
)'''
if needle in text:
    text = text.replace(needle, extra, 1)
else:
    incs = extra.replace("set(priv_incs", "set(incs", 1)
    incs = incs.replace("set(incs\n", "set(incs\n    include\n", 1)
    import re
    text, count = re.subn(r"set\(incs\s+include\s+\)", incs.rstrip(), text, count=1)
    if count != 1:
        raise SystemExit(f"missing incs declaration in {path}")
posix_srcs = """
list(APPEND srcs
    freertos/posix/freertos_impl/source/FreeRTOS_POSIX_pthread_mutex.c
    freertos/posix/freertos_impl/source/FreeRTOS_POSIX_pthread_cond.c
    freertos/posix/freertos_impl/source/FreeRTOS_POSIX_clock.c
    freertos/posix/freertos_impl/source/FreeRTOS_POSIX_utils.c
)
"""
if side == "ap" and "FreeRTOS_POSIX_pthread_mutex.c" not in text:
    marker = "\narmino_component_register("
    if marker not in text:
        raise SystemExit(f"missing component register marker in {path}")
    text = text.replace(marker, posix_srcs + marker, 1)
path.write_text(text, encoding="utf-8")
PY_INNER
    done
fi

if [ -f "$EXAMPLE_DIR/app/CMakeLists.txt" ]; then
    inject_file "$EXAMPLE_DIR/app/CMakeLists.txt" "$TARGET_PROJ/ap/CMakeLists.txt"
else
    cat > "$TARGET_PROJ/ap/CMakeLists.txt" <<'EOF'
set(incs .)
set(srcs ap_main.c cli.c net_check.c speed_test.c)

set(priv_req bk_network_provisioning bk_modem_ecm bk_usb lwip_intf_v2_1 bk_cli)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")
EOF
fi

# 7. Verify critical Kconfig flags exist in injected AP defconfig
if ! grep -q '^CONFIG_FREERTOS_POSIX=y$' "$AP_CONFIG_FILE"; then
    printf '\nCONFIG_FREERTOS_POSIX=y\n' >> "$AP_CONFIG_FILE"
fi
if [ -f "$EXAMPLE_DIR/app/defconfig.fragment" ]; then
    python3 - "$EXAMPLE_DIR/app/defconfig.fragment" "$AP_CONFIG_FILE" <<'PY_FRAG'
import pathlib, re, sys
frag = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8").splitlines()
cfg_path = pathlib.Path(sys.argv[2])
text = cfg_path.read_text(encoding="utf-8")
for raw in frag:
    line = raw.strip()
    if not line or line.startswith("#"):
        continue
    key = line.split("=", 1)[0]
    pat = re.compile(rf"^{re.escape(key)}=.*$", re.M)
    if pat.search(text):
        text = pat.sub(line, text)
    else:
        if not text.endswith("\n"):
            text += "\n"
        text += line + "\n"
cfg_path.write_text(text, encoding="utf-8")
PY_FRAG
fi
if [ "$EXAMPLE" = "usb_4g_ecm" ]; then
    if [ "$CHIP" = "bk7258" ]; then
        python3 - "$AP_CONFIG_FILE" <<'PY_CFG'
import pathlib, re, sys
p = pathlib.Path(sys.argv[1])
t = p.read_text(encoding="utf-8")
for k in ("CONFIG_USB_CDC", "CONFIG_USB_CDC_MODEM", "CONFIG_BK_MODEM", "CONFIG_USBH_SERIAL_CH340", "CONFIG_USB_DMA_ENABLE"):
    t = re.sub(rf"^{k}=y$", f"# {k} is not set", t, flags=re.M)
p.write_text(t, encoding="utf-8")
PY_CFG
    fi
    required_cfgs="CONFIG_USBH_CDC_ECM=y CONFIG_USB_HOST_FIFO_LAYOUT_4BULK=y CONFIG_BK_OF_MODEM_ECM_ENABLE=y"
    if [ "$CHIP" = "bk7259" ] && [ "$UPDATE_ONLY" -eq 0 ]; then
        required_cfgs="$required_cfgs CONFIG_USB_VBAT_CONTROL_GPIO_ID=0x20"
    fi
    for cfg in $required_cfgs; do
        if ! grep -q "^${cfg}$" "$AP_CONFIG_FILE"; then
            echo "ERROR: missing required Kconfig '$cfg' in injected AP defconfig" >&2
            exit 4
        fi
    done
fi
if [ "$EXAMPLE" = "carplay" ]; then
    required_cfgs="CONFIG_BK_OF_CARPLAY_ENABLE=y CONFIG_USBH_APPLE_CARPLAY=y"
    for cfg in $required_cfgs; do
        if ! grep -q "^${cfg}$" "$AP_CONFIG_FILE"; then
            echo "ERROR: missing required Kconfig '$cfg' in injected AP defconfig" >&2
            exit 4
        fi
    done
fi

echo "Prepared patched SDK workspace: $WORKSPACE_DIR"
