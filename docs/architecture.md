# BK Open Framework 架构概览

BK Open Framework 是面向 BK7259 / BK7258 模组与应用开发的开源应用框架，建立在 Beken Armino SMP（`bk_avdk_smp`）之上，采用 **外置上游 SDK + `Board × Example` 解耦** 设计。

---

## 1. 分层架构

```text
应用示例 / 产品工程（examples/, products/bk7259_robot）
        │  仅调用公共 C API，不直接耦合芯片宏
        ▼
产品策略组件（product_components/）与可选专有插件（plugins/）
        │  bk_motion, bk_robot_face, bk_battery_policy, plugin_agora
        ▼
框架公共机制组件（components/）
        │  事件、存储、配网、USB/UART 4G、音视频、外设、AI 协议、ESP 兼容层
        ▼
平台后端与板级适配层（bk_port, bk_board, boards/）
        │  posix_sim（Host 单测）/ bk7259_v4（Armino SMP 适配，BK7259 与 BK7258 复用）
        ▼
Armino SMP / BK AVDK SDK（external/，通过 platforms/*.yaml 锁定版本）
```

---

## 2. 核心设计原则

1. **外置上游依赖与版本锁定**：
   - `bk_avdk_smp` 与可选 `bk_solution_ai` 不 vendoring 进主仓，通过 `platforms/*.yaml` 中的 `tag_object_sha` 与 `peeled_commit_sha` 锁定基线版本。
   - 对上游 SDK 的必要最小修改统一收口在 `sdk_patches/`，通过 `tools/sdk_patch/apply_sdk_patches.py` 校验与应用。
2. **Minimal 与 Solution 严格隔离**：
   - `bk7259_minimal`、`bk7259_usb_4g_ecm` 等基础 Profile 仅依赖 `bk_avdk_smp`，不得引入 `bk_solution_ai`。
   - `bk7259_robot` 等产品级 Profile 才通过 manifest 显式引入 `bk_solution_ai` 参考资源。
3. **Host-first 可测性**：
   - 所有公共机制组件均提供 `posix_sim` 后端，可在宿主机直接开启 `-Wall -Wextra -Werror -fsanitize=address,undefined` 运行 CTest。
4. **细粒度裁剪与合规隔离**：
   - 组件通过 Kconfig 独立开关；专有二进制库（如 Agora/VolcEngine）、未明确授权的模型权重/音视频资产与测试私钥均不进入主仓库。

---

## 3. 目录职责

| 目录 | 职责说明 |
| --- | --- |
| `boards/` | 板级配置（`defconfig`、GPIO/引脚映射、分区覆盖） |
| `components/` | 可复用公共机制组件（如 `bk_common`、`bk_port`、`bk_core_event`、`bk_storage`、`bk_net`、`bk_modem_ecm`、`bk_esp_compat` 等） |
| `product_components/` | 产品级策略组件（`bk_motion`、`bk_robot_face`、`bk_battery_policy`） |
| `products/` | 完整产品参考工程（如 `bk7259_robot`） |
| `plugins/` | 可选专有或商业插件适配边界（如 `plugin_agora`） |
| `examples/` | 面向不同场景的可构建示例（`audio_player`、`ble_wifi_provision`、`camera_preview`、`carplay`、`display_lvgl`、`face_recognition`、`lan_device`、`peripheral_control`、`qrcode_display`、`sd_nand_msc`、`uart_4g_modem`、`usb_4g_ecm`、`wifi_scan`、`xiaozhi_robot`） |
| `platforms/` | 平台 Profile 与上游 SDK 版本锁定清单（YAML） |
| `sdk_patches/` | 针对外置上游 SDK 的最小补丁集与校验清单 |
| `tools/` | `bk` CLI（fetch/doctor）、补丁工具与单测 |
| `tests/` | 宿主机集成测试与目标适配器单元测试 |
| `docs/` | 架构说明、移植指南、平台约束、依赖审计与发布清单 |
