/* SPDX-License-Identifier: Apache-2.0 */
#include "face_wifi_stream.h"

#include <components/avdk_utils/avdk_error.h>
#include <components/bk_encode/bk_jpeg_encode_ctlr.h>
#include <components/bk_frame_buffer.h>
#include <components/event.h>
#include <components/log.h>
#include <components/netif.h>
#include <modules/wifi.h>
#include <modules/wifi_types.h>
#include <os/mem.h>
#include <os/os.h>
#include <os/str.h>
#include <cache.h>
#include "lwip/sockets.h"

#include <stdio.h>
#include <string.h>

#define TAG "face_wifi"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

/*
 * Native 1280x720 NV12 from ISP MP -> Hardware VCENC JPEG -> HTTP MJPEG.
 * Zero CPU color conversion; both 1280 and 720 are multiples of 16.
 */
#define STREAM_W            1280U
#define STREAM_H            720U
#define NV12_BUF_BYTES      (STREAM_W * STREAM_H * 3U / 2U)
#define JPEG_HDR_RESERVE    128U /* 64B-aligned headroom for coalesced multipart header */
#define JPEG_OUT_CAP        (192U * 1024U)
#define JPEG_QUALITY        4U /* 0..10 (4 = sharp 720p ~25-55KB for high FPS) */
#define HTTP_PORT           80
#define STREAM_MIN_INTERVAL_MS 0U /* paced naturally by 20fps camera */

typedef struct {
    volatile uint32_t result;
    volatile uint32_t jpeg_size;
} jpeg_enc_cb_ctx_t;

static face_wifi_info_cb_t s_info_cb = NULL;
static bk_jpeg_encode_ctlr_handle_t s_jpeg_ctlr = NULL;
static jpeg_enc_cb_ctx_t s_enc_ctx;
static uint8_t *s_nv12_buf = NULL;
static uint8_t *s_jpeg_buf = NULL;

static beken_mutex_t s_client_lock = NULL;
static beken_semaphore_t s_frame_ready_sem = NULL;
static beken_semaphore_t s_client_ready_sem = NULL;

static volatile int s_stream_fd = -1;
static volatile int s_want_frame = 0;
static volatile uint32_t s_stream_frames = 0U;
static volatile uint32_t s_stream_fps_x10 = 0U;
static volatile uint32_t s_last_jpeg_bytes = 0U;
static volatile bool s_ap_started = false;
static volatile bool s_http_running = false;

static char s_ssid[33] = "BK7259_LOCK";
static char s_password[65] = "12345678";
static char s_ip[20] = "192.168.0.1";

void face_wifi_stream_swap_nv12(uint8_t **io_nv12_buf, uint32_t bytes)
{
    if (!s_want_frame || io_nv12_buf == NULL || *io_nv12_buf == NULL ||
        bytes < NV12_BUF_BYTES || s_nv12_buf == NULL) {
        return;
    }
    uint8_t *prev = s_nv12_buf;
    s_nv12_buf = *io_nv12_buf;
    *io_nv12_buf = prev;
    s_want_frame = 0;
    (void)rtos_set_semaphore(&s_frame_ready_sem);
}

bool face_wifi_stream_has_viewer(void)
{
    return (s_stream_fd >= 0);
}

static uint32_t on_jpeg_outbuf_complete(bk_jpeg_encode_outbuf_info_t *info)
{
    if (info == NULL) {
        return BK_FAIL;
    }
    jpeg_enc_cb_ctx_t *ctx = (jpeg_enc_cb_ctx_t *)info->args;
    if (ctx != NULL) {
        ctx->result = info->status;
        ctx->jpeg_size = info->length;
    }
    /* Output buffer is our static reusable s_jpeg_buf; do not free here. */
    return BK_OK;
}

static int init_hw_jpeg_encoder(void)
{
    s_nv12_buf = (uint8_t *)bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, NV12_BUF_BYTES + 64U);
    s_jpeg_buf = (uint8_t *)bk_frame_buffer_malloc(
        MEM_SLAB_HEAP_CODED, JPEG_HDR_RESERVE + JPEG_OUT_CAP + 64U);
    if (s_nv12_buf == NULL || s_jpeg_buf == NULL) {
        LOGE("alloc stream buffers failed (nv12=%p jpeg=%p)\r\n", s_nv12_buf, s_jpeg_buf);
        return -1;
    }

    bk_jpeg_encode_frame_config_t cfg;
    os_memset(&cfg, 0, sizeof(cfg));
    cfg.width = STREAM_W;
    cfg.height = STREAM_H;
    cfg.input_format = BK_PIXEL_FORMAT_NV12;
    cfg.input_buf = (uint32_t)(uintptr_t)s_nv12_buf;
    cfg.input_size = NV12_BUF_BYTES;
    cfg.quality = JPEG_QUALITY;
    cfg.outbuf_complete = on_jpeg_outbuf_complete;
    cfg.outbuf_complete_args = &s_enc_ctx;

    if (bk_jpeg_encode_frame_new(&s_jpeg_ctlr, &cfg) != AVDK_ERR_OK ||
        bk_jpeg_encode_init(s_jpeg_ctlr) != AVDK_ERR_OK ||
        bk_jpeg_encode_open(s_jpeg_ctlr) != AVDK_ERR_OK) {
        LOGE("HW JPEG encoder init/open failed\r\n");
        if (s_jpeg_ctlr != NULL) {
            (void)bk_jpeg_encode_delete(s_jpeg_ctlr);
            s_jpeg_ctlr = NULL;
        }
        return -1;
    }

    LOGI("HW JPEG encoder ready (%ux%u NV12 q=%u)\r\n",
         (unsigned)STREAM_W, (unsigned)STREAM_H, (unsigned)JPEG_QUALITY);
    return 0;
}

static int send_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0U;
    while (sent < len) {
        int n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

static void set_socket_timeouts(int fd, int send_ms, int recv_ms)
{
    struct timeval tv;
    if (send_ms > 0) {
        tv.tv_sec = send_ms / 1000;
        tv.tv_usec = (send_ms % 1000) * 1000;
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    if (recv_ms > 0) {
        tv.tv_sec = recv_ms / 1000;
        tv.tv_usec = (recv_ms % 1000) * 1000;
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }
}

static void mjpeg_stream_task(void *arg)
{
    (void)arg;
    static const char k_stream_hdr[] =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
        "Cache-Control: no-store, no-cache, must-revalidate\r\n"
        "Pragma: no-cache\r\n"
        "Connection: close\r\n\r\n";

    while (true) {
        (void)rtos_get_semaphore(&s_client_ready_sem, BEKEN_WAIT_FOREVER);

        rtos_lock_mutex(&s_client_lock);
        int fd = s_stream_fd;
        rtos_unlock_mutex(&s_client_lock);
        if (fd < 0) {
            continue;
        }

        LOGI("MJPEG viewer connected (fd=%d)\r\n", fd);
        set_socket_timeouts(fd, 3000, 1000);
#ifdef TCP_NODELAY
        {
            int nodelay = 1;
            (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        }
#endif

        if (send_all(fd, k_stream_hdr, sizeof(k_stream_hdr) - 1U) != 0) {
            goto close_client;
        }

        uint32_t fps_win_ms = rtos_get_time();
        uint32_t fps_win_cnt = 0U;

        while (true) {
            rtos_lock_mutex(&s_client_lock);
            bool still_current = (s_stream_fd == fd);
            rtos_unlock_mutex(&s_client_lock);
            if (!still_current) {
                break;
            }

            const uint32_t t0 = rtos_get_time();
            /* Drain any stale semaphore token before requesting a fresh frame */
            (void)rtos_get_semaphore(&s_frame_ready_sem, 0);
            s_want_frame = 1;

            if (rtos_get_semaphore(&s_frame_ready_sem, 1000) != kNoErr) {
                s_want_frame = 0;
                continue;
            }

            s_enc_ctx.result = (uint32_t)~0U;
            s_enc_ctx.jpeg_size = 0U;

            uint8_t *jpeg_payload = s_jpeg_buf + JPEG_HDR_RESERVE;

            bk_jpeg_encode_input_t enc_in;
            os_memset(&enc_in, 0, sizeof(enc_in));
            enc_in.pic_buf = (uint32_t)(uintptr_t)s_nv12_buf;
            enc_in.out_buf = (uint32_t)(uintptr_t)jpeg_payload;
            enc_in.out_size = JPEG_OUT_CAP;

            if (bk_jpeg_encode_frame(s_jpeg_ctlr, &enc_in) != AVDK_ERR_OK ||
                s_enc_ctx.result != BK_OK ||
                s_enc_ctx.jpeg_size == 0U ||
                s_enc_ctx.jpeg_size > JPEG_OUT_CAP) {
                LOGW("HW JPEG encode failed (res=%u len=%u)\r\n",
                     (unsigned)s_enc_ctx.result, (unsigned)s_enc_ctx.jpeg_size);
                continue;
            }

            const uint32_t jlen = s_enc_ctx.jpeg_size;
            (void)arch_dcache_invd_range(jpeg_payload, jlen);
            s_last_jpeg_bytes = jlen;

            /* Coalesce multipart header + JPEG + trailing CRLF into one TCP send */
            char part_hdr[128];
            int hlen = snprintf(part_hdr, sizeof(part_hdr),
                                "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
                                (unsigned)jlen);
            if (hlen <= 0 || (uint32_t)hlen > JPEG_HDR_RESERVE) {
                break;
            }
            uint8_t *pkt_start = jpeg_payload - (uint32_t)hlen;
            os_memcpy(pkt_start, part_hdr, (size_t)hlen);
            jpeg_payload[jlen] = '\r';
            jpeg_payload[jlen + 1U] = '\n';
            if (send_all(fd, pkt_start, (size_t)hlen + jlen + 2U) != 0) {
                break;
            }

            s_stream_frames++;
            fps_win_cnt++;
            const uint32_t now = rtos_get_time();
            const uint32_t elapsed = (uint32_t)(now - fps_win_ms);
            if (elapsed >= 2000U) {
                s_stream_fps_x10 = (fps_win_cnt * 10000U) / elapsed;
                fps_win_cnt = 0U;
                fps_win_ms = now;
            }

            const uint32_t frame_ms = (uint32_t)(now - t0);
            if (frame_ms < STREAM_MIN_INTERVAL_MS) {
                rtos_delay_milliseconds(STREAM_MIN_INTERVAL_MS - frame_ms);
            }
        }

close_client:
        s_want_frame = 0;
        s_stream_fps_x10 = 0U;
        rtos_lock_mutex(&s_client_lock);
        if (s_stream_fd == fd) {
            s_stream_fd = -1;
        }
        rtos_unlock_mutex(&s_client_lock);
        closesocket(fd);
        LOGI("MJPEG viewer disconnected (fd=%d)\r\n", fd);
    }
}

static void serve_index_html(int fd)
{
    static const char k_body[] =
        "<!doctype html><html lang='zh-CN'><head>"
        "<meta charset='utf-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        "<title>利尔达 可视门锁图传</title>"
        "<style>"
        "body{margin:0;background:#0f172a;color:#e2e8f0;font-family:-apple-system,sans-serif;text-align:center}"
        "header{padding:14px 12px;font-size:18px;font-weight:600;background:#1e293b}"
        ".wrap{max-width:960px;margin:16px auto;padding:0 12px}"
        "img{width:100%;border-radius:12px;background:#000;box-shadow:0 6px 24px rgba(0,0,0,.45)}"
        ".card{margin-top:12px;padding:12px;border-radius:10px;background:#1e293b;font-size:14px;line-height:1.8}"
        "</style></head><body>"
        "<header>利尔达 可视门锁 · 720p 实时图传</header>"
        "<div class='wrap'>"
        "<img id='v' src='/stream' alt='live video'/>"
        "<div class='card' id='st'>正在获取门锁状态...</div>"
        "</div>"
        "<script>"
        "async function poll(){try{const r=await fetch('/status');const j=await r.json();"
        "document.getElementById('st').innerText="
        "`人脸库: ${j.profiles} 人 | 已开锁: ${j.unlocks} | 陌生人: ${j.denies} | 图传: ${(j.stream_fps_x10/10).toFixed(1)} fps`;"
        "}catch(e){}}poll();setInterval(poll,2000);"
        "</script></body></html>";
    const size_t blen = sizeof(k_body) - 1U;
    char hdr[160];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: text/html; charset=utf-8\r\n"
                        "Content-Length: %u\r\n"
                        "Cache-Control: no-store\r\n"
                        "Connection: close\r\n\r\n",
                        (unsigned)blen);
    if (hlen > 0) {
        (void)send_all(fd, hdr, (size_t)hlen);
        (void)send_all(fd, k_body, blen);
    }
}

static void serve_status_json(int fd)
{
    face_wifi_lock_info_t info;
    os_memset(&info, 0, sizeof(info));
    if (s_info_cb != NULL) {
        s_info_cb(&info);
    }

    char body[256];
    int blen = snprintf(body, sizeof(body),
                        "{\"ssid\":\"%s\",\"ip\":\"%s\",\"profiles\":%u,"
                        "\"unlocks\":%u,\"denies\":%u,\"nn_fps_x10\":%u,"
                        "\"stream_fps_x10\":%u,\"jpeg_bytes\":%u,\"psram_free\":%u}",
                        s_ssid, s_ip,
                        (unsigned)info.profiles,
                        (unsigned)info.unlocks,
                        (unsigned)info.denies,
                        (unsigned)info.nn_fps_x10,
                        (unsigned)s_stream_fps_x10,
                        (unsigned)s_last_jpeg_bytes,
                        (unsigned)info.psram_free_bytes);
    if (blen < 0) {
        return;
    }

    char hdr[160];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: application/json\r\n"
                        "Cache-Control: no-store\r\n"
                        "Content-Length: %d\r\n"
                        "Connection: close\r\n\r\n",
                        blen);
    if (hlen > 0) {
        (void)send_all(fd, hdr, (size_t)hlen);
        (void)send_all(fd, body, (size_t)blen);
    }
}

/*
 * Read the full HTTP request header up to "\r\n\r\n" so no unread RX bytes
 * remain in the LwIP socket buffer (which would otherwise cause LwIP to send
 * TCP RST instead of FIN on closesocket()).
 */
static int read_http_request(int fd, char *req_line, size_t req_line_cap)
{
    char buf[256];
    size_t line_pos = 0U;
    bool line_done = false;
    uint32_t crlf_state = 0U;
    size_t total = 0U;

    while (total < 2048U) {
        int n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        total += (size_t)n;
        for (int i = 0; i < n; i++) {
            char c = buf[i];
            if (!line_done) {
                if (c == '\r' || c == '\n') {
                    line_done = true;
                } else if (line_pos + 1U < req_line_cap) {
                    req_line[line_pos++] = c;
                }
            }
            if ((crlf_state == 0U && c == '\r') ||
                (crlf_state == 1U && c == '\n') ||
                (crlf_state == 2U && c == '\r') ||
                (crlf_state == 3U && c == '\n')) {
                crlf_state++;
                if (crlf_state == 4U) {
                    req_line[line_pos] = '\0';
                    return (int)line_pos;
                }
            } else {
                crlf_state = (c == '\r') ? 1U : 0U;
            }
        }
        /* Switch to short drain timeout after first chunk */
        set_socket_timeouts(fd, 2000, 100);
    }

    req_line[line_pos] = '\0';
    return (line_pos > 0U) ? (int)line_pos : -1;
}

static void graceful_close_http(int fd)
{
    (void)shutdown(fd, SHUT_WR);
    set_socket_timeouts(fd, 500, 80);
    char drain[64];
    while (recv(fd, drain, sizeof(drain), 0) > 0) {
        /* drain until peer FIN or 80ms timeout */
    }
    closesocket(fd);
}

static void http_server_task(void *arg)
{
    (void)arg;
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        LOGE("http socket() failed\r\n");
        rtos_delete_thread(NULL);
        return;
    }

    int opt = 1;
    (void)setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    os_memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(HTTP_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(listen_fd, 4) != 0) {
        LOGE("http bind/listen(%d) failed\r\n", HTTP_PORT);
        closesocket(listen_fd);
        rtos_delete_thread(NULL);
        return;
    }

    s_http_running = true;
    LOGI("HTTP MJPEG server listening on http://%s:%d/\r\n", s_ip, HTTP_PORT);

    while (true) {
        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);
        int cli_fd = accept(listen_fd, (struct sockaddr *)&cli_addr, &cli_len);
        if (cli_fd < 0) {
            rtos_delay_milliseconds(50);
            continue;
        }

        set_socket_timeouts(cli_fd, 2000, 1500);

        char req[128];
        int n = read_http_request(cli_fd, req, sizeof(req));
        if (n <= 0) {
            closesocket(cli_fd);
            continue;
        }

        if (strncmp(req, "GET /stream", 11) == 0) {
            if (s_jpeg_ctlr == NULL) {
                static const char k_503[] =
                    "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 17\r\nConnection: close\r\n\r\nEncoder not ready";
                (void)send_all(cli_fd, k_503, sizeof(k_503) - 1U);
                graceful_close_http(cli_fd);
                continue;
            }
            rtos_lock_mutex(&s_client_lock);
            int old_fd = s_stream_fd;
            s_stream_fd = cli_fd;
            rtos_unlock_mutex(&s_client_lock);
            if (old_fd >= 0) {
                /* Old socket will fail send() and be closed by mjpeg_stream_task */
                (void)shutdown(old_fd, SHUT_RDWR);
            }
            (void)rtos_set_semaphore(&s_client_ready_sem);
        } else if (strncmp(req, "GET /status", 11) == 0) {
            serve_status_json(cli_fd);
            graceful_close_http(cli_fd);
        } else if (strncmp(req, "GET / ", 6) == 0 ||
                   strcmp(req, "GET /") == 0 ||
                   strncmp(req, "GET /index", 10) == 0) {
            serve_index_html(cli_fd);
            graceful_close_http(cli_fd);
        } else {
            static const char k_404[] =
                "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            (void)send_all(cli_fd, k_404, sizeof(k_404) - 1U);
            graceful_close_http(cli_fd);
        }
    }
}

static int wifi_ap_event_cb(void *arg, event_module_t module, int event_id, void *event_data)
{
    (void)arg;
    if (module != EVENT_MOD_WIFI) {
        return BK_OK;
    }

    if (event_id == EVENT_WIFI_AP_CONNECTED) {
        wifi_event_ap_connected_t *info = (wifi_event_ap_connected_t *)event_data;
        if (info != NULL) {
            LOGI("SoftAP STA connected: %02x:%02x:%02x:%02x:%02x:%02x\r\n",
                 info->mac[0], info->mac[1], info->mac[2],
                 info->mac[3], info->mac[4], info->mac[5]);
        }
    } else if (event_id == EVENT_WIFI_AP_DISCONNECTED) {
        wifi_event_ap_disconnected_t *info = (wifi_event_ap_disconnected_t *)event_data;
        if (info != NULL) {
            LOGI("SoftAP STA disconnected: %02x:%02x:%02x:%02x:%02x:%02x\r\n",
                 info->mac[0], info->mac[1], info->mac[2],
                 info->mac[3], info->mac[4], info->mac[5]);
        }
    }
    return BK_OK;
}

int face_wifi_stream_start(const char *ssid, const char *password, face_wifi_info_cb_t info_cb)
{
    s_info_cb = info_cb;
    if (ssid != NULL && ssid[0] != '\0') {
        os_strlcpy(s_ssid, ssid, sizeof(s_ssid));
    }
    if (password != NULL) {
        os_strlcpy(s_password, password, sizeof(s_password));
    }

    if (rtos_init_mutex(&s_client_lock) != kNoErr ||
        rtos_init_semaphore(&s_frame_ready_sem, 1) != kNoErr ||
        rtos_init_semaphore(&s_client_ready_sem, 1) != kNoErr) {
        LOGE("init wifi stream sync primitives failed\r\n");
        return -1;
    }

    if (init_hw_jpeg_encoder() != 0) {
        LOGW("HW JPEG encoder unavailable; HTTP /status will still run\r\n");
    }

    (void)bk_event_register_cb(EVENT_MOD_WIFI, EVENT_WIFI_AP_CONNECTED, wifi_ap_event_cb, NULL);
    (void)bk_event_register_cb(EVENT_MOD_WIFI, EVENT_WIFI_AP_DISCONNECTED, wifi_ap_event_cb, NULL);

    wifi_ap_config_t ap_cfg = WIFI_DEFAULT_AP_CONFIG();
    os_strlcpy(ap_cfg.ssid, s_ssid, sizeof(ap_cfg.ssid));
    os_strlcpy(ap_cfg.password, s_password, sizeof(ap_cfg.password));

    if (bk_wifi_ap_set_config(&ap_cfg) != BK_OK || bk_wifi_ap_start() != BK_OK) {
        LOGE("SoftAP start failed (ssid=%s)\r\n", s_ssid);
        return -1;
    }
    s_ap_started = true;

    netif_ip4_config_t ip4;
    os_memset(&ip4, 0, sizeof(ip4));
    if (bk_netif_get_ip4_config(NETIF_IF_AP, &ip4) == BK_OK && ip4.ip[0] != '\0') {
        os_strlcpy(s_ip, ip4.ip, sizeof(s_ip));
    }

    beken_thread_t stream_th = NULL;
    if (rtos_create_thread(&stream_th, BEKEN_DEFAULT_WORKER_PRIORITY - 1, "face_mjpeg",
                           (beken_thread_function_t)mjpeg_stream_task, 4096, NULL) != BK_OK) {
        LOGE("create face_mjpeg thread failed\r\n");
        return -1;
    }

    beken_thread_t http_th = NULL;
    if (rtos_create_thread(&http_th, BEKEN_DEFAULT_WORKER_PRIORITY, "face_httpd",
                           (beken_thread_function_t)http_server_task, 4096, NULL) != BK_OK) {
        LOGE("create face_httpd thread failed\r\n");
        return -1;
    }

    LOGI("Wi-Fi SoftAP ready: SSID=%s PASS=%s URL=http://%s/\r\n",
         s_ssid, s_password, s_ip);
    return 0;
}

void face_wifi_stream_get_status(face_wifi_stream_status_t *out_status)
{
    if (out_status == NULL) {
        return;
    }
    os_memset(out_status, 0, sizeof(*out_status));
    out_status->ap_started = s_ap_started;
    out_status->encoder_ready = (s_jpeg_ctlr != NULL);
    out_status->http_running = s_http_running;
    out_status->viewer_connected = (s_stream_fd >= 0);
    if (s_ap_started) {
        wlan_ap_stas_t stas;
        os_memset(&stas, 0, sizeof(stas));
        if (bk_wifi_ap_get_sta_list(&stas) == BK_OK && stas.num > 0) {
            out_status->sta_count = (uint32_t)stas.num;
        }
    }
    out_status->stream_frames = s_stream_frames;
    out_status->stream_fps_x10 = s_stream_fps_x10;
    out_status->last_jpeg_bytes = s_last_jpeg_bytes;
    os_strlcpy(out_status->ssid, s_ssid, sizeof(out_status->ssid));
    os_strlcpy(out_status->password, s_password, sizeof(out_status->password));
    os_strlcpy(out_status->ip, s_ip, sizeof(out_status->ip));
}
