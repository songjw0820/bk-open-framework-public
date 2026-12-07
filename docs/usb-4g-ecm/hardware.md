# BK7259 QFN128B EVB V1.0 硬件与电源约束

- **USB PHY**：BK7259 Pin 90 (`USB_DP`) / Pin 91 (`USB_DN`)，由 `USB-A_FEMALE` 与 Type-C 共用，两者不可同时作为独立控制器工作。
- **VBUS 控制**：`GPIO32` (`P32`, `UVC_ON`) 经 Q3 (`MMBT3904`) + Q2 (`SI2301`) 高边开关控制 USB-A 5V VBUS，高电平导通（`CONFIG_USB_VBAT_CONTROL_GPIO_ID=0x20`）。
- **互斥约束**：4G 模组使用 4-bulk FIFO 布局（`CONFIG_USB_HOST_FIFO_LAYOUT_4BULK=y`），与 UVC/DVP/JPEG 互斥；CP 侧 `cp/usr_gpio_cfg.h` 不得配置 `GPIO32`。
- **实测要求**：上板前必须使用示波器/电流表实测 5V VBUS 压降、模组冷启动峰值电流及 Q2 温升。
