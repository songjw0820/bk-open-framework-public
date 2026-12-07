# bk_modem_uart — UART 4G AT 模组驱动组件

基于 [78/esp-ml307](https://github.com/78/esp-ml307)（Apache-2.0 协议）移植并适配至 `bk-open-framework` 的通用 UART 4G AT 模组抽象层与状态机，支持 **Host (`posix_sim`)** 模拟测试与 **Armino BK7259 (`BEKEN_PLATFORM`)** 实机编译运行。

## 1. 功能特性

- **双平台抽象 (`bk_at_uart`)**：
  - Host `posix_sim`：通过 `bk_at_uart_ops_t` 回调（`tx_fn` / `rx_fn` / `set_baud_fn` / `set_dtr_fn` / `set_power_fn`）或 `bk_at_uart_feed_rx()` 注入模拟串口字节流。
  - Armino BK7259 (`#ifdef BEKEN_PLATFORM`)：直接对接 `bk_uart_init` / `bk_uart_write_bytes` / `bk_uart_read_bytes` / `bk_uart_set_baud_rate` 与 `bk_gpio_*`。
- **AT 命令与 URC 解析器**：
  - 支持 `OK` / `ERROR` / `+CME ERROR: <code>` / `>` 数据发送提示符。
  - 支持 `+CMD: arg1,arg2,...` 参数自动解析（字符串、整型、浮点型）及多槽位 URC 回调分发。
  - 兼容 `+MHTTPURC: "ind"` 缺失 `\r\n` 的特殊情况及 `0xE0` 唤醒字节过滤。
- **多模组状态机 (`bk_at_modem`)**：
  - 支持 `AT+CGMR` 自动识别 **ML307**、**EC800 / EC801E**、**Air780**、**NT26-KCN-B (`NT26K`)**。
  - 状态机：`UNINIT -> DETECTING -> HANDSHAKE -> SIM_CHECK -> REGISTERING -> READY / ERROR`。
  - 封装 `AT+CPIN?`、`AT+CEREG=2` / `AT+CEREG?`、`AT+CSQ`、`AT+CGSN=1`、`AT+ICCID` / `AT+MCCID` / `AT+ECICCID`、`AT+COPS?`、飞行模式与低功耗休眠控制。

---

## 2. `bk7259_robot` 实机 UART 4G 硬件参数（已验证）

- **模组型号**：`NT26-KCN-B`（CAT.1 4G 串口网卡固件模组，希觉智联；原理图 `SCH-Robot V2_2026-06-16.pdf` 位号 `U20`）
- **现有驱动参考**：`bk_avdk_smp/ap/components/bk_modem/`（`CONFIG_BK_MODEM=y`, `CONFIG_BK_MODEM_UART_ID=1`，由 `bk_smart_config_core.c` 通过 `bk_modem_init(UART_NIC_MODE, UART_IF)` 启动）
- **UART 端口与波特率**：
  - 串口：**UART1**（`CONFIG_BK_MODEM_UART_ID=1`）
  - 波特率：**5,200,000 bps (5.2 Mbps, `BK_MODEM_UART_5M2_BAUD`)**，支持 **2,000,000 bps (2 Mbps)** 回退及 `AT+XJCFG` 切换至 5.2M（>= 3 Mbps 时 BK7259 需使用 `UART_SCLK_APLL` 时钟源）

### 引脚定义（Robot V2 实机原理图）

| 信号 | BK7259 引脚 / GPIO | 模组引脚 (`U20`) | 说明 |
| :--- | :--- | :--- | :--- |
| `UART1_TXD` | **GPIO43** | Pin 18 (`MAIN_RXD`) | MCU 发送 -> 模组接收 |
| `UART1_RXD` | **GPIO42** | Pin 19 (`MAIN_TXD`) | 模组发送 -> MCU 接收 |
| `RTS / CTS` | 未连接 MCU | Pin 23 (`MAIN_RTS`), Pin 96 (`MAIN_CTS`) | `MAIN_RTS` 仅引出至测试点 `TP T10`，`MAIN_CTS` 悬空 |
| `DTR / MRDY` | **GPIO41** | Pin 20 (`MAIN_DTR`) | `CONFIG_UART_NIC_MASTER_READY_GPIO=41` |
| `INT / SRDY` | **GPIO40** | Pin 21 (`MAIN_RI`) | `CONFIG_UART_NIC_SLAVE_READY_GPIO=40` |
| `P4G_EN` | **GPIO21**（高电平使能） | 电源使能 | Robot V2 原理图 & `projects/beken_robot` |
| `RESET` | 未连接 | Pin 16 | `R23` DNP/NC |
| `PWRKEY` | 下拉接地 | Pin 7 | 通过 5.1kΩ 电阻 `R109` 下拉至 GND |

### 不同硬件版本 GPIO 差异备忘

- **Robot V2 (`projects/beken_robot`)**：`P4G_EN = GPIO21`，`UART1 = GPIO43/42`，`DTR/INT = GPIO41/40`。
- **Robot V3 (`projects/beken_robot_128B` / 《Robot套件使用说明文档.pdf》)**：`4G EN = GPIO38`（注：在 Robot V2 原理图上 `P38` 为 FS USB `POUT_EN`）。
- **Robot R2 (`projects/beken_robot_r2`)**：`Power = GPIO26`，`UART1 = GPIO24/25`，`DTR/INT = GPIO23/22`。

---

## 3. 宿主机测试

组件内置单元测试文件 `tests/test_modem_uart.c`，在 Host (`posix_sim`) 上使用 mock TX/RX 回调验证：
1. AT 握手（`AT` / `ATE0`）与 `AT+CGMR` 模组识别（ML307 / EC800 / Air780 / NT26K）
2. `AT+CSQ` 信号质量查询与解析
3. `AT+CEREG?` 与 `+CEREG` URC 状态迁移及网络就绪回调
4. `+CME ERROR`、`+MIPCALL`、`+MATREADY`、`+MHTTPURC: "ind"`（无 `\r\n`）、`>` 提示符、`0xE0` 唤醒字节解析
