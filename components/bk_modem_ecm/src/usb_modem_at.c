/* SPDX-License-Identifier: Apache-2.0 */
#include "modem_at.h"
#include <stddef.h>
#include <string.h>

#if defined(BEKEN_PLATFORM) && !defined(BK_OF_BUILDING_TARGET_BK7259)
#include "usbh_core.h"
#undef USB_DBG_TAG
#define USB_DBG_TAG "usbh_modem_at"
#include "usb_log.h"

/* Sized to match USB 2.0 High-Speed Bulk endpoint max packet size (512 B)
 * so each IN URB drains a full USB packet without babble or extra copies. */
#define MODEM_AT_RX_BUF_SIZE   512U
#define MODEM_AT_INTF_PROTOCOL 0x03U
#define MODEM_AT_EXPECT_INTF   3U

#if defined(CONFIG_SOC_BK7258) || defined(CONFIG_SOC_BK7258_AP)
#define MODEM_AT_V311_USB 1
#define MODEM_AT_WAIT_FOREVER 0xFFFFFFFFU
#include "usb_errno.h"
#ifndef USB_ALIGN_UP
#define USB_ALIGN_UP(size, align) (((size) + ((align) - 1U)) & ~((align) - 1U))
#endif
#ifndef USB_ERR_INVAL
#define USB_ERR_INVAL   EINVAL
#define USB_ERR_NODEV   ENODEV
#define USB_ERR_NOTSUPP ENOTSUP
#define USB_ERR_BUSY    EBUSY
#define USB_ERR_NOMEM   ENOMEM
#endif
#else
#define MODEM_AT_V311_USB 0
#define MODEM_AT_WAIT_FOREVER USB_OSAL_WAITING_FOREVER
#endif

static USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t s_at_rx_buf[USB_ALIGN_UP(MODEM_AT_RX_BUF_SIZE, CONFIG_USB_ALIGN_SIZE)];
static USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t s_at_tx_buf[USB_ALIGN_UP(MODEM_AT_TX_MAX, CONFIG_USB_ALIGN_SIZE)];

struct modem_at_port {
    struct usbh_hubport *hport;
    uint8_t intf;
#if MODEM_AT_V311_USB
    usbh_pipe_t bulkin;
    usbh_pipe_t bulkout;
#else
    struct usb_endpoint_descriptor *bulkin;
    struct usb_endpoint_descriptor *bulkout;
#endif
    struct usbh_urb bulkin_urb;
    struct usbh_urb bulkout_urb;
};

static struct modem_at_port s_at_port;
static volatile uint8_t s_at_rx_state = 0U; /* 0: IDLE, 1: RUNNING, 2: EXITING */
static volatile bool s_at_rx_running = false;
static volatile bool s_at_online = false;
#if MODEM_AT_V311_USB
#include <os/os.h>
static beken_semaphore_t s_at_rx_exit_sem = NULL;
static beken_mutex_t s_at_tx_lock = NULL;
#define AT_TX_LOCK_TAKE()        rtos_lock_mutex(&s_at_tx_lock)
#define AT_TX_LOCK_GIVE()        rtos_unlock_mutex(&s_at_tx_lock)
#define AT_TX_LOCK_INIT()        (rtos_init_mutex(&s_at_tx_lock) == BK_OK)
#define AT_EXIT_SEM_INIT()       (rtos_init_semaphore(&s_at_rx_exit_sem, 1) == BK_OK)
#define AT_EXIT_SEM_GIVE()       rtos_set_semaphore(&s_at_rx_exit_sem)
#define AT_EXIT_SEM_TAKE(to)     rtos_get_semaphore(&s_at_rx_exit_sem, (to))
#define AT_EXIT_SEM_DEINIT()     do { rtos_deinit_semaphore(&s_at_rx_exit_sem); s_at_rx_exit_sem = NULL; } while (0)
#else
static usb_osal_sem_t s_at_rx_exit_sem = NULL;
static usb_osal_mutex_t s_at_tx_lock = NULL;
#define AT_TX_LOCK_TAKE()        usb_osal_mutex_take(s_at_tx_lock)
#define AT_TX_LOCK_GIVE()        usb_osal_mutex_give(s_at_tx_lock)
#define AT_TX_LOCK_INIT()        ((s_at_tx_lock = usb_osal_mutex_create()) != NULL)
#define AT_EXIT_SEM_INIT()       ((s_at_rx_exit_sem = usb_osal_sem_create(0)) != NULL)
#define AT_EXIT_SEM_GIVE()       usb_osal_sem_give(s_at_rx_exit_sem)
#define AT_EXIT_SEM_TAKE(to)     usb_osal_sem_take(s_at_rx_exit_sem, (to))
#define AT_EXIT_SEM_DEINIT()     do { usb_osal_sem_delete(s_at_rx_exit_sem); s_at_rx_exit_sem = NULL; } while (0)
#endif

static int usb_target_write(const uint8_t *data, uint32_t len, uint32_t timeout_ms, void *ctx)
{
    (void)ctx;
    struct modem_at_port *port = &s_at_port;
    int ret;

    if (!data || !len || len > MODEM_AT_TX_MAX || !timeout_ms) {
        return -USB_ERR_INVAL;
    }
    if (!s_at_online || !s_at_tx_lock) {
        return -USB_ERR_NODEV;
    }
    AT_TX_LOCK_TAKE();
    if (!s_at_online || !port->bulkout) {
        AT_TX_LOCK_GIVE();
        return -USB_ERR_NODEV;
    }
    memcpy(s_at_tx_buf, data, len);
#if MODEM_AT_V311_USB
    memset(&port->bulkout_urb, 0, sizeof(port->bulkout_urb));
    usbh_bulk_urb_fill(&port->bulkout_urb, port->bulkout,
                       s_at_tx_buf, len, timeout_ms, NULL, NULL);
#else
    usbh_bulk_urb_fill(&port->bulkout_urb, port->hport, port->bulkout,
                       s_at_tx_buf, len, timeout_ms, NULL, NULL);
#endif
    ret = usbh_submit_urb(&port->bulkout_urb);
    if (ret == 0) {
        ret = (int)port->bulkout_urb.actual_length;
    }
    AT_TX_LOCK_GIVE();
    return ret;
}

static bool usb_target_is_online(void *ctx)
{
    (void)ctx;
    return s_at_online;
}

#if MODEM_AT_V311_USB
static void modem_at_rx_thread(void *arg)
{
    (void)arg;
    struct modem_at_port *port = &s_at_port;
    int ret;

    while (s_at_rx_running) {
        memset(&port->bulkin_urb, 0, sizeof(port->bulkin_urb));
        usbh_bulk_urb_fill(&port->bulkin_urb, port->bulkin,
                           s_at_rx_buf, MODEM_AT_RX_BUF_SIZE,
                           MODEM_AT_WAIT_FOREVER, NULL, NULL);
        ret = usbh_submit_urb(&port->bulkin_urb);
        if (ret < 0) {
            if (s_at_rx_running) {
                usb_osal_msleep(20);
            }
            continue;
        }
        if (port->bulkin_urb.actual_length) {
            modem_at_feed_rx_bytes(s_at_rx_buf, port->bulkin_urb.actual_length);
        }
    }
#else
static void modem_at_rx_thread(CONFIG_USB_OSAL_THREAD_SET_ARGV)
{
    struct modem_at_port *port = &s_at_port;
    int ret;

    while (s_at_rx_running) {
        usbh_bulk_urb_fill(&port->bulkin_urb, port->hport, port->bulkin,
                           s_at_rx_buf, MODEM_AT_RX_BUF_SIZE,
                           USB_OSAL_WAITING_FOREVER, NULL, NULL);
        ret = usbh_submit_urb(&port->bulkin_urb);
        if (ret < 0) {
            if (s_at_rx_running) {
                usbh_kill_urb(&port->bulkin_urb);
                usb_osal_msleep(20);
            }
            continue;
        }
        if (port->bulkin_urb.actual_length) {
            modem_at_feed_rx_bytes(s_at_rx_buf, port->bulkin_urb.actual_length);
        }
    }
#endif

    s_at_rx_state = 2U;
    if (s_at_rx_exit_sem) {
        AT_EXIT_SEM_GIVE();
    }
    usb_osal_thread_delete(NULL);
}

static int modem_at_usb_connect(struct usbh_hubport *hport, uint8_t intf)
{
    struct modem_at_port *port = &s_at_port;
    struct usbh_interface_altsetting *alt;
    int err = 0;

    if (intf != MODEM_AT_EXPECT_INTF) {
        return 0;
    }
    if (s_at_rx_state != 0U) {
        return -USB_ERR_BUSY;
    }
    memset(port, 0, sizeof(*port));
    port->hport = hport;
    port->intf = intf;

    alt = &hport->config.intf[intf].altsetting[0];
    for (uint8_t i = 0; i < alt->intf_desc.bNumEndpoints; i++) {
        struct usb_endpoint_descriptor *ep_desc = &alt->ep[i].ep_desc;
        uint8_t ep_type = ep_desc->bmAttributes & USB_ENDPOINT_TYPE_MASK;
        if (ep_type == USB_ENDPOINT_TYPE_BULK) {
#if MODEM_AT_V311_USB
            if (USB_EP_DIR_IS_IN(ep_desc->bEndpointAddress)) {
                (void)usbh_hport_activate_epx(&port->bulkin, hport, ep_desc);
            } else {
                (void)usbh_hport_activate_epx(&port->bulkout, hport, ep_desc);
            }
#else
            if (USB_EP_DIR_IS_IN(ep_desc->bEndpointAddress)) {
                USBH_EP_INIT(port->bulkin, ep_desc);
            } else {
                USBH_EP_INIT(port->bulkout, ep_desc);
            }
#endif
        }
    }
    if (!port->bulkin || !port->bulkout) {
        err = -USB_ERR_NOTSUPP;
        goto err_cleanup;
    }
    if (!s_at_tx_lock) {
        if (!AT_TX_LOCK_INIT()) {
            err = -USB_ERR_NOMEM;
            goto err_cleanup;
        }
    }
    hport->config.intf[intf].priv = port;
    if (!AT_EXIT_SEM_INIT()) {
        err = -USB_ERR_NOMEM;
        goto err_cleanup;
    }
    s_at_rx_running = true;
    s_at_rx_state = 1U;
    if (usb_osal_thread_create("modem_at_rx", 2048, CONFIG_USBHOST_PSC_PRIO + 1,
                               modem_at_rx_thread, NULL) == NULL) {
        s_at_rx_running = false;
        s_at_rx_state = 0U;
        err = -USB_ERR_NOMEM;
        goto err_cleanup;
    }
    s_at_online = true;
    modem_at_notify_link(true);
    return 0;

err_cleanup:
    if (s_at_rx_exit_sem) {
        AT_EXIT_SEM_DEINIT();
    }
#if MODEM_AT_V311_USB
    if (port->bulkin) {
        usbh_pipe_free(port->bulkin);
        port->bulkin = NULL;
    }
    if (port->bulkout) {
        usbh_pipe_free(port->bulkout);
        port->bulkout = NULL;
    }
#endif
    hport->config.intf[intf].priv = NULL;
    memset(port, 0, sizeof(*port));
    return err;
}

static int modem_at_usb_disconnect(struct usbh_hubport *hport, uint8_t intf)
{
    struct modem_at_port *port = (struct modem_at_port *)hport->config.intf[intf].priv;

    s_at_online = false;
    modem_at_notify_link(false);

    if (port) {
        s_at_rx_running = false;
#if MODEM_AT_V311_USB
        if (port->bulkin) {
            usbh_pipe_free(port->bulkin);
            port->bulkin = NULL;
        }
        if (s_at_tx_lock) {
            AT_TX_LOCK_TAKE();
            if (port->bulkout) {
                usbh_pipe_free(port->bulkout);
                port->bulkout = NULL;
            }
            AT_TX_LOCK_GIVE();
        }
        if (s_at_rx_state != 0U && s_at_rx_exit_sem) {
            AT_EXIT_SEM_TAKE(MODEM_AT_WAIT_FOREVER);
        }
#else
        usbh_kill_urb(&port->bulkin_urb);
        if (s_at_tx_lock) {
            AT_TX_LOCK_TAKE();
            usbh_kill_urb(&port->bulkout_urb);
            port->bulkout = NULL;
            AT_TX_LOCK_GIVE();
        }
        if (s_at_rx_state != 0U && s_at_rx_exit_sem) {
            AT_EXIT_SEM_TAKE(USB_OSAL_WAITING_FOREVER);
        }
#endif
        if (s_at_rx_exit_sem) {
            AT_EXIT_SEM_DEINIT();
        }
        s_at_rx_state = 0U;
        hport->config.intf[intf].priv = NULL;
        memset(port, 0, sizeof(*port));
    }
    return 0;
}

static const struct usbh_class_driver modem_at_class_driver = {
    .driver_name = "modem_at",
    .connect = modem_at_usb_connect,
    .disconnect = modem_at_usb_disconnect,
};

#if MODEM_AT_V311_USB
CLASS_INFO_DEFINE const struct usbh_class_info modem_at_class_info = {
    .match_flags = USB_CLASS_MATCH_VENDOR | USB_CLASS_MATCH_PRODUCT |
                   USB_CLASS_MATCH_INTF_CLASS | USB_CLASS_MATCH_INTF_SUBCLASS |
                   USB_CLASS_MATCH_INTF_PROTOCOL,
    .class = USB_DEVICE_CLASS_VEND_SPECIFIC,
    .subclass = 0x00,
    .protocol = MODEM_AT_INTF_PROTOCOL,
    .vid = 0x3505U,
    .pid = 0x0003U,
    .class_driver = &modem_at_class_driver,
};

void modem_at_usb_register_v311(void)
{
    usbh_register_class_driver(0 /* USB_HOST_MODE */, (void *)&modem_at_class_info);
}
#else
static const uint16_t s_modem_at_id_table[][2] = {
    { 0x3505U, 0x0003U }, /* Lierda 4G ECM */
    { 0x0000U, 0x0000U },
};

CLASS_INFO_DEFINE const struct usbh_class_info modem_at_class_info = {
    .match_flags = USB_CLASS_MATCH_VID_PID | USB_CLASS_MATCH_INTF_CLASS |
                   USB_CLASS_MATCH_INTF_PROTOCOL | USB_CLASS_MATCH_INTF_NUM,
    .bInterfaceClass = USB_DEVICE_CLASS_VEND_SPECIFIC,
    .bInterfaceSubClass = 0x00,
    .bInterfaceProtocol = MODEM_AT_INTF_PROTOCOL,
    .bInterfaceNumber = MODEM_AT_EXPECT_INTF,
    .id_table = s_modem_at_id_table,
    .class_driver = &modem_at_class_driver,
};
#endif
#endif /* BEKEN_PLATFORM && !BK_OF_BUILDING_TARGET_BK7259 */

static modem_at_transport_ops_t s_transport_ops = {
#if defined(BEKEN_PLATFORM) && !defined(BK_OF_BUILDING_TARGET_BK7259)
    .write = usb_target_write,
    .is_online = usb_target_is_online,
    .ctx = NULL,
#else
    .write = NULL,
    .is_online = NULL,
    .ctx = NULL,
#endif
};

void modem_at_set_transport_ops(const modem_at_transport_ops_t *ops)
{
    if (ops != NULL) {
        s_transport_ops = *ops;
    } else {
#if defined(BEKEN_PLATFORM) && !defined(BK_OF_BUILDING_TARGET_BK7259)
        s_transport_ops.write = usb_target_write;
        s_transport_ops.is_online = usb_target_is_online;
        s_transport_ops.ctx = NULL;
#else
        memset(&s_transport_ops, 0, sizeof(s_transport_ops));
#endif
    }
}

int usb_modem_at_write_raw(const uint8_t *data, uint32_t len, uint32_t timeout_ms)
{
    if (s_transport_ops.write == NULL) {
        return -4;
    }
    return s_transport_ops.write(data, len, timeout_ms, s_transport_ops.ctx);
}

bool usb_modem_at_transport_online(void)
{
    if (s_transport_ops.is_online == NULL) {
        return false;
    }
    return s_transport_ops.is_online(s_transport_ops.ctx);
}
