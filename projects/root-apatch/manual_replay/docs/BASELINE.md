# APatch late-load 链基线（2026-12-23）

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
