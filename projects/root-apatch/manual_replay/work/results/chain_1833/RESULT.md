# 2026-12-24 18:33-18:34：LKM、/data/adb、su 均去掉后酷安仍崩

- 18:33 完整 v5.80 链成功（CHAIN-RESULT=OK，LKM 已加载）。
- 尝试在 LKM 存在时 reload stock policy：
  `cat stock.policy > /sys/fs/selinux/load` → `xwrite: Invalid argument`，`load_rc=1`；
  LKM 存在时也拒绝，无法做 policy 对照。
- 随后 kill APatch manager/APD、`mv /data/adb /data/adb.bak`（成功）、`rmmod kernelpatch`（成功）；
  此时 `/system/bin/su` 已不存在（rm_su_rc=1），LKM 不存在。
- force-stop/重启酷安，仍崩溃：AVC `open /dev/ashmem app=com.coolapk.market`，errno=13。
- 这说明即使 LKM 卸载、/data/adb 移走、manager/APD/su 都去除，酷安仍崩；
  剩余差异主要是 APatch late-load 后持久化的 SELinux policy / LKM 对内核的残留修改（若 rmmod 未完全恢复）。
  注意：rmmod 不保证能撤销所有 inline patch/hook，不能仅凭 rmmod 断定 LKM 逻辑完全消失。
