# 示例：SD-NAND 读写校验与 USB MSC U 盘切换 (`sd_nand_msc`)

演示板载 SD-NAND 存储读写校验以及 Type-C USB MSC（大容量存储 / U 盘模式）一键切换，方便向片外存储拷贝模型或媒体资源。

## 适用板卡与硬件要求

- **已实机验证**：`bk7259_robot`
- **硬件要求**：带板载 SD-NAND（电源控制 `BOARD_SD_NAND_PWR_GPIO`）与 Type-C USB 模拟切换开关（`BOARD_PIN_USB_SW`）的开发板，引脚定义见 [`boards/bk7259_robot/pins.h`](../../boards/bk7259_robot/pins.h)。

## 功能介绍

- **SD-NAND 电源控制与 FatFs 校验**：通过 `BOARD_SD_NAND_PWR_GPIO` 上电挂载 `1:`，向 `1:/ex_msc_rw.bin` 写入 4096 字节确定性测试数据，重新读回并执行逐字节校验。
- **Type-C 一键切 USB MSC U 盘**：先卸载本地 FatFs，初始化 CherryUSB Device MSC（`msc_storage_init()`），再通过 `BOARD_PIN_USB_SW` 将 Type-C 切换到 BK7259 USB，使 PC 直接枚举板载 SD-NAND 为可移动磁盘。

> **运行范围说明**：本示例强依赖片外 SD-NAND 与 USB 模拟开关硬件，**仅支持目标板运行，无 Host 端仿真测试**。

## 目标板编译与烧录（以 `bk7259_robot` 为例）

```bash
# 首次全量构建（或切换板卡/修改配置后）
./dbuild.sh --board bk7259_robot --example sd_nand_msc --config-mode on

# 仅修改业务代码后的快速增量编译
./dbuild.sh --board bk7259_robot --example sd_nand_msc --config-mode on --no-clean-build

# 串口烧录（Linux/Windows 请替换对应串口设备名）
bk_loader download -p /dev/cu.usbserial-120 -b 1500000 -r --reset_type 3 \
  -i .build/sdk/bk_avdk_smp/build/bk7259/app/package/all-app.bin
```

## 实机验证与交互 CLI

连接 `115200` 波特率串口并复位，预期输出：

```text
SD-NAND R/W verify OK (4096 bytes exact match)
PASS: example sd_nand_msc (rw_ok=1 msc_ready=1 pwr_gpio=53 sw_gpio=54)
```

### 常用串口命令（AP 侧 `ap_cmd`）

| 命令 | 说明 |
| --- | --- |
| `ap_cmd usbsw usb` | 将 Type-C 切到 USB MSC 模式，电脑随即弹出板载 U 盘 |
| `ap_cmd sdnand_test` | 在串口模式下重新执行一次 SD-NAND 读写校验 |

> **注意**：执行 `ap_cmd usbsw usb` 切换至 U 盘模式后，复用同一 Type-C 口的 CH340 串口日志会暂时断开；完成文件拷贝并安全弹出磁盘后，复位开发板即可回到串口模式。
