# 示例：MIPI DSI 显示屏、LVGL v9 与电容触摸表情 UI (`display_lvgl`)

演示基于 `bk_display`、`DPU`、`LVGL v9` 与框架 UI 组件的屏幕点亮、机器人表情动画渲染与电容触摸交互闭环。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_robot`
- **具备外设可适配**：`bk7258_ai_kit`（QSPI 双屏，需按 `boards/bk7258_ai_kit/pins.h` 适配）
- **硬件要求**：MIPI DSI LCD 屏（`JD9855`，`320×385`）与电容触摸芯片（`CST9217`）。

## 功能介绍

- **MIPI DSI + DPU 显示驱动**：初始化 `JD9855`（`320×385`）MIPI DSI 面板，控制背光与复位引脚。
- **LVGL v9 与 `bk_ui_core`**：初始化 `lv_vendor`，通过递归互斥锁保护 UI 渲染线程，驱动 `bk_robot_face` 机器人表情动画。
- **电容触摸（TP）**：初始化 `CST9217` 触摸芯片并接入 LVGL 输入设备，支持触摸交互。

双端运行行为：
- **Host 端（`main.c`）**：作为 `example_display_lvgl` 纳入 CTest，验证 `bk_ui_core` 与 `bk_robot_face` 状态切换。
- **目标板端（`app/ap_main.c`）**：上电点亮屏幕、注册触摸输入并持续渲染机器人表情。

## Host 仿真测试

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R example_display_lvgl --output-on-failure
```

## 目标板编译与烧录（以 `bk7259_robot` 为例）

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_robot --example display_lvgl --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example display_lvgl --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与预期输出

连接 `115200` 波特率串口并复位：
- 板载 LCD 屏幕点亮并显示 `bk_robot_face` 动态表情，触摸屏幕可触发 LVGL 输入事件；
- 串口输出 `cst9217_detect success`、`dpu_core_flush commit success` 以及如下 PASS 日志：

```text
PASS: example display_lvgl (320x385 MIPI DSI + LVGL v9 + bk_robot_face)
```
