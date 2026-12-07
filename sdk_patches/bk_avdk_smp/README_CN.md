# `bk_avdk_smp` USB 4G CDC-ECM SDK Patches

<!-- SPDX-License-Identifier: Apache-2.0 -->

本目录保存用于 `bk_avdk_smp`（`release/v4.0.1.11`，peeled commit `584b947920c414230f9909375f008e7d6a2c6c6b`）的只读增量补丁集合。

## 许可与上游归属

- 本目录中的补丁文件及脚本遵循仓库根协议 **Apache-2.0**。
- 目标修改文件归属上游 [bekencorp/bk_avdk_smp](https://github.com/bekencorp/bk_avdk_smp) 及其内置 CherryUSB（Apache-2.0）组件，参考实现提取自 `songjw0820/bk_avdk_smp` (`feature/usb-4g-ecm-at`) 并变基适配到锁定基线。

## 补丁说明与使用限制

1. `0001-usb-build-enable-cdc-ecm.patch`：在 `bk_usb` 中接入 `CONFIG_USBH_CDC_ECM` 与 `CONFIG_USB_HOST_FIFO_LAYOUT_4BULK`（默认均关闭，不影响其他工程）。
2. `0002-usb-musb-urb-lifetime.patch`：修复 MUSB Host 端口 URB 生命周期、slot owner 取消、disconnect submit gate、短包 pipe 复用及 RISC-V bridge 看门狗恢复。
3. `0003-usb-musb-4bulk-fifo.patch`：启用 `CONFIG_USB_HOST_FIFO_LAYOUT_4BULK=y` 时分配 4 个 MPS-512 bulk slot（ECM IN/OUT + AT IN/OUT），并拒绝 1024B bulk endpoint。**注意：该布局与 UVC/UAC 大等时端点互斥。**
4. `0004-usb-cdc-ecm-lwip-teardown.patch`：使用 `netifapi_*` 保证 lwIP 线程安全、支持 disconnect 反向回滚、并在 RX 路径使用 32B 对齐的 PSRAM custom pbuf。
5. `0005-usb-cdc-ecm-no-string-descriptor.patch`：为无 MAC 字符串描述符的 4G 模组生成 locally administered MAC（`02:00:5E:00:00:<dev_addr>`），并将 connection notification 改为有限等待。
