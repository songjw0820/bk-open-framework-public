/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <stdio.h>
#include <components/log.h>
#include <bk_private/bk_cli.h>
#include "bk_modem_ecm.h"

#define TAG "modem_cli"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define AT_CLI_TIMEOUT_MS 3000U

static const char *const s_probe_cmds[] = {
    "AT",
    "ATI",
    "AT+CPIN?",
    "AT+CSQ",
    "AT+CEREG?",
    "AT+CGATT?",
    "AT+CGPADDR=1",
};

static void at_cli_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    static char resp[MODEM_AT_RESP_MAX];

    if (argc < 2) {
        LOGI("usage: modem_at probe | modem_at <command>\r\n");
        LOGI("link: %s\r\n", modem_at_is_online() ? "online" : "offline");
        return;
    }

    if (argc == 2 && strcmp(argv[1], "probe") == 0) {
        for (size_t i = 0; i < sizeof(s_probe_cmds) / sizeof(s_probe_cmds[0]); i++) {
            int ret = modem_at_request(s_probe_cmds[i], resp, sizeof(resp), AT_CLI_TIMEOUT_MS);
            LOGI("%s -> ret=%d\r\n%s\r\n", s_probe_cmds[i], ret, resp);
        }
        return;
    }

    char cmd[MODEM_AT_LINE_MAX + 1];
    size_t pos = 0U;
    for (int i = 1; i < argc; i++) {
        size_t n = strlen(argv[i]);
        if (pos + n + (i > 1 ? 1U : 0U) >= sizeof(cmd)) {
            LOGI("command too long\r\n");
            return;
        }
        if (i > 1) {
            cmd[pos++] = ' ';
        }
        memcpy(&cmd[pos], argv[i], n);
        pos += n;
    }
    cmd[pos] = '\0';

    int ret = modem_at_request(cmd, resp, sizeof(resp), AT_CLI_TIMEOUT_MS);
    LOGI("%s -> ret=%d\r\n%s\r\n", cmd, ret, resp);
}

static const struct cli_command s_usb4g_cmds[] = {
    {"modem_at", "modem_at probe | modem_at <cmd>", at_cli_cmd},
};

void usb4g_cli_init(void)
{
    cli_register_commands(s_usb4g_cmds, sizeof(s_usb4g_cmds) / sizeof(s_usb4g_cmds[0]));
}
