# 2026-12-24 18:37-18:38 clean vs full-chain 属性/挂载差异

- `getprop` diff：只有 `cache_key.is_compat_change_enabled`、`init.svc.aee.log-1-1`、`init.svc.mdnsd`、`sys.vivo.cellnetwork.rtt` 等系统/时间状态变化；
  **没有** APatch/root/ashmem/`sys.use_memfd` 等属性变化（`sys.use_memfd` 两边都是 false）。
- `/proc/mounts` diff：只新增 ghostlock 自己的 overlay：
  `overlay /data/local/tmp/replay/mnt_183728 ...`（root-only 也有该 overlay，仍正常）。
- 当前 full chain 后酷安仍崩溃（ashmem AVC）。
- 因此 **属性变化**与 **APatch mount** 不是 app 崩溃的解释；剩余差异仍是 post policy / LKM 内核残留。
