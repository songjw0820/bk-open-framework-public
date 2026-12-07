# 示例：端侧人脸检测、对齐与验证 (`face_recognition`)

基于 BK7259（Arm Ethos-U65 NPU + VG-Lite GPU + MIPI CSI ISP + MIPI DSI LCD + SD-NAND FatFs）实现的模拟可视门锁端侧人脸识别闭环，支持中文触控屏交互、语音提示与 SoftAP 720p 硬件 JPEG 实时图传。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_robot`
- **硬件要求**：MIPI CSI 摄像头（`CV2005`）、MIPI DSI LCD 屏（`JD9855`，`320×385`）、电容触摸（`CST9217`，`GPIO_60/64`）、扬声器与 PA、板载 SD-NAND（已存放 Vela `.tflite` 模型文件）。

## 功能介绍

- **双路径摄像头流水线 + 720p Wi-Fi 图传**：
  - **ISP MP（1280×720 NV12 帧模式）**：一路经 `VG-Lite GPU`（硬件缩放 + 270° 旋转）渲染为 `RGB565` + 轻量中文 OSD 送 `DPU` → `JD9855` 屏幕；另一路在有浏览器观看时以**零拷贝指针交换**直喂硬件 JPEG 编码器（`bk_jpeg_encode_ctlr`，`1280×720`），通过 SoftAP HTTP MJPEG 推流，无人观看时零编码开销。
  - **ISP SP（AI 推理）**：`320×320` 独立帧模式供后台 NN 线程实时检测；验证/录入对齐按需向 MP 线程请求 720p 完整帧并零拷贝指针交换（SP 五点按全视野各向异性映射 `x×4, y×2.25`，超时回退 SP）。
- **纯运行时模型加载（零二进制模型入库）**：
  - 遵循 [`docs/legal/bk_solution_ai-dependency-inventory.md`](../../docs/legal/bk_solution_ai-dependency-inventory.md)，仓库不包含 `.tflite` 或 `*_model_data.cc`。
  - 运行时从 SD-NAND FatFs 加载 Vela 编译模型到 PSRAM，检测与验证共享 750 KiB PSRAM Tensor Arena（按需切换解释器实例），对齐在 `bk_gpu_global_lock()` 下由 VG-Lite 仿射完成（`VG_LITE_NV12` → `112×112 RGB888`）。
- **人脸底库持久化、模拟门锁状态机与声音提示**：
  - 底库存于 `1:/faces/face_db.bin`（`BKFC` 魔数 + 版本号 + CRC32 校验 + `.tmp`/`.bak` 原子替换与保存失败 RAM 回滚），最多 16 个 ID，每个 ID 最多 3 个样本；1:N 采用双门控（best ≥ `0.75` 且该 ID 样本均值 ≥ `0.65`）。
  - **单人脸质量门控录入**：`face_enroll` 仅在画面检测到单张清晰正脸（置信度 `>= 0.65`、宽高 `>= 60 px`）时允许录入，成功后播报确认音。
  - **自动门锁识别 + 扬声器提示音**：底库非空且 `face_auto on`（默认开启）时，2 秒时间窗内连续 2 次命中同一 ID 触发开锁上升三连音并进入 4 秒冷却；连续 2 次未匹配触发陌生人低沉双短音并进入 2 秒冷却。播音按需创建/销毁（实测仅瞬时占用约 `29.6 KB` PSRAM，零常驻内存与零外部音频文件）。

## Host 仿真测试

验证 5 点 ArcFace 相似变换、512 维 L2 归一化与余弦相似度、CRC32 二进制归档序列化/篡改拒绝与 1:N 匹配：

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R example_face_recognition --output-on-failure
```

## 目标板编译与烧录（以 `bk7259_robot` 为例）

### 1. 准备 SD-NAND 模型文件

本仓库不打包模型权重。可通过以下方式获取两个 Ethos-U65 Vela 模型文件：
- **方式 A（使用外置官方参考仓库）**：执行 `./tools/bk fetch --profile bk7259_robot` 后，从 `external/bk_solution_ai/projects/beken_robot/resources/tflite_model/` 复制；
- **方式 B（自行编译）**：使用 Arm Ethos-U Vela 工具链编译输入/输出张量规格匹配的 INT8 模型。

通过 [`examples/sd_nand_msc`](../sd_nand_msc)（Type-C U 盘模式）或读卡器，将以下两个文件拷贝至 SD-NAND 根目录的 `tflite/` 文件夹：
- `/tflite/face_detection_int8_vela.tflite`（`320×320×3 int8` 输入，9 输出张量）
- `/tflite/face_verify_int8_vela.tflite`（`112×112×3 int8` 输入，`512` 维 L2 归一化特征向量）

### 2. 编译与烧录

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_robot --example face_recognition --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example face_recognition --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与交互 CLI

### 1. 中文触控屏交互与 Wi-Fi 720p 图传

- **电容触摸中文 UI（`CST9217`，`GPIO_60/64`）**：采用适配圆形表框的安全边距布局与内置 18×18 中文点阵字体（零 LVGL 依赖）：
  - **门锁待机**：`录入` / `识别` / `人脸库`（实时显示人脸质量框与开锁/陌生人余弦分数提示条）。
  - **拍照录入 & 确认**：绿框出现时点击 `拍照` 定格画面，点击 `保存` 落盘或 `重拍` / `返回`。
  - **人脸库管理**：点击列表项选中 ID，支持 `删除` / `清空`（均带二次确认弹窗）与 `返回`。
  - 板载 4 个 ADC 实体键（`S2/S3` `GPIO_13`、`S4/S5` `GPIO_28`）与串口 CLI 同步保留作为备用控制方式。
- **SoftAP 720p 实时图传**：
  - 模组自动开启 Wi-Fi 热点 `BK7259_LOCK`（密码 `12345678`），手机或电脑连接后浏览器打开 `http://192.168.188.1/` 观看 720p 实时画面与门锁状态（纯视频流：`http://192.168.188.1/stream`，状态 JSON：`http://192.168.188.1/status`）。

### 2. 常用串口命令（`115200` 波特率，AP 侧 `ap_cmd`）

| 命令 | 说明 |
| --- | --- |
| `ap_cmd face_status` | 查看 SD 挂载、模型大小、预览/NN 帧率、推理耗时、PSRAM 剩余、门锁状态与已注册人数 |
| `ap_cmd face_enroll [id]` | 单人脸质量门控抓拍并注册（省略 `id` 时自动分配，成功后播放确认音） |
| `ap_cmd face_verify` | 手动触发单次 1:N 匹配并播放开锁/拒绝提示音 |
| `ap_cmd face_list` | 列出已注册的 Profile ID 与样本数 |
| `ap_cmd face_delete <id>` | 删除指定 Profile 并持久化（失败自动回滚） |
| `ap_cmd face_clear` | 清空全部人脸底库并删除 `1:/faces/face_db.bin` |
| `ap_cmd face_auto [on\|off]` | 查看或开关自动门锁识别模式（默认 `on`） |
| `ap_cmd face_tone <unlock\|deny\|enroll\|delete>` | 测试扬声器 4 种提示音 |
| `ap_cmd face_key <s2\|s2l\|s3\|s3l\|s4\|s5>` | 通过串口模拟板载 4 个实体按键事件 |
| `ap_cmd face_wifi` | 查看 SoftAP 热点信息、在线设备数、720p 图传帧率与单帧 JPEG 大小 |

> **升级提示**：从旧版本升级到「SP 检测 + MP 720p 对齐」后，旧底库特征与新对齐几何不一致，请执行 `ap_cmd face_clear` 后重新录入。

## 安全边界说明

本示例为**模拟可视门锁演示**：
- 不包含活体检测或防照片/视频攻击能力；
- `CRC32` 仅用于检测存储损坏而非加密或防篡改；
- **请勿直接用于真实门禁执行器或安防控制场景**。
