# 示例：USB Host 4G CDC-ECM 网卡与 AT 模组 (`usb_4g_ecm`)

演示在 BK7259 / BK7258 开发板上通过 USB Host 接入 4G 模组（CDC-ECM 网卡 + Vendor AT 接口 `0x03`），并与 `bk_modem_ecm`、`bk_core_event`、`bk_net` 协同工作，支持公网连通性与下载测速。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_qfn128b_evb_v1`（`release/v4.0.1.11`）、`bk7258_ai_kit`（`release/v3.1.1.10`）
- **硬件要求**：支持 CDC-ECM 的 USB 4G 模组（插有效 SIM 卡）、USB-A Host 接口。`bk7259_qfn128b_evb_v1` 上 USB-A VBUS 由 `GPIO_32`（`UVC_ON`）控制，与 UVC Camera 互斥。
- **深度参考文档**：
  - 硬件与供电说明：[`docs/usb-4g-ecm/hardware.md`](../../docs/usb-4g-ecm/hardware.md)
  - 依赖的上游 SDK 补丁：[`docs/usb-4g-ecm/sdk-patches.md`](../../docs/usb-4g-ecm/sdk-patches.md)
  - 实机验证记录：[`docs/usb-4g-ecm/validation.md`](../../docs/usb-4g-ecm/validation.md)

## 功能介绍

启动与运行链路：
1. `bk_init()` 与 `net_ipv4stack_init()` 初始化 lwIP 协议栈；
2. `modem_ecm_init(modem_profile_get_default_lierda())` 初始化串行 AT 队列与模组管理器；
3. `modem_ecm_start()` 在 `bk7259_qfn128b_evb_v1` 上通过 `GPIO_32`（`UVC_ON`）控制 USB-A VBUS 上电并等待模组冷启动；在 `bk7258_ai_kit` 上跳过 EVB 专用 VBUS 开关；
4. `bk_usb_open(USB_HOST_MODE)` 启动 USB Host 枚举，并行运行 CDC-ECM 数据通道与 AT 控制通道；
5. `defconfig.fragment` 配置 `CONFIG_LWIP_PBUF_POOL_SIZE=48`、`CONFIG_LWIP_TCP_WND=43800` 等参数以保障 4G 下载吞吐。

## Host 仿真测试

本示例目标板入口无独立 Host `main.c`，但底层 `bk_modem_ecm` 组件已提供 Host 状态机与协议解析单元测试：

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R test_modem_ecm --output-on-failure
```

## 目标板编译与烧录

### 1. BK7259 QFN128B EVB V1.0

```bash
./tools/bk fetch --profile bk7259_usb_4g_ecm
./tools/bk doctor --profile bk7259_usb_4g_ecm --sdk-dir external/bk_avdk_smp

# 首次全量构建（日常仅改业务代码可追加 --no-clean-build）
./dbuild.sh --profile usb_4g_ecm --config-mode on

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

### 2. BK7258-AI-Kit

> 需先执行 `./tools/bk fetch --profile bk7258_ai_kit` 拉取 `external/v311/bk_avdk_smp`。

```bash
./dbuild.sh --board bk7258_ai_kit --example usb_4g_ecm --config-mode on

# 串口烧录（注意 BK7258 产物位于 build/bk7258/ 目录）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7258/app/package/all-app.bin
```

## 实机验证与交互 CLI

连接 `115200` 波特率串口并复位，等待 USB Host 枚举完成并获取 4G 网卡 IP 后，可通过以下 `ap_cmd` 命令验证：

| 命令 | 说明 |
| --- | --- |
| `ap_cmd modem_at AT+CSQ` | 查询 4G 信号质量 |
| `ap_cmd modem_at AT+CEREG?` | 查询 LTE 注网状态 |
| `ap_cmd ping 223.5.5.5` | 测试公网连通性与丢包率 |
| `ap_cmd netcheck` | 通过 `bk_net_diag` 探测 DNS + TCP + HTTP 连通性与耗时 |
| `ap_cmd dltest` | 通过 `bk_net_diag` 从 `mirrors.ustc.edu.cn` 连续下载 10 秒并统计吞吐速率（可选：`dltest <host> <path> <sec>`） |

## 实测参考数据

测试环境：`bk7259_qfn128b_evb_v1` + USB 2.0 HS CDC-ECM Cat.1 模组（`VID:3505 PID:0003`，`CSQ 24`），`dltest` 目标 `mirrors.ustc.edu.cn/ros/ubuntu/db/references.db`（10 秒 HTTP 下行）：

| 测试项 | 实测结果 |
| --- | --- |
| DHCP 获址 | `192.168.10.100 / 255.255.255.0`（网关 `192.168.10.1`） |
| `ap_cmd ping 223.5.5.5` | 4/4 成功，0% 丢包，延迟 **20–49 ms** |
| `ap_cmd netcheck`（`www.qq.com`） | `HTTP/1.1 302`（开机探测 DNS 98 ms / TCP 22 ms） |
| `ap_cmd dltest`（10s HTTP 下行） | 稳态 **9.35–9.86 Mbps**，10 秒均值 **9.39 Mbps** |

> 实际速率受 SIM 卡套餐、基站负载、信号强度与测试源带宽影响，以上数据为单次实机基线参考。
