# 示例：摄像头实时预览直显与 SD-NAND 存储校验 (`camera_preview`)

演示视频帧缓冲管理、硬件零拷贝图像处理、摄像头实时预览直显与片外 SD-NAND 存储读写闭环。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_robot`
- **具备外设可适配**：`bk7258_ai_kit`（DVP 摄像头接口）
- **硬件要求**：已安装 MIPI CSI 摄像头模组（`CV2005`）、MIPI DSI LCD 屏（`JD9855`，`320×385`）以及板载 SD-NAND（已格式化为 FatFs `1:/`）。

## 功能介绍

- **SD-NAND 读写闭环校验**：挂载 FatFs（`1:/`），向 `1:/ex04_rw.bin` 写入 4096 字节确定性测试数据，关闭后重新读回并执行 `memcmp` 逐字节校验。
- **摄像头实时采集与屏幕直显（Zero-Copy Pipeline）**：

```text
CV2005 (1280×720@20fps MIPI CSI)
  └─► ISP MP (400×320 NV12 Flexa)
        └─► VG-Lite GPU (270° 旋转 + ARGB8888 压缩)
              └─► DPU ─► JD9855 MIPI DSI (320×385 LCD)
```

双端运行行为：
- **Host 端（`main.c`）**：作为 `example_camera_preview` 纳入 CTest，验证 64 字节对齐 PSRAM 视频帧池（`bk_video_frame_pool`）、原子引用计数、显式 D-Cache 同步统计与 `bk_ui_core` 递归锁。
- **目标板端（`app/ap_main.c`）**：上电完成 SD-NAND 校验后即开启摄像头实时预览直显。

## Host 仿真测试

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R example_camera_preview --output-on-failure
```

## 目标板编译与烧录（以 `bk7259_robot` 为例）

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_robot --example camera_preview --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example camera_preview --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与预期输出

连接 `115200` 波特率串口并复位：
- 板载 LCD 屏幕直接显示摄像头实时画面；
- 串口输出 SD-NAND 校验与 1 秒帧率统计：

```text
SD-NAND R/W verify OK (4096 bytes exact match)
PASS: example camera_preview (live ISP 400x320 -> GPU 270 -> LCD frames=18 sd_fr=0)
```
