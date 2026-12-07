# SDK Patch 维护与升级指南

- **锁定基线**：`bk_avdk_smp` `release/v4.0.1.11` (`584b947920c414230f9909375f008e7d6a2c6c6b`)。
- **校验命令**：
  ```bash
  ./tools/bk doctor --profile bk7259_usb_4g_ecm --sdk-dir external/bk_avdk_smp
  python3 tools/sdk_patch/apply_sdk_patches.py --manifest sdk_patches/bk_avdk_smp/manifest.yaml --validate-only
  ```
- **工作区准备**：
  ```bash
  ./tools/sdk_patch/prepare_sdk_workspace.sh --sdk-dir external/bk_avdk_smp --check-only
  ```
- **升级流程**：更新 `platforms/bk7259_usb_4g_ecm.yaml` 与 `sdk_patches/bk_avdk_smp/manifest.yaml` 中的 `peeled_commit_sha`，重新生成并校验 `patch_sha256`，通过 Host CTest、全量构建及板级热插拔长稳测试后方可合入。
