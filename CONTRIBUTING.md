# Contributing to BK Open Framework

感谢对 BK Open Framework 的贡献！请在提交 PR 前阅读以下基本规范。

## 1. 本地验证要求

所有 PR 至少需要通过 Host 侧基础检查（与 `.github/workflows/build.yml` 保持一致）：

```bash
# 1. Python 工具单测
python3 -m unittest discover -s tools/tests -v

# 2. 平台 Manifest 与 SDK 补丁校验
./tools/bk list-profiles
./tools/bk doctor --profile bk7259_minimal
./tools/bk doctor --profile bk7259_robot
./tools/bk doctor --profile bk7259_usb_4g_ecm
python3 tools/sdk_patch/apply_sdk_patches.py --manifest sdk_patches/bk_avdk_smp/manifest.yaml --validate-only

# 3. Host CTest（默认开启 -Wall -Wextra -Werror 及 ASan/UBSan）
cmake -S . -B build/host
cmake --build build/host --parallel
ctest --test-dir build/host --output-on-failure
```

如涉及目标固件或板级修改，请同步使用 `./dbuild.sh` 验证对应 `Board × Example` 或 Profile 构建，并在 PR 描述中注明已验证的硬件/容器环境。

## 2. 架构与合规红线

1. **禁止将上游 SDK 全量代码、专有 `.a`/`.so` 库、模型权重、演示音视频资产或生产私钥提交到本仓库**（注：`components/bk_carplay` 因遵循 GPL-3.0-or-later 独立隔离且历史包含开发联调用软件 MFi 测试材料，其边界已在 `components/bk_carplay/NOTICE` 显式披露，商业量产必须替换为硬件 MFi 协处理器，其他组件严禁新增任何密钥或证书私钥）。
2. **禁止在 `bk7259_minimal` 等基础 Profile 中引入 `bk_solution_ai` 依赖**。
3. **新增公共组件**需同时提供：
   - 清晰的公共头文件契约与 `posix_sim` Host 单元测试；
   - Kconfig 开关（关闭时不引入多余符号）；
   - 如需接入目标 SDK 工作区，确保同步更新构建注册与补丁清单。
4. **外部生态组件（如 Espressif 组件）**如依赖 `bk_esp_compat`，请遵循 [docs/espressif-component-porting-guide.md](docs/espressif-component-porting-guide.md) 中的兼容边界说明，不要虚标未验证的 API 语义。

## 3. 提交与 PR 规范

- Commit 信息建议遵循 Conventional Commits（如 `feat(board): ...`、`fix(modem-ecm): ...`、`docs(readme): ...`）。
- 保持 PR 范围聚焦，避免无关格式化或顺带重构。
- 若涉及硬件问题反馈或修复，请附上板卡型号、Profile、上游 SDK commit 及关键串口日志。
