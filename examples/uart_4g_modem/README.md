# 示例：UART 4G 模组联网与测速 (`uart_4g_modem`)

演示基于 `components/bk_modem_uart` 与板级引脚契约（`boards/<board>/pins.h`）的板级无关 UART 4G 模组上电初始化、多波特率 AT 握手、UART NIC 数据通路（`AT+ECNETDEVCTL=3,1,1` + SPIC 握手）挂载 lwIP/DHCP 公网联网与 HTTP 下行测速。

## 适用板卡与硬件要求

- **目标板卡**：`bk7259_robot`（完整公网注网、DHCP 与测速需插入有效 SIM 卡）
- **硬件要求**：板载或外接 UART 4G 模组（支持 `NT26-KCN-B` / `EC800` UART NIC 网卡模式，以及 `ML307` / `Air780` AT 控制面）。`bk7259_robot` 引脚定义见 [`boards/bk7259_robot/pins.h`](../../boards/bk7259_robot/pins.h)：
  - `UART1`：`TX = GPIO_43`、`RX = GPIO_42`
  - 控制引脚：`POWER_ON = GPIO_38`、`MASTER_READY (MRDY) = GPIO_41`、`SLAVE_READY (SRDY) = GPIO_40`

## 功能介绍

1. **多波特率自适应 AT 握手**：按 `5.2M` → `2M` → `115200` bps 顺序自动探测模组波特率并完成 AT 握手与型号识别。
2. **联网与 NAT 自检**：读取 IMEI、SIM 卡 ICCID、信号强度（`+CSQ`）、确认 `AT+ECNETCFG` NAT 模式，并等待 LTE 注网（`+CEREG`）。
3. **UART NIC 数据面 + lwIP 网卡**：注网成功后自动发送 `AT+ECNETDEVCTL=3,1,1` 并执行 12 字节 `SPIC` 握手，经 `bk_uart_nic_netif` 将 `frame_type=0` 以太网帧桥接到 lwIP（默认网卡 + DHCP），同时保持后台 RX 线程使 AT 命令与 IP 流量并行工作。
4. **交互式诊断与测速**：支持 `ping`、HTTP 下行测速（`dltest`）、链路统计与一键提速至 `5.2 Mbps`。

> 底层驱动与多模组状态机详情见 [`components/bk_modem_uart/README_CN.md`](../../components/bk_modem_uart/README_CN.md)。

## Host 仿真测试

`components/bk_modem_uart` 已提供完整的 Host 回调模拟单元测试（含 AT/NIC 混合帧拆包、`AT+ECNETDEVCTL` + `SPIC` 握手、并发后台 RX 线程验证）：

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R test_modem_uart --output-on-failure
```

## 目标板编译与烧录（以 `bk7259_robot` 为例）

```bash
# 首次全量构建（或修改 defconfig.fragment / Kconfig 后）
./dbuild.sh --board bk7259_robot --example uart_4g_modem --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example uart_4g_modem --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与交互 CLI

插卡后连接 `115200` 波特率串口并复位，等待日志打印 `UART 4G IPv4 READY: ip=192.168.10.x ...` 后，可通过以下 `ap_cmd` 命令验证：

| 命令 | 说明 |
| --- | --- |
| `ap_cmd uart4g_status` | 查看模组型号、当前波特率、CSQ、IPv4/网关与 RX/TX 帧统计 |
| `ap_cmd modem_at AT+CSQ` | 数据面运行期间并发查询 4G 信号质量（或任意 AT 指令） |
| `ap_cmd ping 223.5.5.5` | 测试公网连通性与丢包率 |
| `ap_cmd netcheck` | 通过 `bk_net_diag` 探测 DNS + TCP + HTTP 连通性与耗时 |
| `ap_cmd dltest` | 通过 `bk_net_diag` 从 `mirrors.ustc.edu.cn` 连续下载 10 秒并统计吞吐速率（可选：`dltest <host> <path> <sec>`） |
| `ap_cmd uart4g_5m2` | 若当前运行在 `2 Mbps`，写入 `AT+XJCFG=netPortBaudRate,5200000` 并重启模组提速至 `5.2 Mbps` |

## 实测参考数据

测试环境：`bk7259_robot` + 移芯 EC716S（`NT26-KCN-B`，固件 `XJ_EC716S_Modem_AI01_V0101.006`），中国电信 4G LTE（`CSQ 20–23`），`dltest` 目标 `mirrors.ustc.edu.cn/ros/ubuntu/db/references.db`（10 秒 HTTP 下行）：

| 波特率 | 冷启至 IPv4 就绪 | `ping 223.5.5.5` | `netcheck`（`www.qq.com`） | `dltest` 稳态速率 | `dltest` 10s 均值 | 网卡丢包/错包 |
| --- | --- | --- | --- | --- | --- | --- |
| **2.0 Mbps** | ~9.3 s | 16–49 ms（0% 丢包） | — | 1.41–1.42 Mbps | **1.33 Mbps**（1.66 MB） | `drop=0 / err=0` |
| **5.2 Mbps** | ~7.2 s | 20–41 ms（0% 丢包） | `302`（DNS 56 ms / TCP 31 ms） | 3.36–3.49 Mbps | **3.15–3.41 Mbps**（3.95–4.26 MB） | `drop=0 / err=0` |

> 实际速率受 SIM 卡套餐、基站负载、信号强度与测试源带宽影响，以上数据为单次实机基线参考。
