# 2026-12-24 18:10 完整链 late-apatch-start 失败（KO md5 不一致）

- 18:09:48 完整 v5.80 链：root 段成功（`REPLAY-OK`、`su_ns uid=0`）；
  `apatch_start` 报 `ko path=/data/local/tmp/replay/pack/late/kernelpatch.ko size=2276624
  md5=efefff0be2fb406bbf83f8e235034828 ...`；
  `late-load` 后 `lkm absent after poll=300`、`FAIL(no-lkm)`；`CHAIN-RESULT=FAIL(late-apatch-start)`。
- **host** `work/build/kernelpatch.ko` md5=`ca332fc1e00d4818244eb2cb4419b28f`；
  **device** `/data/local/tmp/replay/pack/late/kernelpatch.ko` md5=`efefff0be2fb406bbf83f8e235034828`。
- 17:55 的 `clean_push` 日志曾显示 `ko_md5=ca332fc1...` 且 `ko md5 verified on device`；
  18:10 设备文件已是 `efeff...`。期间未显式替换该文件（需要继续查 APatch/manager/其它进程是否改写）。
- 这不是 18:03 的 O3/STABLET 错误：18:10 链已过 root/O3，失败在 APatch late；根因是 **设备侧 KO 资产 md5 与 host 不一致**，
  导致 `apd late-load` 不能载入 LKM。
- 当前需要：先恢复/校验 `pack/late/kernelpatch.ko`（host `ca332...`），再复测 late；并检查文件被谁改写；
  记录每次链的 ko/apd md5。

- `chain.log`、`apatch_start.log`、`device_ko_md5.txt`、`clean_push_1755.log`、`host_kernelpatch.ko`。
