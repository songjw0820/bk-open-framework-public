# bk_net_diag — 通用网络连通性与下载测速诊断组件

面向 `bk-open-framework` 的传输无关网络诊断组件（Apache-2.0），基于标准 lwIP / POSIX Socket，可在 **Wi-Fi STA / USB 4G ECM / UART 4G NIC / 以太网** 等任意已配置默认路由的网卡上复用。

## 与 SDK `iperf` 的分工

- **`iperf`**：测试点对点链路极限吞吐（需自行搭建 iperf 服务端）。
- **`bk_net_diag`**：零服务端依赖，一键端到端验收 **DNS 解析 + TCP 建链 + 公网 HTTP 连通性（`netcheck`）与下行真实吞吐（`dltest`）**。

## 启用方式

在示例或板卡 `defconfig.fragment` 中开启（默认关闭，不增加量产固件体积）：

```ini
CONFIG_BK_OF_NET_DIAG_ENABLE=y
```

在应用 `CMakeLists.txt` 的 `PRIV_REQUIRES` 加入 `bk_net_diag`，初始化时注册 CLI：

```c
#include "bk_net_diag.h"

bk_net_diag_cli_init();
```

## 交互 CLI

| 命令 | 说明 |
| --- | --- |
| `ap_cmd netcheck [host] [port] [path]` | 探测 DNS + TCP + HTTP 响应状态与耗时（默认 `www.qq.com:80 /`） |
| `ap_cmd dltest [host] [path] [sec]` | HTTP/1.0 下行吞吐测速（默认 `mirrors.ustc.edu.cn` `/ros/ubuntu/db/references.db` `10s`） |

## 实机测速参考对比

使用同一套 `ap_cmd dltest`（`mirrors.ustc.edu.cn/ros/ubuntu/db/references.db`，10 秒 HTTP 下行）在 BK7259 两款开发板上的实测基线：

| 示例 / 板卡 | 底层链路 | `ping 223.5.5.5` | `dltest` 稳态速率 | `dltest` 10s 均值 |
| --- | --- | --- | --- | --- |
| `uart_4g_modem`（`bk7259_robot`） | UART1 NIC @ 2.0 Mbps | 16–49 ms（0% 丢包） | 1.41–1.42 Mbps | **1.33 Mbps** |
| `uart_4g_modem`（`bk7259_robot`） | UART1 NIC @ 5.2 Mbps | 20–41 ms（0% 丢包） | 3.36–3.49 Mbps | **3.15–3.41 Mbps** |
| `usb_4g_ecm`（`bk7259_qfn128b_evb_v1`） | USB 2.0 HS CDC-ECM | 20–49 ms（0% 丢包） | 9.35–9.86 Mbps | **9.39 Mbps** |

## 宿主机单元测试

组件内置本地 loopback HTTP 服务器端到端单元测试（`tests/test_net_diag.c`）：

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R test_net_diag --output-on-failure
```
