# 第一轮 K0/K1 结果 + v5.82 根因确认

## K0（clean boot，无链）
- 初始 boot_id: `3e315176-45f4-494c-8951-71efc22ed37f`
- `/dev/ashmem` 与 `/dev/ashmem3e315...` 都存在，均 10:107，标签分别为 ashmem_device / ashmem_libcutils_device；
- Coolapk: **OK**（pid 存在，无 crash/ashmem AVC）；
- 最小 App: direct legacy open = **EACCES(13)**；direct UUID open/ioctl/mmap = **成功**；CursorWindow/SQLite = **PASS**；
- App 读到的 boot_id 与 shell、UUID 节点后缀一致。

## K1（v5.80 root-only，无 APatch/LKM）
- 链后 `/dev/ashmem` 与真实 UUID 节点仍存在且可被 App 直接打开；
- 但 boot_id 已坏：shell 读到 `d223...`，App 读到 `0000d933-...`，真实 UUID 节点仍是 `d223...`；
- Coolapk: **ASHMEM-LEGACY-DENIED**（CursorWindow error -13，AVC open /dev/ashmem）；
- 最小 App: direct legacy = EACCES；direct UUID = 成功（open/ioctl/mmap）；CursorWindow/SQLite = **FAIL(error -13)**。

## v5.82 修复验证（root-only）
- 修复 `br_kread_bid()`：首次覆盖 `g_bootid_data` 前保存原指针，每次读取结束（含失败路径）恢复；
- 链后 boot_id 与 UUID 节点后缀一致（`c597...`）；
- Coolapk 正常启动（pid 9048，无 crash/AVC）；
- 最小 App: legacy EACCES、UUID 成功、CursorWindow PASS、SQLite PASS。

## 结论
- 直接失败调用：`open("/dev/ashmem")` → EACCES；Java 侧表现为 `CursorWindow.nativeCreate` 返回 error -13 / `CursorWindowAllocationException`；
- 触发逻辑：GhostLock 的 `br_kread_bid()` 修改 `boot_id ctl_table.data` 后，原指针没有在第一次修改前保存，FIN 才“保存”的 `orig_bid` 实际是临时目标地址，恢复错误；
- 结果：`/proc/sys/kernel/random/boot_id` 读出垃圾，framework 无法构造真实 `/dev/ashmem<boot_id>`，回退到 `/dev/ashmem`，被 stock policy 拒绝；
- 不是 node 缺失，不是 policy 规则差异，不是 APatch。


## 读取时刻更正
- d223 属于 K0 20:29 那次 boot；K0 20:32 已重启为 3e315；K1 20:33 链 start=3e315；K1 20:34 链后 shell=00c0，app=0000d933，节点=3e315。
- K1 链后 shell 与 app 都读到垃圾值，不是 shell 读到真实值。
