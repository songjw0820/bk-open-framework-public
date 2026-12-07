/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>
#include <bk_private/bk_cli.h>
#include "lwip/sockets.h"

#include "bk_board.h"
#include "bk_of_net.h"

#include <string.h>

#define TAG "ex02_lan"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

extern void net_ipv4stack_init(void);

static void lan_announce_cmd(char *buf, int len, int argc, char **argv)
{
    (void)buf;
    (void)len;
    (void)argc;
    (void)argv;
    char json_msg[128] = {0};
    if (bk_lan_format_announce("bk7259-lan-node", 0x0A000015U, json_msg, sizeof(json_msg)) == BK_OK) {
        LOGI("announce=%s\r\n", json_msg);
    }
}

static const struct cli_command s_lan_cmds[] = {
    {"lan_announce", "print bk_lan_format_announce JSON", lan_announce_cmd},
};

static void ex02_task(void *arg)
{
    (void)arg;
    net_ipv4stack_init();

    if (bk_board_init(BK_BOARD_PROFILE_MINIMAL) != BK_OK ||
        bk_board_require_cap(BK_BOARD_CAP_WIFI_STA, false) != BK_OK) {
        LOGE("board init/cap check failed\r\n");
        goto out;
    }

    char json_msg[128] = {0};
    if (bk_lan_format_announce("bk7259-lan-node", 0x0A000015U, json_msg, sizeof(json_msg)) != BK_OK) {
        LOGE("bk_lan_format_announce failed\r\n");
        goto out;
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        LOGE("lwip UDP socket failed\r\n");
        goto out;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(19001);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        LOGE("lwip UDP bind failed\r\n");
        closesocket(fd);
        goto out;
    }
    closesocket(fd);

    (void)cli_register_commands(s_lan_cmds, sizeof(s_lan_cmds) / sizeof(s_lan_cmds[0]));
    LOGI("PASS: example lan_device (%s)\r\n", json_msg);

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex02_lan",
                           (beken_thread_function_t)ex02_task, 8192, NULL) != BK_OK) {
        LOGE("create ex02_lan task failed\r\n");
        return -1;
    }
    return 0;
}
