# APatch late-load 链基线

## 当前基线（2026-12-24，ghostlock v5.82）

- `pack/` 只保留当前完整 root-APatch 链基线：
  - `ghostlock_v5.82`（boot_id ctl_table.data 保存/恢复修复）；
  - `run_chain.sh` 默认 `base + ghost_env.final.sh`，可选 `ghost_env.override`；
  - `ghost_env.final.sh` 固定 `GHOST_BIN=ghostlock_v5.82`；
  - `apatch_start.sh`、`persist_chain.sh`、`pslide3`、`shx`、`su_ns`、`rd_daemon2.sh`、`sctool`、`misc_check.sh`。
- **设备侧 `pack/busybox` 是运行必需项**：ghostlock 的 `rd_daemon` 由 `$BASE/busybox` 启动。
  host `pack/` 不提交该二进制；`clean_push.sh` 从设备上的官方 APatch APK 提取 busybox 时，
  同时推送到设备侧 `pack/busybox`（否则会出现 `daemon spawn` 后 `no-shx`）。
- **默认重放保留 `/data/adb`**：`apatch_start.sh` 默认 `keep`，不清理 APatch 授权/APD/模块信息；
  仅显式 `--fresh`（`work/run.sh --fresh`、`run_chain.sh --fresh`、`apatch_start.sh --fresh`）才清理。
  默认 keep 在 `/data/adb` 不存在时也会创建目录并补装 APD，已在“全新 /data/adb”上验证。
- **当前 `run_chain.sh` 不启用 shx daemon/socket**：root daemon 通过 `rd.req` 直接执行
  `pack/root_payload.sh`，payload 以 root 运行 `apatch_start.sh`（官方 APD late-load）；
  之后统一使用 `/system/bin/su`。`shx`/`su_ns` 文件仅为旧 persistence/A-B 路径保留，不参与本基线完整链。
- 无 shx 完整链已验证 5/5：`CHAIN-RESULT=OK ... payload=ok late_load=ok su=ok module=ok apd=ok`，
  全程无 shx 进程，酷安正常、无 crash/ashmem AVC。
- 调试/历史变体（ghostlock v5.73–v5.81d、v5.83，以及 o3debug/v582/v583 env）已移到
  `work/tools/`，不随 `clean_push.sh` 推送。
- 完整 root-APatch 链验证结果：
  - `CHAIN-RESULT=OK ... late_load=ok su=ok module=ok apd=ok`；
  - APatch LKM 已加载，`su` 为 `u:r:magisk:s0`；
  - 链后 boot_id = `57ee3e5e-4e86-48e8-8154-110153eb1bf8`，与 UUID 节点一致；
  - 酷安正常启动，无 crash、无 ashmem AVC；
  - 最小 App CursorWindow/SQLite PASS。
  - 证据：`work/results/ashmem_path/full_chain_v582/RESULT.md`。

## 2026-12-23 原始基线

- git 基线：labs 提交 `2656298`（tag `apatch-late-load-baseline-20261223`）
- 设备：3538956564001EV（vivo Y76s / MT6833 / Android 11 / kernel 4.14.186+）
- kernelpatch.ko（work/build，不入库）：sha256 `0429287f57446ae23812c8e7d4571d6da2aa4d8acd6ad4a23294e1b3d74b5684`
  构建：Y19 树 + `CONFIG_KP_LKM=m CONFIG_KP_414_COMPAT=y` + CFI defines + `patch_vermagic2.py`/`patch_versions_drop.py`
- 官方资产（clean_push 从设备已安装 APatch APK 现场提取）：
  - apd（libapd.so 11307）：`0dda7b5297cdfdaf99c633fb1968845370b09302d2145bd5bc075e57ea676a63`
  - busybox（libbusybox.so）：`4d60ab3f5a59ebb2ca863f2f514e6924401b581e9b64f602665c008177626651`
- 基线状态要点：
  - 无自建/挂载 su（pack 无 su/busybox，ghostlock 无 KS_PROD，不建 /product/bin 覆盖层；root 桥 `/data/local/tmp/su_ns`）
  - APatch 侧单入口 `pack/apatch_start.sh`（clean/--keep、APD、官方 late-load、LKM 出现即设 su_path、busybox）
  - 管理器由 driver（run_chain/persist_chain，uid2000）在 APD 阶段/模块完成后启动
  - LKM 含 Y76s 4.14：policy-load guard 绕过、magisk 域 translabel、kstorage supercalls(0x1040-0x1044)+幂等 remove
- 目标验收：`work/run.sh`（新 boot）`CHAIN-RESULT=OK ... late_load=ok su=ok module=ok apd=ok`；
  `persist_chain.sh`（不清理 /data/adb）`PERSIST-CHAIN=OK`
