# 示例：端侧人脸检测、对齐与验证 (`face_recognition`)

基于 **BK7259**（Arm Ethos-U65 NPU + VG-Lite 2.5D GPU + MIPI CSI ISP + MIPI DSI LCD + 硬件 JPEG + SD-NAND FatFs）实现的模拟可视门锁端侧人脸识别闭环，支持圆形屏中文触控 UI、实体按键、语音/提示音反馈与 SoftAP 720p 硬件 JPEG 实时图传。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_robot`
- **硬件清单**：
  - 摄像头：MIPI CSI `CV2005`（配置亦兼容 `GC2053`，实机已验证 `CV2005`）
  - 显示屏：MIPI DSI `JD9855`（`320×385`）
  - 交互输入：电容触摸 `CST9217`（`GPIO_60/64`）+ 4 个 ADC 实体键（`S2/S3` `GPIO_13`、`S4/S5` `GPIO_28`）
  - 音频与存储：板载扬声器 + PA、板载 SD-NAND（FatFs 挂载为盘符 `1:/`，用于存放 `.tflite` 模型与人脸底库）

## 系统架构与核心特性

```mermaid
flowchart LR
    CAM["CV2005 MIPI CSI"] --> ISP["ISP 双路输出"]
    ISP -->|"MP 1280x720 NV12"| GPU1["VG-Lite 缩放 + 270° 旋转"]
    GPU1 --> OSD["轻量中文 OSD (RGB565)"]
    OSD --> LCD["DPU -> JD9855 屏幕"]
    ISP -->|"MP 720p 零拷贝指针交换 (有观众时)"| JPEG["硬件 JPEG 编码器"]
    JPEG --> WIFI["SoftAP HTTP MJPEG (/stream, /status)"]
    ISP -->|"SP 320x320"| DET["Ethos-U65 NPU 检测 (320x320)"]
    ISP -->|"MP 720p 按需零拷贝 + SP 5点映射"| ALIGN["VG-Lite 仿射对齐 (112x112 RGB888)"]
    DET --> ALIGN
    ALIGN --> VER["Ethos-U65 NPU 验证 (512-D Embedding)"]
    VER --> DB["SD-NAND FatFs (1:/faces/face_db.bin)"]
```

- **双路径摄像头流水线 + 按需 720p Wi-Fi 图传**：
  - **ISP MP（`1280×720` NV12 帧模式）**：主显示链路经 `VG-Lite GPU`（硬件缩放 + 270° 旋转）渲染为 `RGB565`，叠加零 LVGL 依赖的轻量中文 OSD 送 `DPU` → `JD9855`；当有浏览器连接时，以**零拷贝指针交换**直喂硬件 JPEG 编码器（`bk_jpeg_encode_ctlr`）推流，无人观看时零编码开销。
  - **ISP SP（`320×320` 帧模式）**：供后台 NN 线程实时人脸检测；录入/验证时按需向 MP 线程请求完整 720p 帧并零拷贝指针交换（SP 5 个关键点按全视野各向异性映射 `x×4, y×2.25`，超时回退 SP 帧对齐）。
- **纯运行时模型加载与共享内存预算（零模型入库）**：
  - 遵循 [`docs/legal/bk_solution_ai-dependency-inventory.md`](../../docs/legal/bk_solution_ai-dependency-inventory.md)，仓库不包含 `.tflite` 或 `*_model_data.cc`。
  - 运行时从 SD-NAND FatFs 加载 Vela 编译模型到 PSRAM；检测与验证共享 **`750 KiB` PSRAM Tensor Arena**（按需切换 TFLM 解释器）与 **`80 KiB` Ethos-U Scratch**，对齐在 `bk_gpu_global_lock()` 下由 VG-Lite 硬件仿射完成（`VG_LITE_NV12` → `112×112 RGB888`）。
- **人脸底库持久化与模拟门锁状态机**：
  - 底库存于 `1:/faces/face_db.bin`（`BKFC` 魔数 + 版本号 + IEEE CRC32 + `.tmp`/`.bak` 原子替换与保存失败 RAM 回滚），最多 `16` 个 ID、每个 ID 最多 `3` 个样本；1:N 匹配采用**双门控**（单样本最高余弦 ≥ `0.75` 且该 ID 样本均值 ≥ `0.65`）。
  - **单人脸质量门控录入**：仅在检测到单张清晰正脸（置信度 `>= 0.65`、人脸框宽高 `>= 60 px`）时允许录入。
  - **自动识别状态机**：底库非空且 `face_auto on`（默认开启）时，`2 s` 窗口内连续 `2` 次命中同一 ID 触发开锁并进入 `4 s` 冷却；连续 `2` 次未匹配触发陌生人提示并进入 `2 s` 冷却。
- **按需声音提示与自定义开锁语音**：
  - 播音会话按需创建/销毁（实测仅瞬时占用约 `29.6 KB` PSRAM，零常驻音频内存）。
  - **开锁音三级回退**：优先播放 SD-NAND 自定义音频 `1:/audio/unlock.wav`（单声道 16-bit PCM WAV）→ 不存在时播放固件内置 WAV（`app/face_unlock_voice.h`，约 `94.7 KB` Flash）→ 失败则回退代码合成的上升三连音；拒绝 / 录入成功 / 删除成功均为代码实时合成正弦波提示音，无需外部音频文件。

## 快速开始

> **前置条件与执行目录**：
> - 下文所有命令均在 **`bk-open-framework` 仓库根目录**执行（而非 `examples/face_recognition/` 子目录）。
> - 目标板编译依赖 Docker（`bekencorp/armino-idk`）与串口烧录工具 `bk_loader`，环境安装请先参考 [根目录快速开始](../../README.md#快速开始)。

### 1. Host 仿真单元测试（macOS / Linux）

验证 5 点 ArcFace 相似变换、SP→MP 关键点映射、512 维 L2 归一化与余弦相似度、双门控 1:N 匹配、门锁状态机及 CRC32 归档序列化/篡改拒绝：

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R example_face_recognition --output-on-failure
```

### 2. 拉取外置 SDK 并准备 SD-NAND 模型

首次编译目标板前，先拉取 `bk7259_robot` 对应的外置上游仓库（含 `bk_avdk_smp` 与 `bk_solution_ai`）：

```bash
./tools/bk fetch --profile bk7259_robot
```

获取两个 Ethos-U65 Vela 模型文件：
- **方式 A（官方参考模型）**：直接从 `external/bk_solution_ai/projects/beken_robot/resources/tflite_model/` 复制；
- **方式 B（自行编译模型）**：使用 Arm Ethos-U Vela 工具链编译符合下表张量契约的 INT8 模型（解析逻辑见 [`app/face_npu_engine.cc`](app/face_npu_engine.cc)）：

| SD-NAND 路径（板端 `1:/` 即 SD-NAND 根目录） | 输入张量 | 输出张量契约 |
| --- | --- | --- |
| `/tflite/face_detection_int8_vela.tflite` | `1×320×320×3` `int8`（RGB，输入减 `128`） | 9 个输出张量：3 组步长 `{8, 16, 32}`（对应特征点数 `{3200, 800, 200}`，每格 2 anchor），每组含 `score [1,N,1]`、`bbox [1,N,4]`、`keypoints [1,N,10]` |
| `/tflite/face_verify_int8_vela.tflite` | `1×112×112×3` `int8`（ArcFace 对齐 RGB） | `512` 维特征向量（推理后做 L2 归一化） |

通过 [`examples/sd_nand_msc`](../sd_nand_msc)（Type-C U 盘模式）或读卡器，将上述两个文件拷贝到 SD-NAND 根目录的 `tflite/` 文件夹（如需自定义开锁语音，可额外放置 `/audio/unlock.wav`）。

### 3. 目标板编译与烧录（以 `bk7259_robot` 为例）

```bash
# 首次全量构建（或切换板卡/修改 defconfig 后）
./dbuild.sh --board bk7259_robot --example face_recognition --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example face_recognition --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机交互与调试

### 1. 触控屏中文 UI 与实体按键

采用适配圆形表框的安全边距布局与内置 `18×18` 中文点阵字体（零 LVGL 依赖）：
- **门锁待机**：`录入` / `识别` / `人脸库`（实时显示人脸质量框与开锁/陌生人余弦分数提示条）。
- **拍照录入 & 确认**：绿框出现时点击 `拍照` 定格画面，点击 `保存` 落盘或 `重拍` / `返回`。
- **人脸库管理**：点击列表项选中 ID，支持 `删除` / `清空`（均带二次确认弹窗）与 `返回`。

板载 4 个 ADC 实体键（及串口 `ap_cmd face_key` 模拟）同步作为备用控制方式：

| 界面状态 | `S2` 短按 / 长按 | `S3` 短按 / 长按 | `S4` 短按 | `S5` 短按 |
| --- | --- | --- | --- | --- |
| 门锁待机 | 进入录入 / — | 手动识别一次 / — | 进入人脸库 | — |
| 录入预览 | 返回待机 / 返回待机 | 抓拍录入 / — | — | — |
| 录入确认 | 重拍 / 放弃并返回待机 | 保存到人脸库 / — | — | — |
| 人脸库管理 | 返回待机 / 返回待机 | 删除选中项 / 清空全部 | 上一项 | 下一项 |
| 删除/清空确认 | 取消并返回 / 取消并返回 | 确认执行 / — | — | — |

### 2. SoftAP 720p 实时图传

模组启动后自动开启 Wi-Fi 热点 `BK7259_LOCK`（密码 `12345678`），手机或电脑连接后在浏览器打开默认地址 `http://192.168.188.1/`（具体 IP 以串口启动日志 `URL=http://...` 或 `ap_cmd face_wifi` 输出为准）：
- 实时页面：`http://<ap-ip>/`
- 纯 720p MJPEG 视频流：`http://<ap-ip>/stream`
- 门锁与性能状态 JSON：`http://<ap-ip>/status`

### 3. 常用串口命令（`115200` 波特率，AP 侧 `ap_cmd`）

| 命令 | 说明 |
| --- | --- |
| `ap_cmd face_status` | 查看 SD 挂载、模型大小、预览/NN 帧率、检测/验证耗时、PSRAM 剩余、门锁状态与已注册人数 |
| `ap_cmd face_enroll [id]` | 单人脸质量门控抓拍并注册（省略 `id` 时自动分配，成功后播放确认音） |
| `ap_cmd face_verify` | 手动触发单次 1:N 匹配并播放开锁/拒绝音 |
| `ap_cmd face_list` | 列出已注册的 Profile ID 与样本数 |
| `ap_cmd face_delete <id>` | 删除指定 Profile 并持久化（失败自动回滚） |
| `ap_cmd face_clear` | 清空全部人脸底库并删除 `1:/faces/face_db.bin` |
| `ap_cmd face_auto [on\|off]` | 查看或开关自动门锁识别模式（默认 `on`） |
| `ap_cmd face_tone <unlock\|deny\|enroll\|delete>` | 测试扬声器 4 种声音反馈 |
| `ap_cmd face_key <s2\|s2l\|s3\|s3l\|s4\|s5>` | 通过串口模拟板载 4 个实体按键事件 |
| `ap_cmd face_wifi` | 查看 SoftAP 热点信息、IP、在线观看状态、720p 图传帧率与单帧 JPEG 大小 |

> **升级提示**：从旧版本升级到「SP 检测 + MP 720p 对齐」后，旧底库特征与新对齐几何不一致，请执行 `ap_cmd face_clear` 后重新录入。

## 目录结构

| 文件 | 说明 |
| --- | --- |
| [`face_algo.c`](face_algo.c) / [`face_algo.h`](face_algo.h) | 纯 C 算法层：5 点相似变换、SP→MP 映射、L2/余弦、双门控 1:N、CRC32 归档与门锁状态机（可独立在 Host 测试） |
| [`face_ui_osd.c`](face_ui_osd.c) / [`face_ui_osd.h`](face_ui_osd.h) / [`face_ui_font_zh.h`](face_ui_font_zh.h) | 零 LVGL 依赖的中文点阵 OSD 渲染、触控命中测试与按键 UI 状态机 |
| [`main.c`](main.c) | 宿主机 CTest 单元测试入口 |
| [`app/ap_main.c`](app/ap_main.c) | 目标板主业务：双路 ISP、显示、触控/ADC 按键、底库持久化、播音与 CLI |
| [`app/face_npu_engine.cc`](app/face_npu_engine.cc) / [`app/face_npu_engine.h`](app/face_npu_engine.h) | TFLite Micro + Arm Ethos-U65 推理封装、750 KiB Shared Arena 切换与 VG-Lite 仿射对齐 |
| [`app/face_wifi_stream.c`](app/face_wifi_stream.c) / [`app/face_wifi_stream.h`](app/face_wifi_stream.h) | SoftAP、硬件 JPEG 零拷贝编码与 HTTP `/stream` `/status` 服务 |
| [`app/defconfig.fragment`](app/defconfig.fragment) | 目标板 Kconfig 增量配置（NPU、ISP、DSI、VG-Lite、SD-NAND FatFs、Audio） |

## 安全边界说明

本示例为**模拟可视门锁演示**：
- 不包含活体检测或防照片/视频/面具攻击能力；
- `CRC32` 仅用于检测存储损坏，而非加密或防篡改；
- SoftAP 使用固定演示密码（`12345678`）且 HTTP 视频流/状态接口为明文无鉴权，仅适用于本地局域网调试；
- **请勿直接用于真实门禁执行器或安防控制场景**。
