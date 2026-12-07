# 有线 Apple CarPlay 示例 (`examples/carplay`)

基于 [CarPlay-Tab5](https://github.com/songjw0820/CarPlay-Tab5) 与 [Carplay-S3](https://github.com/xmz28/Carplay-S3) 移植并深度适配至 **BK Open Framework（BK7259）** 的有线 Apple CarPlay 工程，面向 `bk7259_qfn128b_evb_v1` 开发板与 `1080×1920` 4-Lane MIPI-DSI 屏（`HX8399C` + `GT911` 电容触控）。

> **许可证提示**：`components/bk_carplay` 及链接该组件的固件遵循 **GPL-3.0-or-later**（独立隔离于本仓库 Apache-2.0 核心框架组件），详见 [NOTICE](../../components/bk_carplay/NOTICE)。

![BK7259 有线 Apple CarPlay 方案概览](docs/bk7259_carplay_overview.png)

---

## 功能状态

| 模块 | 状态 | 说明 |
| --- | --- | --- |
| USB 2.0 HS Host & Apple 多配置 | ✅ 已实机验证 | `GPIO_32` VBUS 控制、USBMux 枚举与重连、CDC-NCM 32 KB RX、IPv6 Link-Local |
| iAP2 / Lockdown / PairRecord | ✅ 已实机验证 | Lockdown TLS 1.2、配对记录持久化（`BK_PARTITION_USR_CONFIG`）、MFi `bk_cp_auth_provider_t` 接口 |
| AirPlay 视频流与硬件渲染 | ✅ 已实机验证 | `576×1024@30fps` 原生竖屏直出（兼容 `1024×576` 横屏旋转）、HSRAM AEAD、VPU + VG-Lite + DPU 全硬件链路 |
| GT911 电容触控与 HID 回传 | ✅ 已实机验证 | `GPIO_6` 硬件中断 + 6B I2C 突发读、点击/滑动/拖拽、CLI 合成触控注入 |
| 音频输出（I2S / Audio DAC） | ⏳ 规划中 | 已具备 `bk_carplay_pcm` LPCM 环形缓冲与混音基础模块，尚未对接 BK7259 音频驱动 |
| 无线 CarPlay / 端侧 AI 扩展 | ⏳ 预留能力 | 片上 Wi-Fi 6、BLE 6.0 与 Ethos-U65 NPU 当前未启用，可直接叠加扩展 |

---

## 视频流管线与实测性能

### 全硬件加速链路

```text
iPhone (USB 2.0 HS 480Mbps / CDC-NCM IPv6)
  └─► AirPlay 流解密 (ChaCha20-Poly1305，上下文与 ≤256 KB rx_body 驻留片上 HSRAM)
        └─► VPU 硬件 H.264 解码 (576×1024@30fps High Profile，自定义 vcdec_fb_if_t 零拷贝零重排帧池)
              └─► VG-Lite 2.5D GPU 直出渲染 (缩放至 1088×1920，DEC_HV_SAMPLE 4:1 压缩 BGRA8888 → PSRAM1 CODED)
                    └─► DPU 硬件解压扫出 (~75 MB/s) ─► HX8399C 1080×1920 4-Lane MIPI-DSI
```

- **默认竖屏直出（`0°`）**：与 iPhone 协商 `576×1024 @ 30fps`（`CONFIG_TAB5_VIDEO_PROFILE_HEIGHT=1024`），VG-Lite 单次直出至 PSRAM1 CODED，避免 90° 旋转的片上条带搬运开销，释放 136–272 KiB HSRAM 供 AirPlay 接收/解密使用。
- **兼容横屏旋转（`90° / 270°`）**：自动回退 `16` 行 HSRAM 乒乓 + HPDMA `INC16` 模式（如 `1024×576` 流配置）。
- **低延迟流控与零重排**：非 IDR 帧入口队列高水位 `q=1`（~35–40 ms），配合自定义零拷贝帧池在解码完成后立即发布非 B 帧，绕过 `libvcdec` 默认 5 帧（~180–200 ms）POC 重排缓冲。

### 实机压测指标（`BK7259_QFN128B_EVB_V1` + `HX8399C` + `GT911` + iPhone）

| 指标 | 实测结果 | 说明 |
| --- | --- | --- |
| 渲染帧率 | **25–28 FPS**（16 连滑重动稳定 **25.1–25.3 FPS**） | 32–75 KB/帧重动压测，`0` 丢帧、`0` 解码/GPU 错误、`0` GPU 尖刺 |
| 管线缓冲深度（`q + dec-ren`） | **2–3 帧（~80–115 ms）**，静态 **0 帧** | 较早期 14 帧（~560 ms）端到端降低约 **450 ms** |
| 板端触控延迟 | **1–2 ms**（`i2c_ms=1–2`，`hid_ms=0`） | `cp_touch` 高优先级（FreeRTOS prio 7）+ `GPIO_6` 下降沿硬件中断 |
| DPU 扫出带宽 | **~75 MB/s** | `DEC_HV_SAMPLE` 4:1 压缩使 `1088×1920` 帧缓冲降至 `~2.08 MB/帧`，无闪屏 |

---

## CPU 算力分工、资源利用率与剩余空间

### 处理器与硬件卸荷分工（BK7259）

| 子系统 | 规格 | 当前角色与负载 |
| --- | --- | --- |
| **AP 应用双核（FreeRTOS SMP）** | Cortex-M55（Helium SIMD + FPU）+ Cortex-M52（DSP + FPU）@ **480 MHz**，128 KB L2 Cache，64 KB DTCM | 负责 LwIP IPv6/TCP、AirPlay RTSP、HSRAM ChaCha20-Poly1305 解密、GT911 中断与 VPU/GPU 调度；像素编解码与刷屏全部交由 **VPU + VG-Lite GPU + DPU** 硬件卸荷 |
| **CP 无线双核** | 双 32-bit RISC（480 MHz + 240 MHz），64 KB L2 Cache | 低负载（Wi-Fi 6 / BLE 6.0 / IEEE 802.15.4 处于待机状态） |
| **AI 协处理器** | Arm Ethos-U65 NPU（480 MHz，**0.25 TOPS**，256 MACs/cycle） | 当前断电关闭，**100% 算力余量** |

> 注：以上数据来自芯片手册与实机运行日志；AP CPU 精确百分比占用未通过 `vTaskGetRunTimeStats` 实测采集，此处仅描述已验证的硬件卸荷分工。

### 内存与 Flash 利用率（实测编译产物 + 运行时统计）

| 资源池 | 总容量 | 已用 / 估算占用 | 剩余空间 | 说明 |
| --- | --- | --- | --- | --- |
| **AP SRAM (`AP_RAM`)** | `384 KB` | 静态 `284 KB` (`74.1%`) | 运行时堆余量 **`~11.3 KB`** | **当前最紧资源**；GPU 线程栈与大缓冲已迁至 PSRAM / HSRAM |
| **AP HSRAM (`AP_HSRAM_HEAP`)** | `512 KB` | AirPlay RX/AEAD `≤256 KB` | **`~256 KB+`** | 0° 直出模式不再占用条带乒乓缓冲 |
| **CP SRAM (`CP_RAM`)** | `380 KB` | 静态 `152.5 KB` (`40.1%`) | **`~227 KB` (`59.9%`)** | CP 侧余量充裕 |
| **AP DTCM** | `64 KB` | `2.5 KB` (`3.9%`) | **`~61.5 KB` (`96.1%`)** | 紧耦合低延迟内存几乎全空闲 |
| **SiP PSRAM（2×16 MB）** | `32 MB` | 核心视频缓冲 **`~11.85 MB`**（~37%） | **`~20 MB`** | 按单颗 16 MB 预算设计：3× `DEC_HV` FB `~6.0–6.26 MB`（PSRAM1 CODED）+ VPU NV12 DPB `~3.38 MB`（PSRAM0 UNCODED）+ 码流队列 `~2.50 MB` |
| **SiP Flash** | `8 MB` | 合并固件 `all-app.bin` **`2.20 MB`**（CP `1.12 MB` + AP `1.03 MB`） | **`~5.7 MB`** | 含独立 `2.04 MB` OTA 分区与 `2.74 MB` 未分配空间 |

- **其余空闲外设**：Wi-Fi 6、BLE 6.0、Ethos-U65 NPU、Audio ADC/DAC、5×I2S、20-band EQ、2×CAN-FD、MIPI-CSI + ISP 均未占用。

---

## 目标硬件与板级接线

- **板卡**：`bk7259_qfn128b_evb_v1`（BK7259QN128B832，8 MB SiP Flash / 32 MB [2×16 MB] SiP PSRAM，USB-A Host VBUS `GPIO_32`）
- **面板**：`hx8399c_mipi_1080x1920`（1080×1920 竖屏，4-lane MIPI-DSI）
- **已对照 `SCH-BK7259_QFN128B_12.3X12.3_EVB_V1.0.pdf` 核实的接线**：
  - `DSI_RST (FPC1 Pin 4 RESX)`：`GPIO_55`（`P55/E_INT/R0` → `R116 0R`，非 V4 核心板的 `GPIO_60`）
  - `BL (FPC1 Pin 37 LEDPWM)`：`GPIO_7`（`P7/BL` → `R82 0R` → `R75 0R`，高电平有效；运行时自动 `gpio_dev_unmap` 解除 `I2S0_SYNC` 复用）
  - 面板电源：`VOUT1V8`（`AUXLDOS_SEL_1P8V`，`FPC1` VDDIO 1.8V）与 `VOUT2V8`（`AUXLDOS_SEL_2P8V`，`FPC1` VCC 2.8V）
  - 触摸（GT911）：`I2C1_SCL = GPIO_0`、`I2C1_SDA = GPIO_1`、`TP_RST = GPIO_5`、`TP_INT = GPIO_6`

### 依赖的上游 SDK 补丁（`sdk_patches/bk_avdk_smp`）

由 `dbuild.sh` 自动按 [manifest.yaml](../../sdk_patches/bk_avdk_smp/manifest.yaml) 应用，CarPlay 关键补丁包括：
- `0006-usb-host-apple-carplay-ncm.patch`：CherryUSB Apple 多配置切换（`0x52`）与 CDC-NCM 支持
- `0007-h264d-zerocopy-skip-nv12-flush-dcache.patch`：H.264 零拷贝输出跳过冗余 NV12 D-Cache Flush
- `0008-hx8399c-panel-fps-30.patch`：HX8399C 1080×1920 面板刷新时序调优（30 fps 匹配）
- `0009-usb-musb-ncm-rx-stability.patch`：修复 MUSB / NCM RX 跨核竞态并加固高吞吐接收稳定性

---

## 构建与测试

### 1. Host 单元测试（macOS / Linux）

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R "carplay" --output-on-failure
```

### 2. BK7259 目标固件构建与烧录（Docker）

```bash
# 首次全量构建（或在修改 defconfig.fragment / Kconfig / SDK 补丁后）
./dbuild.sh --board bk7259_qfn128b_evb_v1 --example carplay --config-mode on

# 日常修改业务代码后的快速增量编译（约 10 秒）
./dbuild.sh --board bk7259_qfn128b_evb_v1 --example carplay --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

---

## 交互 CLI（AP 侧串口 `ap_cmd`）

连接串口后通过 `ap_cmd carplay <subcommand>` 执行诊断与调试：

| 命令 | 说明 |
| --- | --- |
| `carplay status` | 查看状态机、MFi 认证状态、视口映射、PSRAM 预算与 VPU/GPU 帧统计 |
| `carplay usb` | 查看 USB_HS Host 端口、USBMux/Lockdown 状态与端点描述符 |
| `carplay net` | 查看 CDC-NCM 网卡状态、IPv6 Link-Local 地址与 LwIP 收发统计 |
| `carplay airplay` | 查看 AirPlay IPv6 RTSP 服务运行状态、端口与连接计数 |
| `carplay touch` | 重新探测 GT911 I2C 地址并读取当前物理/CarPlay 坐标 |
| `carplay tap [x] [y]` | 向当前 CarPlay 会话注入单次点击（默认屏幕中心） |
| `carplay swipe <x1> <y1> <x2> <y2> [steps]` | 注入滑动手势（`steps` 范围 `2–30`，默认 `10`），用于无手工介入压测 |
| `carplay budget` | 打印 16 MB PSRAM 预算明细 |
| `carplay vtest` | 运行 VPU H.264 解码 + VG-Lite 渲染 + DPU 刷屏自测（流活跃时自动拒绝防冲突） |
| `carplay reset` | 重置会话状态机并清空 USB 模式切换重试计数 |

---

## 安全、认证与合规说明

### MFi 认证材料（重要）

- `bk_carplay` 通过 `bk_cp_auth_provider_t` 解耦认证后端；Host 单元测试未绑定时默认处于 `AUTH_MISSING`。
- BK7259 联调工程内置软件 P-256 MFi 测试材料（见 [`components/bk_carplay/src/bk_carplay_auth_sw_data.h`](../../components/bk_carplay/src/bk_carplay_auth_sw_data.h)，经 `bk_carplay_auth_sw_get()` 绑定）。
- **合规提醒**：内置软件证书**仅限开发阶段联调验证**；如遇证书过期或 iOS 返回 `AUTH_REJECTED`，请更新测试材料；**商业量产必须替换为合规硬件 MFi 协处理器实现**，并通过 `bk_carplay_set_auth_provider()` / `bk_carplay_lockdown_set_iap2_cfg()` / `bk_cp_airplay_set_auth_provider()` 注入。

### PairRecord 持久化限制

主机配对记录存储在 `BK_PARTITION_USR_CONFIG`，内容为**明文**（含主机私钥 PEM），仅保存最近一部手机：
- `CRC32` 仅用于检测掉电半写损坏，**不能防止篡改**。
- 分区容量小于 `16 KiB` 时仅启用单槽：若槽内已有有效记录，后续保存会被拒绝，以避免“先擦后写”在掉电时丢失唯一副本；如需支持切换手机，请确保分区容量 `≥ 16 KiB` 以启用 A/B 双槽。

### 许可证

本示例及所链接的 `bk_carplay` 组件按 **GPL-3.0-or-later** 分发，第三方来源与认证披露请查阅 [`components/bk_carplay/NOTICE`](../../components/bk_carplay/NOTICE)。
