
## 根因确认（2026-12-24 20:37，v5.82 修复）

- GhostLock `br_kread_bid()` 通过改写 `boot_id` ctl_table.data 指针读内核；
- 原代码首次改写前没有保存原指针，FIN 时的 `orig_bid` 是上一次临时目标而不是原始地址，恢复后 boot_id 读出垃圾；
- K0 20:29 boot 的 app/shell/UUID 节点后缀一致（d223...）；K0 20:32 重启后为 3e315...；
  K1 20:34 链后 shell 读到 00c0f022...，app 读到 0000d933...，真实节点仍为 3e315...（不是 shell 读到真实值）；
- framework 无法构造真实 `/dev/ashmem<boot_id>`，回退 `/dev/ashmem`，被 stock policy 拒；
- v5.82 保存并在每次 `br_kread_bid()` 后恢复原指针后，boot_id 与节点一致、Coolapk 正常、CursorWindow PASS；
- 这不是 policy 修复，也不是 O3；详见 `work/results/ashmem_path/r01_RESULT.md` 与 `fix_v582/RESULT.md`。


# 打开酷安崩溃（all-app ashmem SELinux 拒绝）

2026-12-24 16:43，在 v5.80 完整链（APatch late-load/LKM）后打开酷安崩溃：

- 酷安/图库/车联网/输入法均报
  `CursorWindowAllocationException ... error -13`；logcat：
  `CursorWindow: ashmem_create_region() failed: errno=13`。
- AVC：`untrusted_app`/`system_app`/`platform_app` 被拒 `open /dev/ashmem`
  （`tcontext=u:object_r:ashmem_device`，enforcing）。链后连 `me.bmax.apatch` 自己也被拒。
- 干净 boot（无 LKM/无链，Enforcing）启动酷安正常，无 ashmem AVC；但 **root-only + setenforce 1
  （无 APatch LKM）并且 force-stop/重启酷安** 后也崩溃（ashmem AVC）。所以触发根在 **root/ghostlock 状态**，
  不是必须依赖 APatch LKM。之前 root-only “正常”是旧进程未重启，已作废。
- **但 policy 对比已排除“注入规则删掉 app 的 ashmem allow”这一解释**：stock 与 post 的 app/ashmem 规则完全相同，
  post 是 stock 的纯超集（+1029，removed 0）；stock 本来就没有 `untrusted_app` 的 `/dev/ashmem` open allow。
  见 [SELINUX_POLICY_DIFF.md](SELINUX_POLICY_DIFF.md)。
- 因此修复**不能归咎于 APatch 注入 policy**；root-only（无 APatch/LKM）新进程也复现。需要继续查
  root/ghostlock 后 app 路径选择（例如 `/dev/ashmem` vs `/dev/ashmem<uuid>`/`ashmem_libcutils_device`）与
  SELinux/节点状态；临时 `setenforce 0` 或追加 allow 只能验证/绕过。链后需增加 app smoke test。

完整证据与日志：[work/results/coolapk_crash/RESULT.md](../work/results/coolapk_crash/RESULT.md)


补充：root-only 复现为**间歇性**（17:46/17:52 崩，17:58 连续 5 次正常；见 `work/results/coolapk_crash/ROOTONLY_5X.md`）。
baseline v5.73 / v5.79 root-only 在到达 app 前分别 panic（CFI / misc_open）；当前仍需锁定可重复条件与步骤。


补充（18:23）：杀掉 APatch manager 与 APD 后，LKM 仍加载，酷安仍崩；触发剩下 LKM 及其运行时状态。


补充（18:25）：直接 root-only insmod kernelpatch.ko 被 SELinux 拒绝（Operation not permitted），
暂时无法建立“LKM-only + stock policy”对照；LKM 与 APatch policy 注入仍耦合。


补充（18:28）：卸载 LKM、杀掉 manager/APD、删除 `/system/bin/su` 后酷安仍崩；
剩余差异主要是 APatch late-load 后的 SELinux policy 持久状态/APatch 残留。重新加载 stock policy 被拒（load_rc=1）。


补充（18:34）：LKM 卸载、/data/adb 移走、manager/APD/su 去除后酷安仍崩；剩余差异是 post policy 持久状态/LKM 内核残留（rmmod 不保证撤销所有 hook）。stock policy 在 LKM 存在时 reload 也失败（xwrite Invalid argument）。


补充（18:38）：clean vs full-chain 的 getprop / mounts diff 只见系统状态和 ghostlock overlay，
没有 APatch/root/ashmem 属性或 APatch mount 变化，属性/挂载解释被排除。


补充（18:40）：`load_policy` 也未能替换现有 post policy（policy 仍 979398 字节）；
`setprop sys.use_memfd true` 未生效（仍 false）。

补充（18:42）：尝试用 tracefs 的 syscall openat 事件观察 app 路径，但设备 tracefs 没有
syscalls/sys_enter_openat 事件；`runcon u:r:untrusted_app:s0` 也被拒绝（Permission denied），
无法直接在 untrusted_app 域测试 `/dev/ashmem<uuid>` 与 `/dev/ashmem` 的 open 差异。


补充（19:11）：clean boot 后仅跑 v5.80 root-only 链、无任何额外设置，链后 SELinux 已是 Enforcing，酷安仍崩溃；clean 同条件正常。说明 root-only 链本身足可触发（间歇）。


### 同类原语审计
- `br_kread_bid` 是 final 环境唯一使用的 `boot_id` proc 指针读原语；v5.82 已做到首次写前保存、每次读后恢复（含 kwrite/pread/parse 失败路径），幂等。
- 仍待补强：恢复写返回值检查、FIN 改用 `g_bootid_orig`、禁用/审计可选 `KS_READ2`/`KS_BOOTID_DATA` 直接写 `g_bootid_data` 的路径。详见 `work/results/ashmem_path/AUDIT.md`。


### 完整 root-APatch 链最终验证（v5.82）
- `run_chain.sh` 完整链：`CHAIN-RESULT=OK`、APatch LKM 已加载、su 为 `u:r:magisk`，boot_id 与 UUID 节点一致；
- 酷安正常启动（pid 9942），无 crash/ashmem AVC；最小 App CursorWindow/SQLite PASS。
- 详见 `work/results/ashmem_path/full_chain_v582/RESULT.md`。
