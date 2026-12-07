# 示例：Wi-Fi 硬件扫描与网络状态机自检 (`wifi_scan`)

演示在 **无 `bk_solution_ai` 依赖** 的轻量基线（`bk7259_minimal`）下，如何使用框架核心网络与存储组件完成 Wi-Fi 硬件扫描与配网状态机自检。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_qfn128b_evb_v1`
- **具备外设可适配**：`bk7259_robot`、`bk7258_ai_kit`
- **硬件要求**：开发板板载 Wi-Fi 天线，无需额外外设。

## 功能介绍

- **`bk_net`**：配网状态机编排与 SNTP/TLS 就绪门禁。
- **`bk_storage`**：Wi-Fi 凭证持久化存储。
- **`bk_core_event`**：异步事件总线通知。

双端运行行为：
- **Host 端（`main.c`）**：作为 `example_wifi_scan` 纳入 CTest，验证配网状态机与存储流程。
- **目标板端（`app/ap_main.c`）**：自动运行 `bk_net` 状态机自检（`state=2..5`），执行真实 `bk_wifi_scan_start()` 硬件扫描，并注册 `ap_cmd prov_status` 串口命令（本自检示例不开启交互式 BLE/SoftAP 配网广播；如需真实手机配网请参考 [`examples/ble_wifi_provision`](../ble_wifi_provision)）。

## Host 仿真测试

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R example_wifi_scan --output-on-failure
```

## 目标板编译与烧录（以 `bk7259_qfn128b_evb_v1` 为例）

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_qfn128b_evb_v1 --example wifi_scan --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_qfn128b_evb_v1 --example wifi_scan --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与交互 CLI

连接 `115200` 波特率串口并复位：
- 启动日志输出周边 Wi-Fi 扫描结果（SSID / RSSI / 信道）以及 `bk_net` 状态机自检通过日志。

### 常用串口命令（AP 侧 `ap_cmd`）

| 命令 | 说明 |
| --- | --- |
| `ap_cmd prov_status` | 查看当前 `bk_net` 配网状态机状态 |
