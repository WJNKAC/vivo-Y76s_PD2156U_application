# v5.82 boot_id restore 修复验证

## 根因（与 K0/K1 对照一致）

ghostlock 通过 `br_kread_bid()` 借用 `boot_id` 的 `ctl_table.data` 指针读取内核，
每次读都会把 `g_bootid_data` 改成目标地址；原代码到 FIN 才保存 `orig_bid`：

- 首次直接修改 `g_bootid_data` 在 chain 中早于 FIN，且 FIN 附近也有多次 `br_bid*` 调用；
- FIN 的 `orig_bid = *(g_bootid_data)` 取到的是上一次临时目标而不是原始 boot_id data 指针；
- 恢复写回的是错误指针，所以链后 `/proc/sys/kernel/random/boot_id` 读到垃圾值（不同进程甚至不同）。

证据：

- K0 20:29（更早一次 boot）：shell/app boot_id=d223...，节点也是 d223；
- K1 20:33（boot_id=3e315...，节点 3e315）：链开始；K1 20:34 链后 shell 读到 `00c0f022-...`，app 读到 `0000d933-...`，真实节点仍为 3e315；
- 因此 d223 是 K0 20:29 那次 boot 的值，不是 K1 链后的值；K1 链后 shell 与 app 读到的是两个不同的垃圾值。
- K0：boot_id、UUID 节点、app 读到的 boot_id 三者一致（3e315...）；
- K1 v5.80 最小 App：直接 open `/dev/ashmem` EACCES，直接 open UUID 成功（含 ioctl/mmap），但 CursorWindow/SQLite 仍失败；
- 说明节点本身没变、UUID 可用，是 framework 拿不到正确的 boot_id 来构造 UUID 路径，回退到 legacy 被拒。

## v5.82 修复

- 在第一次 `br_kread_bid()` 之前用 `br_kread` 保存原始 `g_bootid_data` 指针；
- 每次 `br_kread_bid()` 结束（含 pread/parse/kwrite 失败路径）恢复该原始指针；
- 不再依赖 FIN 时再读的“orig_bid”。

## 验证结果

- v5.82 root-only 链后：`boot_id` 与真实 UUID 节点后缀一致（c597ca8b-...）；
- 链后 Coolapk 正常启动，pid 存在，无 crash/ashmem AVC；
- 最小 App：direct legacy EACCES、direct UUID success、CursorWindow PASS、SQLite PASS。
- 这与 v5.80 K1（boot_id 垃圾、CursorWindow FAIL、Coolapk crash）形成直接 A/B。

## 说明

- 这是 root 链 boot_id 指针恢复逻辑修复，不是 SELinux policy 修复；
- 未加任何 allow，未修改 policy；O3/长稳仍冻结。
