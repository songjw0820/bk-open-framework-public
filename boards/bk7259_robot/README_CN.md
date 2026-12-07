# BK7259 Robot Reference Board

`bk7259_robot` 是依赖外部 `bk_solution_ai` 的机器人参考板级契约，不是一个自包含的 Armino BSP。

## 文件边界

- 本目录维护板级元数据、能力声明和分区候选文件。
- 机器人 AP/CP 模板、GPIO 配置和产品启动工程由锁定版本的
  `bk_solution_ai/projects/beken_robot/` 提供。
- `platforms/bk7259_robot.yaml` 负责声明 SDK、solution、profile 和构建依赖。

因此本目录不会复制 `bk_solution_ai` 的 AP/CP 工程文件。构建机器人 profile 前，必须先获取清单中锁定版本的 SDK 和 solution。

## 与自包含板卡的区别

`bk7259_qfn128b_evb_v1` 是框架内可独立构建的 EVB，包含 AP/CP `defconfig`、GPIO 头文件和分区覆盖；`bk7259_robot` 则通过外部 solution 提供这些工程级模板。两者文件数量不同是依赖边界不同造成的，不表示机器人板级配置缺失。

## 当前状态与限制

- **已实机验证外设**：显示（MIPI DSI `JD9855` + `CST9217` 触控）、音频（PA + 双 DMIC）、MIPI CSI 摄像头直显与 Ethos-U65 NPU 推理、SD-NAND 与 Type-C USB MSC 切换、BLE/SoftAP 配网、UART 4G AT 握手（均已通过对应 `examples/*` 实机验证）。
- `partitions/auto_partitions_ota.csv` 是 OTA 候选分区表，尚未成为默认交付分区。
- 完整 `bk7259_robot` 产品 Profile 仍依赖外置 `bk_solution_ai` 提供的 CP 模板，详见 [`products/bk7259_robot/README.md`](../../products/bk7259_robot/README.md)。
