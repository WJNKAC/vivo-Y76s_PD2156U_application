# 打开酷安崩溃（all-app ashmem SELinux 拒绝）

2026-12-24 16:43，在 v5.80 完整链（APatch late-load/LKM）后打开酷安崩溃：

- 酷安/图库/车联网/输入法均报
  `CursorWindowAllocationException ... error -13`；logcat：
  `CursorWindow: ashmem_create_region() failed: errno=13`。
- AVC：`untrusted_app`/`system_app`/`platform_app` 被拒 `open /dev/ashmem`
  （`tcontext=u:object_r:ashmem_device`，enforcing）。链后连 `me.bmax.apatch` 自己也被拒。
- 干净 boot（无 LKM/无链，Enforcing）启动酷安正常，无 ashmem AVC；所以是**链后 APatch/LKM 的
  SELinux policy 状态**问题，不是酷安自身，也不是 DB 损坏。
- 修复方向：保证 APatch 注入/加载的 policy 保留原厂 app 域对 `ashmem_device:chr_file` 的 allow；
  临时可用 `setenforce 0` 或 `magiskpolicy --live` 追加 allow 验证。链后需增加 app smoke test。

完整证据与日志：[work/results/coolapk_crash/RESULT.md](../work/results/coolapk_crash/RESULT.md)
