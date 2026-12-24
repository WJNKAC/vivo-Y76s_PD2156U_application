# 2026-12-24 16:13 意外重启摘要

这次不是普通重启，也不是 O1/O2 的 CFI/misc：

- `ro.boot.bootreason=kernel_panic`；AEE：`KE at unmap_page_range+0x2c0/0x91c`（16:13:38）。
- pstore：16:13 进程退出时页表已损坏——`HeapTaskDaemon` 出现
  `BUG: Bad page map`（`pte:e700000000000000`、`94c74e566c445476`，`pmd:1718e5003`）和
  `Bad rss-counter`；随后 `netWork_sdk_SQL` 在 `unmap_page_range+0x2c0` 发生内核缺页 Oops
  （`ffffffbf88000020`，`pmd=0`），最终 `exception reboot`/watchdog reset。
- 时间线：15:43:38 本机跑完 v5.80 链（`CHAIN-RESULT=OK`，APD late-load 成功，`kernelpatch` LKM 已载入，
  `ghostlock_v5.80` root daemon 保留）；之后未再跑链，约 30 分钟后 16:13 发生 panic。
- 现场 `Modules linked in` 含 `kernelpatch`；16:13:01 `ghostlock_v5.80` 仍存活。可确定是链后内核状态中的
  **页表/内存破坏**，但现有证据还不能区分 ghostlock 残留 vs APatch `kernelpatch` LKM 的延迟缺陷。
- 此前 21/21 仅覆盖 20s/60s soak，未覆盖 30min 空闲，因此不能视为长稳通过。

完整证据和分析：[work/results/reboot_1613/RESULT.md](../work/results/reboot_1613/RESULT.md)


补充：链完成后立即手动触发 `misc` 列表遍历（`/proc/misc` + `misc_check --mode m2`，官方 `su`）
已测试通过（41 项、四个 misc 设备 open OK），未复现 Oops；见
`work/results/post_chain_traverse/RESULT.md`。30min 空闲后的遍历/对照仍待做。


另：2026-12-24 16:43 打开酷安崩溃是另一类问题（链后 app `/dev/ashmem` SELinux 被拒），
见 [COOLAPK_ASHMEM.md](COOLAPK_ASHMEM.md)，不要与本次页表 panic 混淆。
