# USB 4G ECM 验证与验收清单

## Tier 1：Host 与工具链静态检查（已自动化）
- `python3 -m unittest discover -s tools/tests -v`
- `./tools/bk doctor --profile bk7259_usb_4g_ecm`
- `python3 tools/sdk_patch/apply_sdk_patches.py --validate-only`
- `cmake -S . -B build/host && cmake --build build/host --parallel && ctest --test-dir build/host --output-on-failure`

## Tier 2：Docker AP/CP 固件构建
- `./dbuild.sh --profile usb_4g_ecm`
- 验收 `all-app.bin` 生成，且 `.map` 中存在 `cdc_ecm_class_info`、`modem_at_class_info` 与 4-bulk FIFO 符号。

## Tier 3/4：实机验收指标
- 枚举成功率 `10/10`；
- `AT+CSQ` 连续成功 `100/100`；
- DHCP、DNS、短 TCP/HTTP 每次启动成功；
- 10 次热插拔无死锁、无崩溃；
- AT 与 TCP 并行 30 分钟无响应串线；
- 2 小时长稳无持续内存增长。
