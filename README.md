# BK Open Framework

[![CI](https://github.com/songjw0820/bk-open-framework-public/actions/workflows/build.yml/badge.svg)](https://github.com/songjw0820/bk-open-framework-public/actions/workflows/build.yml)
[![License: Apache-2.0](https://img.shields.io/badge/License-Apache--2.0-blue.svg)](LICENSE)
[![Optional CarPlay: GPL-3.0](https://img.shields.io/badge/bk__carplay-GPL--3.0--or--later-orange.svg)](components/bk_carplay/NOTICE)
[![Chips](https://img.shields.io/badge/Chips-BK7259%20%7C%20BK7258-brightgreen.svg)](#平台-profile)

面向 **BK7259 / BK7258** 模组与产品开发的开源应用框架，建立在 Beken Armino SMP 之上。

框架采用 **外置上游依赖 + `Board × Example` 解耦** 架构：上游 `bk_avdk_smp` 与可选 `bk_solution_ai` 保持外置，通过 `platforms/*.yaml` 锁定版本与依赖边界，让同一套公共组件与示例可以跨板卡复用，并在宿主机（macOS / Linux）上运行完整的 Host 单元测试。

```mermaid
flowchart TB
    EX["examples/ (14 个应用示例) & products/"] --> COMP["components/ (可复用公共组件)"]
    EX --> PCOMP["product_components/ (产品策略组件)"]
    COMP --> BOARD["boards/ (板级引脚、defconfig、分区覆盖)"]
    BOARD --> PATCH["sdk_patches/ + platforms/*.yaml (最小补丁与版本锁定)"]
    PATCH --> SDK["外置上游 SDK: bk_avdk_smp (+ 可选 bk_solution_ai)"]
```

---

## 实机能力展示

![BK7259 有线 Apple CarPlay 方案概览](examples/carplay/docs/bk7259_carplay_overview.png)

> 更多端侧能力（Ethos-U65 NPU 人脸门锁、小智 AI 机器人、MIPI DSI + LVGL v9、4G ECM/AT 通信等）请查阅下方分类示例。

---

## 示例矩阵（按场景分类）

> 说明：
> - 标注 `✅` 表示已在该板卡完成实机验证；未标 `✅` 表示该板卡具备对应硬件外设，可按需适配引脚或屏幕/传感器参数。
> - 表中板卡名即为 `./dbuild.sh --board <name>` 所需的完整参数名（`bk7259_qfn128b_evb_v1`、`bk7259_robot`、`bk7258_ai_kit`）。

### 1. 基础联网与外设

| 示例 | 核心功能 | 支持板卡 |
| --- | --- | --- |
| [`wifi_scan`](examples/wifi_scan) | Wi-Fi 硬件扫描与网络状态机自检 | `✅ bk7259_qfn128b_evb_v1` · `bk7259_robot` · `bk7258_ai_kit` |
| [`ble_wifi_provision`](examples/ble_wifi_provision) | 真实 BLE Wi-Fi 配网与断电自动重连 | `✅ bk7259_robot` · `bk7259_qfn128b_evb_v1` · `bk7258_ai_kit` |
| [`lan_device`](examples/lan_device) | lwIP UDP `19001` 局域网发现公告 | `✅ bk7259_qfn128b_evb_v1` · `bk7259_robot` · `bk7258_ai_kit` |
| [`peripheral_control`](examples/peripheral_control) | 按键消抖状态机与优先级 LED 灯效 | `✅ bk7258_ai_kit` · `bk7259_robot` |
| [`sd_nand_msc`](examples/sd_nand_msc) | SD-NAND 读写校验 + Type-C USB MSC U 盘切换 | `✅ bk7259_robot` |

### 2. 多媒体、显示与视觉

| 示例 | 核心功能 | 支持板卡 |
| --- | --- | --- |
| [`audio_player`](examples/audio_player) | PA 播音 + 双 DMIC 采集、DOA 与混音 | `✅ bk7259_robot` · `bk7258_ai_kit` |
| [`display_lvgl`](examples/display_lvgl) | MIPI DSI + LVGL v9 + 电容触摸表情 UI | `✅ bk7259_robot` · `bk7258_ai_kit`（QSPI） |
| [`qrcode_display`](examples/qrcode_display) | `esp_qrcode` + LVGL `lv_canvas` 二维码生成与串口动态更新 | `✅ bk7259_robot` |
| [`camera_preview`](examples/camera_preview) | 摄像头零拷贝采集 + LCD 直显 + SD-NAND 校验 | `✅ bk7259_robot` · `bk7258_ai_kit`（DVP） |

### 3. 端侧 AI 与机器人

| 示例 | 核心功能 | 支持板卡 |
| --- | --- | --- |
| [`face_recognition`](examples/face_recognition) | 模拟可视门锁（Ethos-U65 NPU 人脸识别 + 中文触控屏 UI + 语音提示 + SoftAP 720p 硬件 JPEG 图传） | `✅ bk7259_robot` |
| [`xiaozhi_robot`](examples/xiaozhi_robot) | 开源 AI 机器人参考（SoftAP 配网 + OTA + `wss://` + Opus + MCP + 表情状态机） | `✅ bk7259_robot` |

### 4. 4G 通信与车载扩展

| 示例 | 核心功能 | 支持板卡 |
| --- | --- | --- |
| [`usb_4g_ecm`](examples/usb_4g_ecm) | USB Host 4G CDC-ECM 网卡 + AT + `bk_net_diag` 测速（实测均值 **9.39 Mbps**） | `✅ bk7259_qfn128b_evb_v1` · `✅ bk7258_ai_kit` |
| [`uart_4g_modem`](examples/uart_4g_modem) | UART 4G AT + UART NIC 网卡（lwIP/DHCP）+ `bk_net_diag` 测速（5.2M 实测 **3.15–3.41 Mbps**） | `✅ bk7259_robot` |
| [`carplay`](examples/carplay) | 有线 Apple CarPlay（USB CDC-NCM + VPU H.264 + VG-Lite + DPU 1080×1920 + GT911 触控，**GPL-3.0-or-later**） | `✅ bk7259_qfn128b_evb_v1` |

---

## 核心组件与架构边界

- **基础与网络（Apache-2.0）**：`bk_common`、`bk_port`、`bk_board`、`bk_core_event`、`bk_storage`、`bk_net`、`bk_net_diag`（HTTP 连通性与下载测速）、`bk_modem_ecm`（USB 4G ECM + AT）、`bk_modem_uart`（UART 4G AT + NIC）
- **媒体、外设与生态兼容（Apache-2.0）**：`bk_audio_session`、`bk_audio_mixer`、`bk_video_frame_pool`、`bk_ui_core`、`bk_button`、`bk_led_effect`、`bk_health`、`bk_ota`、`bk_esp_compat`（Espressif `idf_component_register` 兼容层，见 [`docs/espressif-component-porting-guide.md`](docs/espressif-component-porting-guide.md)）、`esp_qrcode`、`esp_schedule`
- **机器人产品与可选插件（独立隔离）**：`bk_ai_agent`（WebSocket/WSS + Xiaozhi 协议）、`product_components/`（`bk_motion`、`bk_robot_face`、`bk_battery_policy`）、`products/bk7259_robot`、`plugins/plugin_agora`
- **车载互联扩展（GPL-3.0-or-later 独立隔离）**：`bk_carplay`（仅在启用 `examples/carplay` 时链接，详见 [`components/bk_carplay/NOTICE`](components/bk_carplay/NOTICE)）

### 平台 Profile

| Profile | 用途 | 上游基线 |
| --- | --- | --- |
| [`bk7259_minimal`](platforms/bk7259_minimal.yaml) | 不依赖 solution 的最小集成基线 | Armino SMP (`release/v4.0.1.11`) |
| [`bk7259_usb_4g_ecm`](platforms/bk7259_usb_4g_ecm.yaml) | `bk7259_qfn128b_evb_v1` USB 4G CDC-ECM | Armino SMP (`release/v4.0.1.11`) |
| [`bk7259_robot`](platforms/bk7259_robot.yaml) | 机器人产品集成 | Armino SMP (`release/v4.0.1.11`)、`bk_solution_ai` |
| [`bk7258_ai_kit`](platforms/bk7258_ai_kit.yaml) | `bk7258_ai_kit`（AI 玩具开发板） | Armino SMP (`release/v3.1.1.10`) |

---

## 快速开始

### 前置依赖（Prerequisites）

| 工具 / 依赖 | 用途 | 获取方式 |
| --- | --- | --- |
| Python 3 + `pyyaml` | 运行 `./tools/bk` 与工具单测 | `python3 -m pip install pyyaml` |
| CMake + C/C++ 编译器 | 运行宿主机 Host 单元测试 | macOS Xcode CLT / Linux `build-essential cmake` |
| `libopus`（可选） | 运行 `xiaozhi_robot` Host 音频测试 | macOS `brew install opus` / Ubuntu `sudo apt install libopus-dev` |
| Docker + `bekencorp/armino-idk`（≥ 1.5） | 编译 BK7259 / BK7258 目标固件 | `docker pull bekencorp/armino-idk:1.5`（或从 [Beken 下载镜像](https://dl.bekencorp.com/tools/arminosdk/docker_img/armino-idk)） |
| `bk_loader` | 串口烧录固件到开发板 | 参考 [Beken Armino 烧录工具文档](https://docs.bekencorp.com/arminodoc/bk_avdk_smp/smp_doc/bk7259/zh_CN/v4.0.1/) |

### 1. 环境准备与 Host 测试

```bash
git clone https://github.com/songjw0820/bk-open-framework-public.git
cd bk-open-framework-public

python3 -m venv .venv
. .venv/bin/activate
python -m pip install pyyaml

# 运行全部 Host CTest 与 Python 工具单测
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host --output-on-failure
python3 -m unittest discover -s tools/tests -v
```

### 2. 拉取并校验外置 SDK 与预编译组件

```bash
./tools/bk list-profiles
./tools/bk fetch --profile bk7259_minimal
# 若当前仓库中 bk_net_diag / bk_carplay 以预编译静态库（.a + .h）交付，需拉取对应 Release 制品：
./tools/bk fetch-prebuilt
./tools/bk doctor --profile bk7259_minimal --sdk-dir external/bk_avdk_smp
```

> - 如需构建 `bk7258_ai_kit` 示例，请执行 `./tools/bk fetch --profile bk7258_ai_kit` 获取 `external/v311/bk_avdk_smp`。
> - `./tools/bk fetch-prebuilt` 默认按 [`prebuilt/manifest.yaml`](prebuilt/manifest.yaml) 从 GitHub Releases 下载并校验 SHA-256，解压至 `external/bk_prebuilt/`；离线或内网环境可通过 `--local-dir <dir>` 或环境变量 `BK_PREBUILT_MIRROR` 指定镜像源，私有 Release 自动读取 `GITHUB_TOKEN`。

### 3. Docker 编译目标固件

使用 [`dbuild.sh`](dbuild.sh) 一键编译（默认读取 `external/bk_avdk_smp`，也可用 `--sdk-dir` 指定路径）。

> **编译提示**：首次构建、切换 `--board` / `--example`、或修改 `defconfig.fragment` / Kconfig / SDK 补丁后，请执行**全量构建**（不带 `--no-clean-build`）；仅修改业务 C 代码时，追加 `--no-clean-build` 可走 10~15 秒级增量编译。

```bash
# 1) bk7259_robot 示例（以 audio_player / face_recognition / xiaozhi_robot 为例）
./dbuild.sh --board bk7259_robot --example audio_player --config-mode on
./dbuild.sh --board bk7259_robot --example face_recognition --config-mode on
./dbuild.sh --board bk7259_robot --example xiaozhi_robot --config-mode on

# 日常修改同一示例业务代码后的增量编译
./dbuild.sh --board bk7259_robot --example audio_player --config-mode on --no-clean-build

# 2) bk7259_qfn128b_evb_v1 示例
./dbuild.sh --board bk7259_qfn128b_evb_v1 --example wifi_scan --config-mode on
./dbuild.sh --board bk7259_qfn128b_evb_v1 --example carplay --config-mode on
./dbuild.sh --profile usb_4g_ecm --config-mode on

# 3) bk7258_ai_kit 示例（需已拉取 external/v311/bk_avdk_smp）
./dbuild.sh --board bk7258_ai_kit --example peripheral_control --config-mode on
./dbuild.sh --board bk7258_ai_kit --example usb_4g_ecm --config-mode on

# 4) 最小 Profile 探针构建 / 完整机器人 Profile（后者需提供 bk_solution_ai）
./dbuild.sh --profile minimal --sdk-dir external/bk_avdk_smp
./dbuild.sh --profile robot --sdk-dir external/bk_avdk_smp --solution-dir external/bk_solution_ai
```

构建产物默认输出路径：
- `--board` × `--example` 与 `--profile usb_4g_ecm`：`.build/sdk/bk_avdk_smp/build/<chip>/app/package/all-app.bin`（`<chip>` 为 `bk7259` 或 `bk7258`）
- `--profile minimal`（直接构建外置 SDK）：`external/bk_avdk_smp/build/bk7259/app/package/all-app.bin`
- `--profile robot`：`external/bk_avdk_smp/build/bk7259/beken_robot/package/all-app.bin`

### 4. 串口烧录与查看日志

使用 `bk_loader` 烧录（波特率 `1500000`；以下以 macOS `/dev/cu.usbserial-120` 为例，Linux 通常为 `/dev/ttyUSB0`，Windows 为 `COMx`）：

```bash
bk_loader download \
  -p /dev/cu.usbserial-120 \
  -b 1500000 \
  -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

烧录复位后，连接 `115200` 波特率串口即可查看启动日志与交互 CLI（AP 侧命令前缀为 `ap_cmd <cmd>`）。

---

## 预编译组件（`.a + .h`）与双仓维护

框架支持对指定组件（当前为 `bk_net_diag`、`bk_carplay`）采用 **源码 / 预编译静态库双模构建**：
- **内部源码仓**：保留完整 `src/`，正常运行全量 Host CTest 与固件编译。
- **对外交付仓**：通过 [`prebuilt/export_rules.yaml`](prebuilt/export_rules.yaml) 剥离被封组件私有源码，仅保留公开头文件 `include/`、`Kconfig`、双模 `CMakeLists.txt` 与 [`prebuilt/manifest.yaml`](prebuilt/manifest.yaml)；编译时自动从 `external/bk_prebuilt/<chip>/<comp>/` 注入并链接 `lib<comp>.a`，Host CTest 自动切换为公开头文件自洽编译检查（`test_net_diag_headers` / `test_bk_carplay_headers`）。

### 维护者打包与双仓导出命令

```bash
# 1) 在完成对应示例固件编译后，剥离调试信息并按 exports.sym 隐藏内部符号，生成确定性 .tar.gz（未 strip 调试库保留于 dist/prebuilt/debug/）
python3 tools/package_prebuilt.py --component bk_net_diag --version 0.1.0 --update-manifest prebuilt/manifest.yaml
python3 tools/package_prebuilt.py --component bk_carplay --version 0.1.0 --requires-sdk-patches --update-manifest prebuilt/manifest.yaml

# 2) 按 prebuilt/export_rules.yaml 导出无源码公开树（内部 CI 亦可通过 .github/workflows/release-prebuilt.yml 自动完成发 Release 与同步公开仓）
python3 tools/export_public_tree.py --out-dir /tmp/bk-open-framework-public --clean
```

**日常维护约定**：
1. **单向同步**：所有代码改动仅在内部源码仓提交，对外仓由导出流水线生成；外部 PR 先合入内部仓再导出。
2. **重封触发条件**：修改了 `bk_net_diag` / `bk_carplay` 源码或公开头文件（同步维护对应 `exports.sym`）、或升级 `bk_avdk_smp` SDK / `sdk_patches/` 时，必须重跑封库并发布新版本 GitHub Release（先发 Release 资产、再推送更新后的 `prebuilt/manifest.yaml` 到对外仓）。
3. **仅改开源部分**：仅修改示例、板级或其他开源组件时，直接重新导出公开树即可，无需重封 `.a`。
4. **崩溃栈还原**：CI 在内部 Artifacts（保留 90 天）中归档对应版本的未裁剪 `app.elf`、`app.map` 及 `lib<comp>.merged.debug`，定位现场崩溃地址时使用 `arm-none-eabi-addr2line -e app.elf <PC>` 还原精确源码行号。

---

## 目录结构

```text
boards/              板级配置（defconfig、GPIO 映射、分区覆盖）
components/          可复用框架公共组件（bk_net、bk_board、bk_modem_ecm、bk_carplay 等）
docs/                架构文档、移植指南、发布检查与依赖审计
examples/            14 个应用示例（按需与任意支持板卡组合构建）
platforms/           平台 Profile 与上游版本锁定清单
plugins/             可选专有插件适配（如 plugin_agora）
prebuilt/            预编译静态库锁定清单（manifest.yaml）与双仓导出规则（export_rules.yaml）
product_components/  产品级策略组件（运动控制、表情、电池策略）
products/            完整产品工程（如 bk7259_robot）
sdk_patches/         针对外置 SDK 的最小补丁集与校验清单
tests/               宿主机集成与目标适配器单元测试
tools/               bk CLI（fetch/fetch-prebuilt/doctor）、封库打包、双仓导出与 sdk_patch 工具
```

---

## 当前限制与 Roadmap

- **`bk7259_qfn128b_evb_v1` 外设适配**：`audio_player`、`camera_preview`、`peripheral_control`、`display_lvgl` 尚未补充 EVB 专用引脚映射与实机验证。
- **`uart_4g_modem` 长稳与弱网重连**：已在 `bk7259_robot` 验证 AT 握手、UART NIC + lwIP/DHCP 公网联网及 2M/5.2M 测速（零丢包），后续补充长时间压测与断线自动重连策略。
- **`carplay` 音频通路**：视频（VPU + VG-Lite + DPU）与触控（GT911）已完成实机验证，I2S / Audio DAC 音频输出待接入。
- **`bk_ota` 端到端集成**：已在 Host 单测（`test_ota_fsm`）验证，目标板 OTA 分区与端到端升级按 [`docs/release-checklist.md`](docs/release-checklist.md) 规划推进。

更多深度文档：
- 架构设计：[`docs/architecture.md`](docs/architecture.md)
- Espressif 组件移植指南：[`docs/espressif-component-porting-guide.md`](docs/espressif-component-porting-guide.md)
- 平台基线与发布检查：[`docs/platforms/bk7259_v4.0.1.11.md`](docs/platforms/bk7259_v4.0.1.11.md)、[`docs/release-checklist.md`](docs/release-checklist.md)
- 依赖与合规清单：[`docs/legal/bk_solution_ai-dependency-inventory.md`](docs/legal/bk_solution_ai-dependency-inventory.md)
- 参与贡献：[`CONTRIBUTING.md`](CONTRIBUTING.md)

## License

- **核心框架与大部分组件 / 示例**：采用 **Apache-2.0** 许可证（见 [`LICENSE`](LICENSE) 与 [`NOTICE`](NOTICE)）。
- **独立隔离组件 `components/bk_carplay` 及 `examples/carplay`**：采用 **GPL-3.0-or-later** 许可证，仅在显式启用 CarPlay 示例时编译链接，不影响核心框架的 Apache-2.0 授权边界（详见 [`components/bk_carplay/NOTICE`](components/bk_carplay/NOTICE)）。
