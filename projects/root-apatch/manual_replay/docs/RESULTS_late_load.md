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
主机入口在下一轮重启后重放并成功 —— 这是 `work/run.sh` 重启重试路径的实际用例。

## 迁移到 root-apatch/manual_replay 后的验证（2026-12-23 19:27）
- 重放迁入 `projects/root-apatch/manual_replay/`（根链 payload 随项目携带；链上源码在 `src/late_load/`），
  `root-debug/artifical_replay_verify/` 已还原为它自己的根链重放（仍可单独跑通，CHAIN-RESULT=OK）。
- `manual_replay/work/run.sh` 首次尝试遇到 ghostlock 阶段内核重启（与 19:03 同类偶发），重试后通过：
  `CHAIN-RESULT=OK daemon=8917 shx=8950 su_ns=ok late_load=ok su=ok module=ok apd=ok log=/data/local/tmp/replay/selc_192718.log`。
- 测试模块 zip 由 `src/late_load/module/` 现场打包；sctool 源码在 `src/late_load/sctool.c`（二进制在 `manual_replay/pack/sctool`）。

## 跨重启授权持久化（2026-12-23）
- 重启前：在超级用户页开启 DeepSeek（com.deepseek.chat，uid 10237）→ dmesg `allow uid 10237 -> 0 (sctx u:r:magisk:s0) rc=0`；
  `/data/adb/ap/package_config` 写入 `com.deepseek.chat,0,1,10237,0,u:r:magisk:s0`。
- 重启（不清理 `/data/adb`）→ 只重放根链 + `apd late-load`（`persist_chain.sh`）：
  dmesg `loading package_config, size: 78`、`allow uid 10237 -> 0 (sctx u:r:magisk:s0) rc=0`、
  `package_config loaded: 1 entries, skipped: 0`、`su path reset to /system/bin/su`；
  `su -c id` → uid=0/magisk；管理器「超级用户」页 DeepSeek 仍为开启（`UID 10237 → 0`、`u:r:magisk:s0`）。
- 结论：**授权信息跨重启保存**（落盘 `/data/adb/ap/package_config`，LKM init 自动加载）；Shell 的默认授权来自 LKM 默认 allowlist。
- 备注：该模式刻意不清理 `/data/adb`，与标准 `work/run.sh` 的 clean 环境测试互不影响。


## 取消自建 su + 单入口 apatch_start（2026-12-23）
- 重放 pack 删除 `su`/`busybox`，ghostlock 去掉 `KS_PROD=1`（不再创建 `/product/bin` 覆盖层）；root 命令桥改为
  `/data/local/tmp/su_ns`。实测 `/product/bin` 仅剩原始 `dmabuf_dump`（无 su/su_ns/busybox），`command -v su`=`/system/bin/su`。
- APatch 侧合并为**单入口** `pack/apatch_start.sh`（默认 clean；`--keep` 不删 `/data/adb`）：APD 安装 → 官方
  `apd late-load --module ... --package-name apd-no-manager` → LKM 出现即 supercall 设 `su_path` → 等 Enforcing →
  `su -c` 装官方 busybox。管理器由 driver（`run_chain.sh`/`persist_chain.sh`，uid2000）在 APD 阶段/模块完成后启动。
- 验证：`work/run.sh` 新 boot attempt 1：`CHAIN-RESULT=OK ... late_load=ok su=ok module=ok apd=ok`
  （`selc_211154.log`，`manager start: pid=9355 ok=1`）；管理器超级用户页首次打开即加载、开关可用。
- 验证 `--keep`：重启后跑 `persist_chain.sh`（不删 `/data/adb`）：`APATCH-START=OK mode=keep`、su uid=0/magisk、
  manager 启动，`PERSIST-CHAIN=OK`（该轮为 clean boot 无 package_config，此前一轮已验证 DeepSeek 授权跨重启保存）。
