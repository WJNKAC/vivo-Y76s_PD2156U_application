# 2026-12-24 18:26-18:28：移除 LKM 和 /system/bin/su 后酷安仍崩

- 18:26 完整 v5.80 链成功（CHAIN-RESULT=OK，LKM 已加载）。
- 18:27 `su -c "killall -9 apd me.bmax.apatch; rmmod kernelpatch"`：
  - 输出 `rmmod_rc=0`；`lsmod` 无 kernelpatch；`/sys/module/kernelpatch` 不存在；LKM 已移除。
- 此时 `/system/bin/su` 仍存在（310296B，root:shell 0755，日期 2009）；随后删除 `/system/bin/su`，
  `ls /system/bin/su` 已不存在，`su` 命令也不可用。
- 18:27/18:28 两次强制停止并重启酷安，仍崩溃：
  - `CursorWindow: ashmem_create_region() failed errno=13`
  - AVC `app=com.coolapk.market open /dev/ashmem`（Enforcing）。
- 这推翻了“LKM 或 `/system/bin/su` 是充分/必要触发”的简单判断：
  - LKM 已卸载、manager/APD 已杀、`/system/bin/su` 已删，酷安仍崩；
  - 剩下与 clean/root-only 不同的主要是 **APatch late-load 后加载的 SELinux policy（Magisk 1025 + kernel 4）**
    及 APatch 留下的其它状态。
- 尝试重新 `cat stock_live.policy > /sys/fs/selinux/load`：`load_rc=1`（拒绝），未能做 stock policy 对照。
- 结论：触发范围进一步收窄到 **APatch policy 注入后的持久状态/策略** 或 APatch 留下的非 LKM 状态；
  LKM、APatch manager、APD、`/system/bin/su` 单独都不足以解释。
