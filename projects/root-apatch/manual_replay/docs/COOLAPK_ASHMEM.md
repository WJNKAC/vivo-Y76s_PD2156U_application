# 打开酷安崩溃（all-app ashmem SELinux 拒绝）

2026-12-24 16:43，在 v5.80 完整链（APatch late-load/LKM）后打开酷安崩溃：

- 酷安/图库/车联网/输入法均报
  `CursorWindowAllocationException ... error -13`；logcat：
  `CursorWindow: ashmem_create_region() failed: errno=13`。
- AVC：`untrusted_app`/`system_app`/`platform_app` 被拒 `open /dev/ashmem`
  （`tcontext=u:object_r:ashmem_device`，enforcing）。链后连 `me.bmax.apatch` 自己也被拒。
- 干净 boot（无 LKM/无链，Enforcing）启动酷安正常，无 ashmem AVC；root-only + setenforce 1（无 APatch LKM）也正常。
  完整链（含 APatch late-load/LKM）后崩溃，因此触发与 APatch LKM 相关，不是酷安自身，也不是 DB 损坏。
- **但 policy 对比已排除“注入规则删掉 app 的 ashmem allow”这一解释**：stock 与 post 的 app/ashmem 规则完全相同，
  post 是 stock 的纯超集（+1029，removed 0）；stock 本来就没有 `untrusted_app` 的 `/dev/ashmem` open allow。
  见 [SELINUX_POLICY_DIFF.md](SELINUX_POLICY_DIFF.md)。
- 因此修复不应简单归咎于 policy 规则；需继续定位 APatch LKM 的运行时行为（AVC/`avc_policy`/memfd fallback 等）。
  临时 `setenforce 0` 或给 app 追加 ashmem allow 只能验证/绕过，不是根因修复；链后需增加 app smoke test。

完整证据与日志：[work/results/coolapk_crash/RESULT.md](../work/results/coolapk_crash/RESULT.md)
