# 示例：真实 BLE Wi-Fi 配网 (`ble_wifi_provision`)

将框架网络状态机（`bk_net`）与 Armino SDK 原生配网组件（`bk_network_provisioning` + `bk_ble_provisioning`）对接，实现低功耗蓝牙（BLE）Wi-Fi 配网与断电自动重连。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_robot`
- **具备外设可适配**：`bk7259_qfn128b_evb_v1`、`bk7258_ai_kit`
- **硬件要求**：板载 Wi-Fi/BLE 天线；需一台安装 `nRF Connect`（Android/iOS）或 `LightBlue` 的手机用于配网测试。

## 功能介绍

- **未配网时**：自动开启 BLE 配网广播，等待手机端下发 Wi-Fi SSID/密码并连接路由器。
- **已配网时**：开机自动读取已保存凭证重连，并将 `bk_network_provisioning` 状态同步给 `bk_net` 与 `bk_core_event`。

双端运行行为：
- **Host 端（`main.c`）**：作为 `example_ble_wifi_provision` 纳入 CTest，验证 `bk_net` 配网状态机与 `bk_storage` 持久化。
- **目标板端（`app/ap_main.c`）**：初始化蓝牙配网服务与状态桥接，并注册串口交互命令。

## Host 仿真测试

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R example_ble_wifi_provision --output-on-failure
```

## 目标板编译与烧录（以 `bk7259_robot` 为例）

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_robot --example ble_wifi_provision --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example ble_wifi_provision --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与交互 CLI

### 使用 `nRF Connect` 实机配网步骤（无专用 App 时）

1. 手机打开 `nRF Connect` / `LightBlue`，扫描并连接蓝牙设备（如 `bk_XXXXXX`），展开主服务 **`FA00`**；
2. 开启 **`EA01`** 的 Notify 通知（用于接收设备配网状态回传）；
3. 向 **`EA05`** 写入 **SSID**（格式选 Text / UTF-8）；
4. 向 **`EA06`** 写入 **密码**（格式选 Text / UTF-8，长度需为 `8~63` 位）；
5. 向 **`EA02`** 写入 Hex 指令 **`0100`**（小端 `0x0001`，触发连接路由器；写入 **`1800`** 可触发 Wi-Fi 扫描）。

成功连网并获取 IP 后，串口（`115200` 波特率）预期输出：

```text
ap0:np_demo:I(...):ssid:wifitest key:wifi1234
ap1:cli:W(...):BK STA connected wifitest
ap1:cli:W(...):BK STA got ip 192.168.88.254
ap0:ex_ble_p:I(...):bk_network_provisioning status=2
ap0:ex_ble_p:I(...):bk_net event id=3 state=4
```

### 常用串口命令（AP 侧 `ap_cmd`）

| 命令 | 说明 |
| --- | --- |
| `ap_cmd np ble` | 手动触发 BLE 配网模式 |
| `ap_cmd np_erase` | 清除已保存的配网信息 |
| `ap_cmd prov_status` | 查看 `bk_net` 与 `bk_network_provisioning` 当前状态 |
