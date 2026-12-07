# 示例：开源 AI 机器人全栈参考 (`xiaozhi_robot`)

演示 **不依赖专有声网 SDK（`plugin_agora`）** 的纯开源 AI 机器人全栈组件编排，按 `78/xiaozhi-esp32` 协议规范实现纯 C 对等架构，覆盖音频 Opus 编解码、TLS/WSS 云端接入、SoftAP 二维码配网、表情状态机与标准 MCP 工具调用。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_robot`
- **硬件要求**：板载 Wi-Fi、双路 DMIC + 扬声器 PA、MIPI DSI 屏幕（`JD9855`，`320×385`）。
- **Host 仿真前置依赖**：系统需安装 `libopus`（macOS：`brew install opus`；Ubuntu/Debian：`sudo apt install libopus-dev`）。

## 功能介绍

核心组件编排：
- **`bk_ai_agent`**：`transport_websocket` + `protocol_xiaozhi`（RFC 6455 WebSocket / WSS + MCP JSON-RPC 2.0 主通路）
- **`bk_audio_session`**：音频流会话、Opus 编解码缓冲与 `flush/epoch` 打断隔离
- **`bk_ui_core` + `bk_robot_face`**：顶部状态栏/音量、机器人表情动画与 STT/TTS 字幕区
- **`bk_motion` + `bk_battery_policy`**：运动控制与电池策略

实机核心能力：
- **实时音频链路**：ADK DMIC 采集 → 原生 `libopus` 60ms 编解码 → `bk_audio_session`（含 `flush/epoch` 打断冲刷）→ PA 扬声器播放。
- **安全云端接入**：SNTP UTC 对时 + `psa_mbedtls` 严格证书校验连接官方 `https://api.tenclass.net/xiaozhi/ota/`（获取 `wss://`、Token 与 6 位激活码）及 `wss://api.tenclass.net/xiaozhi/v1/` 握手。
- **SoftAP 网页与二维码配网**：开启 `Xiaozhi-XXXX`（`192.168.4.1`）热点 + 轻量 HTTP `:80` 配网页面 + `esp_qrcode` 屏幕二维码引导。
- **事件驱动状态机与标准 MCP**：内置 `initialize`、`tools/list`、`self.audio_speaker.set_volume`、`self.screen.set_emotion`、`self.get_device_status` 等 MCP 工具。

双端运行行为：
- **Host 端（`main.c`）**：在本地启动真实 TCP/WebSocket 回环服务端（`ws://127.0.0.1:<port>/xiaozhi/v1/`），验证 RFC 6455 Upgrade、Xiaozhi 协议头、`hello` 握手、MCP 工具调用及原生 `libopus` 60ms 帧编解码。
- **目标板端（`app/ap_main.c`）**：运行完整的配网、OTA/WSS 接入、音频会话、表情 UI 与串口联调命令。

## Host 仿真测试

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R "xiaozhi_robot|test_xiaozhi_ota|test_net_fsm" --output-on-failure

# 或直接运行回环示例
./build/host/example_xiaozhi_robot
```

## 目标板编译与烧录（以 `bk7259_robot` 为例）

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_robot --example xiaozhi_robot --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example xiaozhi_robot --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与交互 CLI

连接 `115200` 波特率串口并复位：
1. 执行 `ap_cmd robot_prov` 开启配网热点并用手机扫码/连网（或直接用 `ap_cmd robot_wifi <ssid> <pass>` 连接路由器）；
2. 执行 `ap_cmd robot_ota` 触发 SNTP 对时、官方 OTA 检查与 `wss://` 握手；首次接入时串口与屏幕会给出 6 位激活码，在 `xiaozhi.me` 控制台完成设备绑定即可进入完整语音对话。

### 常用串口命令（AP 侧 `ap_cmd`）

| 命令 | 说明 |
| --- | --- |
| `ap_cmd robot_status` | 查看网络 / WebSocket / Opus / 表情状态 |
| `ap_cmd robot_prov` | 开启小智 SoftAP 网页配网与屏幕二维码 |
| `ap_cmd robot_prov_stop` | 关闭 SoftAP 配网 |
| `ap_cmd robot_wifi <ssid> <pass>` | 手动连接 Wi-Fi STA |
| `ap_cmd robot_ota [url]` | 执行 SNTP 对时 + 官方 OTA 检查 + `wss://` 连接 |
| `ap_cmd robot_audio_loop [seconds]` | 实机 DMIC → Opus → Session → Speaker 回环与 `flush` 测试 |
| `ap_cmd robot_listen` | 发送 `listen start` |
| `ap_cmd robot_abort` | 发送 `abort` 并冲刷音频队列 |
