# 示例：音频会话、混音播放与双麦采集 (`audio_player`)

演示框架音频链路（`bk_audio_session` + `bk_audio_mixer`）与目标板真实音频编解码硬件的完整闭环，覆盖扬声器播音、双路 DMIC 采集与 DOA 估算。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_robot`
- **具备外设可适配**：`bk7258_ai_kit`
- **硬件要求**：板载扬声器 + PA 功放（如 `bk7259_robot` 的 `PA GPIO_20`）、双路数字麦克风（如 `GPIO_49/50`），引脚定义见 `boards/<board>/pins.h`。

## 功能介绍

- **20ms PCM 音频会话与 Q8 定点混音**：演示下行环形缓冲背压控制与语音/提示音 Ducking 混音。
- **扬声器硬件播音**：通过 `audio_pipeline`、`raw_stream`、`onboard_speaker_stream_v2` 驱动板载功放播放 400ms 双音提示音（Chime）。
- **双路 DMIC 采集与 DOA 估算**：通过 `onboard_mic_stream_v2` 采集 16kHz 双路数字麦克风数据，计算左右声道 RMS 能量及互相关 DOA 时延（lag）。

双端运行行为：
- **Host 端（`main.c`）**：作为 `example_audio_player` 纳入 CTest，验证 20ms PCM 帧混音与会话背压。
- **目标板端（`app/ap_main.c`）**：按 `boards/<board>/pins.h` 映射电源、PA 与 DMIC 引脚，上电自动播放提示音并采集 500ms 双麦数据输出检验结果。

## Host 仿真测试

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host -R example_audio_player --output-on-failure
```

## 目标板编译与烧录（以 `bk7259_robot` 为例）

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_robot --example audio_player --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example audio_player --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与预期输出

连接 `115200` 波特率串口并复位：
- 板载扬声器发出清脆的 400ms 双音提示音；
- 串口输出类似如下 PASS 日志：

```text
PASS: example audio_player (mixer=2250 PA=20 ch0_rms=8 ch1_rms=8 doa_lag=8)
```
