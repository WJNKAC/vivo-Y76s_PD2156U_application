# 2026-12-24 16:13 意外重启（kernel panic / page-table corruption）分析

## 结论（先看）
- 不是普通重启、不是 O1/O2 的 CFI/misc 失败：**ro.boot.bootreason=kernel_panic**；AEE 新 KE 行为
  `KE at unmap_page_range+0x2c0/0x91c, Thu Dec 24 16:13:38 CST 2026`。
- 直接机理：**用户进程页表被写坏**。pstore 在 16:13 记录 `HeapTaskDaemon` 两次
  `BUG: Bad page map ... pte:e700000000000000 / 94c74e566c445476 pmd:1718e5003`、`Bad rss-counter`；
  数秒后 `netWork_sdk_SQL` 在 `unmap_page_range+0x2c0` 发生 `Unable to handle kernel paging request`
  （`ffffffbf88000020`，`pmd=0`）→ `Oops 96000006` → `exception reboot` / `wdt_arch_reset`。
- 时间线：15:43:38 本机用 v5.80 跑完一次链（`CHAIN-RESULT=OK`，APD late-load 成功，LKM `kernelpatch` 载入，
  `ghostlock_v5.80` root daemon 保留；此后没有再跑链）→ 设备空闲约 30 分钟后，16:13 发生上述 panic。
- 现场：panic 模块列表含 `kernelpatch`；`ghostlock_v5.80` root daemon 在 16:13:01 仍存活；`kernelpatch-lkm`
  持续处理 `su/execve`。**现有证据不能唯一区分是 ghostlock 残留写坏内存，还是 APatch `kernelpatch` LKM 的延迟缺陷**；
  但时间线强关联到链后的内核状态，而不是并发 CFI/misc 事件。
- 重要边界：此前 **21/21** 只覆盖 20s/60s soak，**没有 30min 空闲 soak**；因此“当前实验版本通过”不能外推为
  长稳通过。本次是一次新的长稳失败，需要 O5/长稳阶段处理。

## 关键现场（完整见同目录）
- `AEE_db_history_last.txt`：AEE 行。
- `AEE_ZZ_INTERNAL.txt`：`KE at unmap_page_range+0x2c0/0x91c`。
- `pstore_crash_excerpt.txt`：从 Bad page map 到 wdt reset 的完整片段（86KB）。
- `pstore_ro.txt.gz`：root-only 读出的 `/sys/fs/pstore/console-ramoops` + `/proc/last_kmsg` + dmesg。
- `prev_boot_1507_watchdog_last_kmsg.txt`：旁证；15:07 boot（15:08 曾跑过 v5.80 链）在 15:33 关机路径
  出现 `kwdt_thread`/`wdt_arch_reset`（保存于 15:44 的 `last_kmsg`），日志中同样有 `kernelpatch`。这次
  15:33 是我们在 app-domain 测试前主动发出的 `adb reboot`，所以与 16:13 的自发 panic 不是同一次，但值得一起排查。
- 15:43 链日志：`apatch_start_154338.log`、`apd_logs_154338.log`（链路本身 OK）。
- AEE `db.fatal...KE.dbg` 是加密/编码 dump，当前工具无法解码；结论主要基于 pstore 和 AEE 元数据。

## 判断与待办
1. 立即原因确定：**页表损坏 → unmap_page_range Oops → watchdog reset**；不是 O1 的 `__cfi_check_fail`、
   不是 `misc_open`；pstore 中无这些符号。
2. 归因待隔离：候选为
   - ghostlock 侧：任意写/残留 T/堆栈/堆对象在链后造成静默内存破坏（O2/O3/O4 只降低了窗口，未证明消除）；
   - APatch 侧：`kernelpatch` LKM（P/S/O taint）在其页面/热补丁或 su 路径上的延迟问题；
   - 也不能完全排除设备既有 f2fs/驱动/偶发问题，需对照。
3. 建议的最小隔离实验（不要再只跑 20/60s soak）：
   - A：新 boot 不跑链，空闲 30–60min，记录 pstore；
   - B：只跑 root 链（ghostlock，不载 LKM/不 late-load）空闲 30–60min；
   - C：完整链（ghostlock + APatch LKM）空闲 30–60min，复现 16:13；
   - D：若可，做 APatch LKM-only 对照（或链后受控 unload LKM）以区分 ghostlock vs LKM；
   - 每个分支都用 root 读取 `/sys/fs/pstore`，在下一轮前保存现场；失败即停。
4. 在此之前不要把 v5.80 当作长稳版本；21/21 仍可作为“短 soak 链通过”的证据保留，但验收需增加
   **after-chain 30–60min idle soak**。
5. 当前设备在 16:23 为诊断只跑过 **root-only（无 LKM）** 并读取 pstore；这只能作为 B 的起点，观察时间不足，
   不能据此归因。
