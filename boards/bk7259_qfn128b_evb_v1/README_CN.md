# BK7259 QFN128B EVB V1.0

基于 `SCH-BK7259_QFN128B_12.3X12.3_EVB_V1.0.pdf` 固化的板级配置，已用于 `wifi_scan`、`lan_device`、`usb_4g_ecm` 及 `carplay` 等示例的实机验证。

## 关键硬件事实

- **USB Host 接口**：`USB-A_FEMALE`（与 Type-C 共用 BK7259 Pin 90/91 `USB_DP`/`USB_DN` PHY）。
- **VBUS 电源开关**：`GPIO32` / `P32`（网络名 `UVC_ON`）通过 Q3 (`MMBT3904`) + Q2 (`SI2301`) 高边开关控制 USB-A VBUS，高电平有效（`CONFIG_USB_VBAT_CONTROL_GPIO_ID=0x20`）。
- **使用限制**：
  - 4G 模组连接 `USB-A_FEMALE`，与 UVC Camera 互斥（`supports_uvc: false`）。
  - `GPIO32` 仅由 AP 侧控制，CP 侧 `cp/usr_gpio_cfg.h` 禁止复用或占用 `GPIO32`（`DVP_D0`）。
  - 上板验证前需实测 5V VBUS 压降、模组冷启动峰值电流及 Q2 温升。
