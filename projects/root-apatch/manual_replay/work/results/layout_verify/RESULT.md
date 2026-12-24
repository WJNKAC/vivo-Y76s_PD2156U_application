# 目录整理后验证（2026-12-24 15:43）

- `clean_push.sh` 仍在 `manual_replay/` 根（唯一推送脚本）；`pack/` 推送到
  `/data/local/tmp/replay/pack`；`ENV_FILE=pack/ghost_env.final.sh` 的 override 已推入
  `/data/local/tmp/replay/pack/ghost_env.override`（不再在 replay 根目录）。
- 设备：新 boot（无 LKM）；`ENV_FILE=pack/ghost_env.final.sh sh clean_push.sh` → `clean_push_rc=0`；
  随后 `run_chain.sh < /dev/null` → `CHAIN-RESULT=OK`、`LATE-LOAD/SU/MODULE/APD=OK`、
  `env: base+override`、`ghost_bin=ghostlock_v5.80`。日志见同目录两个 .log。
- 只验证 ADB 方式；Termux/APP 域见 `docs/APP_DOMAIN.md`，不支持。
