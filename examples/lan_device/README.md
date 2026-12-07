# 示例：局域网设备发现与控制节点 (`lan_device`)

演示基于 `bk_net` 与 lwIP UDP Socket 的局域网设备发现公告帧封装及网络能力校验。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_qfn128b_evb_v1`
- **具备外设可适配**：`bk7259_robot`、`bk7258_ai_kit`
- **硬件要求**：开发板板载 Wi-Fi，无需额外外设。

## 功能介绍

- **`bk_lan_format_announce`**：按框架规范格式化 JSON 局域网公告报文。
- **`bk_board`**：执行板级能力检查。

双端运行行为：
- **Host 端（`main.c`）**：作为 `example_lan_device` 纳入 CTest，验证局域网公告报文生成。
- **目标板端（`app/ap_main.c`）**：初始化板级环境与 `net_ipv4stack_init()`，绑定真实 lwIP UDP `19001` 端口，生成 JSON 公告载荷，并注册 `ap_cmd lan_announce` 串口命令。

## Host 仿真测试

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R example_lan_device --output-on-failure
```

## 目标板编译与烧录（以 `bk7259_qfn128b_evb_v1` 为例）

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_qfn128b_evb_v1 --example lan_device --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_qfn128b_evb_v1 --example lan_device --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与交互 CLI

连接 `115200` 波特率串口并复位：
- 启动日志显示 UDP `19001` 端口绑定成功及 JSON 公告帧信息；
- 若设备已接入局域网，可在同网段 PC 上运行 `nc -ul 19001` 监听端口收包验证。

### 常用串口命令（AP 侧 `ap_cmd`）

| 命令 | 说明 |
| --- | --- |
| `ap_cmd lan_announce` | 手动触发一次局域网公告报文生成与发送检查 |
