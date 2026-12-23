# late-load 自动重放结果（2026-12-23）

设备 3538956564001EV（Y76s, 4.14.186+, Android 11），boot 19:06:06，attempt 1/3 一次通过。

- APD：从设备 `/data/app/.../base.apk` 提取 `libapd.so`，sha256 `0dda7b52…`，`apd --version` = `apd 11307`；busybox `4d60ab3f…`。
- kernelpatch.ko（work/build）：`460d7110…`（含 4.14 magisk translabel + Y76s policy-load guard bypass）。
- `late_prepare`：clean `/data/adb`（late-load 前仅 `/data/adb/apd`）→ `apd late-load --module ...` → LKM ready（1s）→ Enforcing（2s）；
  `/data/adb/ap/{jailbreak,log,bin}` 由 APD/后续步骤创建。
- su：`command -v su` → `/system/bin/su`（getname 探针）；`su -c 'id; cat /proc/self/attr/current'` → `uid=0(root)`、`u:r:magisk:s0`。
- 模块：`apd module install apatchprobe.zip`、`apd module list` 含 `apatchprobe`；四阶段标记：
  ```
  stage=post-fs-data late=1 mod=apatchprobe uid=0 ctx=u:r:magisk:s0
  stage=post-mount late=1 mod=apatchprobe uid=0 ctx=u:r:magisk:s0
  stage=service late=1 mod=apatchprobe uid=0 ctx=u:r:magisk:s0
  stage=boot-completed late=1 mod=apatchprobe uid=0 ctx=u:r:magisk:s0
  ```
- APD 启动：`/data/adb/apd uid-listener` 常驻（`/proc/<pid>/cmdline`）；`/data/adb/ap/log` 存在。
- 最终：`CHAIN-RESULT=OK daemon=8868 shx=8904 su_ns=ok late_load=ok su=ok module=ok apd=ok log=/data/local/tmp/replay/selc_190606.log`。

备注：本轮前一次尝试（19:03 左右）在 ghostlock 阶段内核重启（exploit 偶发；日志停在 `sched_setattr[NORMAL]`），
主机入口在下一轮重启后重放并成功 —— 这是 `run.sh` 重启重试路径的实际用例。

## 迁移到 root-apatch/manual_replay 后的验证（2026-12-23 19:27）
- 重放迁入 `projects/root-apatch/manual_replay/`（根链 payload 随项目携带；链上源码在 `src/late_load/`），
  `root-debug/artifical_replay_verify/` 已还原为它自己的根链重放（仍可单独跑通，CHAIN-RESULT=OK）。
- `manual_replay/run.sh` 首次尝试遇到 ghostlock 阶段内核重启（与 19:03 同类偶发），重试后通过：
  `CHAIN-RESULT=OK daemon=8917 shx=8950 su_ns=ok late_load=ok su=ok module=ok apd=ok log=/data/local/tmp/replay/selc_192718.log`。
- 测试模块 zip 由 `src/late_load/module/` 现场打包；sctool 源码在 `src/late_load/sctool.c`（二进制在 `manual_replay/pack/sctool`）。
