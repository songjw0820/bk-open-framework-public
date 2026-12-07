# BK7258-AI-Kit（AI 玩具开发板）

基于 `AIDK_AI玩具开发板_原理图.pdf`（`BK7258 AI Demo REV V1.0`, 2025-03-17）整理的 BK7258 板级配置。

- **主控芯片**：`BK7258`（QFN88 9x9）
- **官方参考文档**：[BK7258 AI SMP v3.1.1 文档](https://docs.bekencorp.com/arminodoc/bk_ai_smp/bk7258/zh_CN/v3.1.1/index.html)
- **锁定上游基线**：[`platforms/bk7258_ai_kit.yaml`](../../platforms/bk7258_ai_kit.yaml)（`release/v3.1.1.10`）

## 核心硬件外设与引脚清单（已核对原理图）

| 模块 | 芯片 / 接口 | 引脚分配 |
| --- | --- | --- |
| **调试/下载串口** | CH340E (`UART0`) | `TX0=GPIO11`, `RX0=GPIO10` |
| **扩展/NFC 串口** | `UART1` | `TX1=GPIO0`, `RX1=GPIO1` |
| **双路 160x160 屏** | QSPI0 (`LCD1`) + QSPI1 (`LCD2`) | `LCD1: CLK=2, CS=3, D0..3=4..7`；`LCD2: CLK=22, CS=23, D0=24`；共用 `BL_PWM=GPIO25, TE=44, RST=45` |
| **触摸接口** | `CN5` (`I2C2`) | `SCL=GPIO42, SDA=GPIO43, TP_INT=GPIO46, TP_CS=GPIO47` |
| **DVP 摄像头** | 24P (`GC2145`/`GC2053`/`HM1055`) | `MCLK=27, RST=28, PCLK=29, HSYNC=30, VSYNC=31, D0..7=32..39, PWR_CTL=49`（SCCB 共用 `I2C2`） |
| **音频输入输出** | 双 MIC（带 AEC 回采）+ HT6873 PA | `PA_MUTE=GPIO50` |
| **G-Sensor** | SC7A20HTR (`I2C1`) | `SCL=GPIO20, SDA=GPIO21, G_INT1=GPIO48` |
| **SD NAND (1GB)** | 4-bit SDIO | `CLK=14, CMD=15, D0..3=16..19` |
| **NFC** | MFRC522 (`UART1`) | `IRQ=GPIO53, MX=GPIO54, DTRQ=GPIO55` |
| **按键 / LED / 振子** | GPIO | `KEY1=12, KEY2=13, KEY3=8`；`LED1(红)=40, LED2(绿)=41`；`MOTOR=GPIO9` |
| **电源与充电** | ETA4322 + LDO33 | `5V_DET=GPIO51, FULL_DET=GPIO26, LDO33_EN=GPIO52, VBAT=ADC0` |

## 说明

- 引脚定义头文件见 [`pins.h`](pins.h)，完整机器可读描述见 [`board.yaml`](board.yaml)。
- 使用 `./tools/bk doctor --profile bk7258_ai_kit` 可校验对应的 `release/v3.1.1.10` 上游基线。
