# work —— A/B 工具、变体与结果

本目录只用于 **ADB** 方式的主机侧重放；Termux/APP 域不支持（见 `../docs/APP_DOMAIN.md`）。

- `run.sh`：重启 → `../clean_push.sh` → 设备内 `run_chain.sh` → 解析/重试。
- `stats.sh`：N 次新 boot 统计（失败抓 pstore/AEE/last_kmsg/日志）；`--selftest` 只测解析。
- `ab.sh`：按 `ab/*.env` 驱动 A/B（`OVERRIDE` + `MISC_CHECK` + `SOAK`）。
- `ab/`：ghostlock env 变体（v0 baseline、v2_mlsave0、v5_... 等）。
- `results/`：全部结果与证据；`results/ab/` 为 A/B 每轮结果，`results/stats-*` 为统计与失败现场，
  `results/layout_verify/` 为目录整理后的链验证。
