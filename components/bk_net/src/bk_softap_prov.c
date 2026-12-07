/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_softap_prov.h"
#include "bk_port_os.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(BK_OF_BUILDING_TARGET_BK7259)
#include <components/log.h>
#include <components/netif.h>
#include <lwip/sockets.h>
#include <modules/wifi.h>
#include <os/os.h>
#include <unistd.h>
#endif

#define TAG "softap_prov"

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static void url_decode(const char *src, size_t src_len, char *dst, size_t dst_cap)
{
    if (dst_cap == 0U) {
        return;
    }
    size_t di = 0U;
    for (size_t i = 0U; i < src_len && di + 1U < dst_cap; i++) {
        char c = src[i];
        if (c == '+') {
            dst[di++] = ' ';
        } else if (c == '%' && i + 2U < src_len) {
            int hi = hex_val(src[i + 1U]);
            int lo = hex_val(src[i + 2U]);
            if (hi >= 0 && lo >= 0) {
                dst[di++] = (char)((hi << 4) | lo);
                i += 2U;
            } else {
                dst[di++] = c;
            }
        } else {
            dst[di++] = c;
        }
    }
    dst[di] = '\0';
}

bk_err_t bk_softap_prov_parse_form(const char *body,
                                   size_t len,
                                   char *out_ssid,
                                   size_t ssid_cap,
                                   char *out_psk,
                                   size_t psk_cap)
{
    if (body == NULL || out_ssid == NULL || ssid_cap == 0U || out_psk == NULL || psk_cap == 0U) {
        return BK_ERR_INVALID_ARG;
    }
    out_ssid[0] = '\0';
    out_psk[0] = '\0';

    size_t pos = 0U;
    while (pos < len) {
        const char *amp = (const char *)memchr(body + pos, '&', len - pos);
        size_t pair_len = amp ? (size_t)(amp - (body + pos)) : (len - pos);
        const char *eq = (const char *)memchr(body + pos, '=', pair_len);
        if (eq != NULL) {
            size_t klen = (size_t)(eq - (body + pos));
            const char *val = eq + 1;
            size_t vlen = pair_len - klen - 1U;
            if (klen == 4U && memcmp(body + pos, "ssid", 4U) == 0) {
                url_decode(val, vlen, out_ssid, ssid_cap);
            } else if ((klen == 3U && memcmp(body + pos, "psk", 3U) == 0) ||
                       (klen == 8U && memcmp(body + pos, "password", 8U) == 0)) {
                url_decode(val, vlen, out_psk, psk_cap);
            }
        }
        pos += pair_len + (amp ? 1U : 0U);
    }

    return (out_ssid[0] != '\0') ? BK_OK : BK_ERR_INVALID_ARG;
}

#if defined(BK_OF_BUILDING_TARGET_BK7259)

static volatile bool s_running = false;
static volatile bool s_stop_req = false;
static int s_listen_fd = -1;
static bk_softap_prov_config_t s_cfg;
static char s_ap_ip[20] = "192.168.4.1";

static const char k_portal_html[] =
    "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no'>"
    "<title>小智 AI 配网</title>"
    "<style>"
    "*{box-sizing:border-box}"
    "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,'PingFang SC','Microsoft YaHei',sans-serif;"
    "background:#f0f2f5;color:#1f2937;margin:0;padding:16px}"
    ".card{max-width:420px;margin:12px auto;background:#fff;border-radius:16px;padding:22px 20px;"
    "box-shadow:0 6px 24px rgba(15,23,42,.08)}"
    ".hdr{text-align:center;margin-bottom:18px}"
    ".hdr h1{font-size:20px;margin:0 0 4px;color:#0f172a}"
    ".hdr p{font-size:13px;color:#64748b;margin:0}"
    "label{display:block;font-size:13px;font-weight:600;color:#334155;margin:12px 0 6px}"
    ".inp-wrap{position:relative}"
    "input{width:100%;padding:11px 12px;border:1px solid #cbd5e1;border-radius:10px;font-size:15px;outline:none}"
    "input:focus{border-color:#2563eb;box-shadow:0 0 0 3px rgba(37,99,235,.15)}"
    ".eye{position:absolute;right:10px;top:50%;transform:translateY(-50%);background:none;border:0;"
    "color:#64748b;font-size:13px;padding:4px 6px;cursor:pointer;width:auto;margin:0}"
    ".btn{width:100%;padding:12px;margin-top:16px;border:0;border-radius:10px;font-size:16px;font-weight:600;cursor:pointer}"
    ".btn-pri{background:#2563eb;color:#fff}"
    ".btn-pri:disabled{background:#93c5fd}"
    ".btn-sec{background:#f1f5f9;color:#334155;font-size:14px;padding:9px 12px;margin-top:0;width:auto}"
    ".ap-hdr{display:flex;justify-content:space-between;align-items:center;margin-top:20px;margin-bottom:8px}"
    ".ap-hdr span{font-size:13px;font-weight:600;color:#475569}"
    ".list{border:1px solid #e2e8f0;border-radius:10px;max-height:220px;overflow-y:auto;background:#fafafa}"
    ".ap{display:flex;justify-content:space-between;align-items:center;padding:11px 12px;"
    "border-bottom:1px solid #e2e8f0;cursor:pointer;font-size:14px}"
    ".ap:last-child{border-bottom:0}.ap:active{background:#eff6ff}"
    ".ap-meta{font-size:12px;color:#64748b;white-space:nowrap;margin-left:8px}"
    ".msg{margin-top:10px;font-size:13px;text-align:center;color:#2563eb;min-height:18px}"
    "</style></head><body><div class='card'>"
    "<div class='hdr'><h1>小智 AI 设备配网</h1><p>请选择或输入 Wi-Fi 名称与密码</p></div>"
    "<form id='f' method='POST' action='/configure'>"
    "<label>Wi-Fi 名称 (SSID)</label>"
    "<input name='ssid' id='ssid' required placeholder='点击下方列表选择或手动输入'>"
    "<label>Wi-Fi 密码</label>"
    "<div class='inp-wrap'><input name='password' id='psk' type='password' placeholder='无密码可留空'>"
    "<button type='button' class='eye' onclick='toggleEye()'>显示</button></div>"
    "<button id='sub' class='btn btn-pri' type='submit'>连接 Wi-Fi</button>"
    "</form><div id='msg' class='msg'></div>"
    "<div class='ap-hdr'><span>附近 Wi-Fi</span>"
    "<button type='button' class='btn btn-sec' onclick='scan()'>重新扫描</button></div>"
    "<div id='list' class='list'><div class='ap' style='color:#64748b'>正在扫描附近 Wi-Fi...</div></div>"
    "</div><script>"
    "function toggleEye(){var p=document.getElementById('psk');p.type=p.type==='password'?'text':'password';}"
    "function sig(r){return r>=-55?'强':(r>=-75?'中':'弱');}"
    "function esc(s){return s.replace(/[&<>\"']/g,function(c){return{'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c];});}"
    "function pick(s){document.getElementById('ssid').value=s;document.getElementById('psk').focus();}"
    "function scan(){var l=document.getElementById('list');l.innerHTML='<div class=\"ap\" style=\"color:#64748b\">正在扫描...</div>';"
    "fetch('/scan').then(function(r){return r.json();}).then(function(a){"
    "if(!a||!a.length){l.innerHTML='<div class=\"ap\" style=\"color:#64748b\">未发现 Wi-Fi，请手动输入</div>';return;}"
    "var h='';a.forEach(function(it){var s=typeof it==='string'?it:it.ssid;"
    "var r=(it&&it.rssi!==undefined)?sig(it.rssi)+' ('+it.rssi+'dBm)':'';"
    "var lk=(it&&it.auth)?'🔒 ':'';h+='<div class=\"ap\" data-s=\"'+esc(s)+'\"><span>'+lk+esc(s)+'</span><span class=\"ap-meta\">'+r+'</span></div>';});"
    "l.innerHTML=h;Array.prototype.forEach.call(l.querySelectorAll('.ap'),function(el){"
    "el.onclick=function(){pick(el.getAttribute('data-s'));};});"
    "}).catch(function(){l.innerHTML='<div class=\"ap\" style=\"color:#dc2626\">扫描失败，请重试</div>';});}"
    "document.getElementById('f').onsubmit=function(){document.getElementById('sub').disabled=true;"
    "document.getElementById('msg').textContent='正在保存并连接 Wi-Fi...';};"
    "window.onload=scan;"
    "</script></body></html>";

static void send_http_resp(int fd, const char *status, const char *ctype, const char *body)
{
    char hdr[256];
    size_t blen = (body != NULL) ? strlen(body) : 0U;
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
                        status, ctype, (unsigned)blen);
    if (hlen > 0) {
        (void)send(fd, hdr, (size_t)hlen, 0);
    }
    if (blen > 0U) {
        (void)send(fd, body, blen, 0);
    }
}

static void handle_scan_route(int fd)
{
    wifi_scan_result_t sr;
    memset(&sr, 0, sizeof(sr));
    (void)bk_wifi_scan_start(NULL);
    rtos_delay_milliseconds(1500);
    (void)bk_wifi_scan_get_result(&sr);

    char json[1536];
    size_t pos = 0U;
    json[pos++] = '[';
    int count = 0;
    for (int i = 0; i < sr.ap_num && count < 15 && pos + 80 < sizeof(json); i++) {
        if (sr.aps[i].ssid[0] == '\0') {
            continue;
        }
        if (count > 0) {
            json[pos++] = ',';
        }
        char esc_ssid[68];
        size_t ei = 0U;
        for (size_t si = 0U; sr.aps[i].ssid[si] != '\0' && ei + 2U < sizeof(esc_ssid); si++) {
            char ch = sr.aps[i].ssid[si];
            if (ch == '"' || ch == '\\') {
                esc_ssid[ei++] = '\\';
            }
            esc_ssid[ei++] = ch;
        }
        esc_ssid[ei] = '\0';
        int auth = (sr.aps[i].security != 0) ? 1 : 0;
        pos += (size_t)snprintf(json + pos, sizeof(json) - pos,
                                "{\"ssid\":\"%s\",\"rssi\":%d,\"auth\":%d}",
                                esc_ssid, sr.aps[i].rssi, auth);
        count++;
    }
    json[pos++] = ']';
    json[pos] = '\0';
    bk_wifi_scan_free_result(&sr);
    send_http_resp(fd, "200 OK", "application/json", json);
}

static void softap_http_task(void *arg)
{
    (void)arg;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(80);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    s_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (s_listen_fd < 0) {
        BK_LOGE(TAG, "socket() failed\r\n");
        s_running = false;
        rtos_delete_thread(NULL);
        return;
    }

    int opt = 1;
    (void)setsockopt(s_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    if (bind(s_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(s_listen_fd, 4) != 0) {
        BK_LOGE(TAG, "bind/listen failed\r\n");
        close(s_listen_fd);
        s_listen_fd = -1;
        s_running = false;
        rtos_delete_thread(NULL);
        return;
    }

    char req[1536];
    while (!s_stop_req) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s_listen_fd, &rfds);
        struct timeval tv = {.tv_sec = 0, .tv_usec = 200000};
        int sel = select(s_listen_fd + 1, &rfds, NULL, NULL, &tv);
        if (sel <= 0 || !FD_ISSET(s_listen_fd, &rfds)) {
            continue;
        }

        int cfd = accept(s_listen_fd, NULL, NULL);
        if (cfd < 0) {
            continue;
        }
        struct timeval ctv = {.tv_sec = 2, .tv_usec = 0};
        (void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &ctv, sizeof(ctv));
        (void)setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &ctv, sizeof(ctv));

        int n = recv(cfd, req, sizeof(req) - 1U, 0);
        if (n > 0) {
            req[n] = '\0';
            if (strncmp(req, "GET / ", 6) == 0 || strncmp(req, "GET /index.html", 15) == 0) {
                send_http_resp(cfd, "200 OK", "text/html; charset=utf-8", k_portal_html);
            } else if (strncmp(req, "GET /scan", 9) == 0) {
                handle_scan_route(cfd);
            } else if (strncmp(req, "POST /configure", 15) == 0) {
                const char *body = strstr(req, "\r\n\r\n");
                char ssid[33] = {0};
                char psk[65] = {0};
                if (body != NULL &&
                    bk_softap_prov_parse_form(body + 4, (size_t)(n - (int)(body + 4 - req)),
                                              ssid, sizeof(ssid), psk, sizeof(psk)) == BK_OK) {
                    send_http_resp(cfd, "200 OK", "text/html; charset=utf-8",
                                   "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
                                   "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                                   "<title>配网成功</title><style>body{font-family:sans-serif;background:#f0f2f5;"
                                   "display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0}"
                                   ".box{background:#fff;padding:28px 24px;border-radius:16px;text-align:center;"
                                   "box-shadow:0 6px 24px rgba(15,23,42,.08);max-width:340px}"
                                   "h2{color:#16a34a;margin:0 0 8px}p{color:#475569;font-size:14px;margin:0}</style>"
                                   "</head><body><div class='box'><h2>配网信息已保存</h2>"
                                   "<p>小智设备正在连接 Wi-Fi，请关闭此页面并在设备屏幕查看连接状态。</p>"
                                   "</div></body></html>");
                    close(cfd);
                    if (s_cfg.net != NULL) {
                        (void)bk_net_complete_provisioning(s_cfg.net, ssid, psk);
                    }
                    s_stop_req = true;
                    if (s_cfg.on_configured != NULL) {
                        s_cfg.on_configured(ssid, psk, s_cfg.user_ctx);
                    }
                    break;
                } else {
                    send_http_resp(cfd, "400 Bad Request", "text/plain", "Invalid SSID");
                }
            } else {
                char redir[128];
                int rlen = snprintf(redir, sizeof(redir),
                                    "HTTP/1.1 302 Found\r\nLocation: http://%s/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                                    s_ap_ip);
                if (rlen > 0) {
                    (void)send(cfd, redir, (size_t)rlen, 0);
                }
            }
        }
        close(cfd);
    }

    if (s_listen_fd >= 0) {
        close(s_listen_fd);
        s_listen_fd = -1;
    }
    (void)bk_wifi_ap_stop();
    s_running = false;
    rtos_delete_thread(NULL);
}

bk_err_t bk_softap_prov_start(const bk_softap_prov_config_t *cfg,
                              char *out_ap_ssid,
                              size_t out_ap_ssid_cap,
                              char *out_ap_ip,
                              size_t out_ap_ip_cap)
{
    if (s_running) {
        return BK_OK;
    }
    if (cfg != NULL) {
        s_cfg = *cfg;
    } else {
        memset(&s_cfg, 0, sizeof(s_cfg));
    }

    uint8_t mac[6] = {0};
    (void)bk_wifi_ap_get_mac(mac);
    const char *prefix = (s_cfg.ap_ssid_prefix && s_cfg.ap_ssid_prefix[0]) ? s_cfg.ap_ssid_prefix : "Xiaozhi";
    char ap_ssid[33];
    snprintf(ap_ssid, sizeof(ap_ssid), "%s-%02X%02X", prefix, mac[4], mac[5]);

    netif_ip4_config_t ip4 = {0};
    snprintf(ip4.ip, sizeof(ip4.ip), "192.168.4.1");
    snprintf(ip4.mask, sizeof(ip4.mask), "255.255.255.0");
    snprintf(ip4.gateway, sizeof(ip4.gateway), "192.168.4.1");
    snprintf(ip4.dns, sizeof(ip4.dns), "192.168.4.1");
    (void)bk_netif_set_ip4_config(NETIF_IF_AP, &ip4);

    wifi_ap_config_t ap_cfg = WIFI_DEFAULT_AP_CONFIG();
    snprintf(ap_cfg.ssid, sizeof(ap_cfg.ssid), "%s", ap_ssid);
    ap_cfg.password[0] = '\0';
    ap_cfg.security = WIFI_SECURITY_NONE;
    ap_cfg.max_con = 2;

    bk_err_t err = bk_wifi_ap_set_config(&ap_cfg);
    if (err != BK_OK) {
        return err;
    }
    err = bk_wifi_ap_start();
    if (err != BK_OK) {
        return err;
    }

    netif_ip4_config_t active_ip4 = {0};
    if (bk_netif_get_ip4_config(NETIF_IF_AP, &active_ip4) == BK_OK && active_ip4.ip[0] != '\0') {
        snprintf(s_ap_ip, sizeof(s_ap_ip), "%s", active_ip4.ip);
    } else {
        snprintf(s_ap_ip, sizeof(s_ap_ip), "192.168.4.1");
    }

    if (out_ap_ssid != NULL && out_ap_ssid_cap > 0U) {
        snprintf(out_ap_ssid, out_ap_ssid_cap, "%s", ap_ssid);
    }
    if (out_ap_ip != NULL && out_ap_ip_cap > 0U) {
        snprintf(out_ap_ip, out_ap_ip_cap, "%s", s_ap_ip);
    }

    s_stop_req = false;
    s_running = true;
    if (rtos_create_thread(NULL, BEKEN_DEFAULT_WORKER_PRIORITY, "softap_http",
                           (beken_thread_function_t)softap_http_task, 6144, NULL) != BK_OK) {
        s_running = false;
        (void)bk_wifi_ap_stop();
        return BK_FAIL;
    }

    BK_LOGI(TAG, "SoftAP started: ssid=%s ip=%s\r\n", ap_ssid, s_ap_ip);
    return BK_OK;
}

void bk_softap_prov_stop(void)
{
    s_stop_req = true;
}

bool bk_softap_prov_is_running(void)
{
    return s_running;
}

#else

bk_err_t bk_softap_prov_start(const bk_softap_prov_config_t *cfg,
                              char *out_ap_ssid,
                              size_t out_ap_ssid_cap,
                              char *out_ap_ip,
                              size_t out_ap_ip_cap)
{
    (void)cfg;
    if (out_ap_ssid != NULL && out_ap_ssid_cap > 0U) {
        snprintf(out_ap_ssid, out_ap_ssid_cap, "Xiaozhi-0000");
    }
    if (out_ap_ip != NULL && out_ap_ip_cap > 0U) {
        snprintf(out_ap_ip, out_ap_ip_cap, "192.168.4.1");
    }
    return BK_OK;
}

void bk_softap_prov_stop(void)
{
}

bool bk_softap_prov_is_running(void)
{
    return false;
}

#endif
