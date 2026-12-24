# O1｜T 生命周期取证（ghostlock v5.74/v5.78）

目标：不改利用逻辑，确认 `T`（伪造 fops）的地址/区域、创建/使用/复用时间、`T.read` 完整 64 位写入与
每次 bridge 使用前后的回读，定位高半清零的时间与路径。

## 1) 工具
- `final/ghostlock_y76s_v5.74.c`（二进制 `ghostlock_v5.74`）：`KS_TDIAG=1` 时启用
  - waiter 侧无锁 ring（`tdiag_ev`，纯用户内存写，避免 waiter syscall 扰动）；
  - logger 线程（独立内核栈）把 ring 写入 selc；事件：stamp image（type1，含 T.read 完整值）、
    waiter syscall（type2：socket/sched_yield/setsockopt/getpid/victimop）、br 操作（type10/11/12/13）、
    探针（type20/22/23）、TREAD-ANOM（type21）、TINFO（type30/31）。
  - `tdiag_probe` 在 BRIDGE0 后、earlyheal 后、WALKORIG 前后用 T 回读 T 窗口；
  - `KS_TDIAG_RB`（新版本已修）对每次 br 操作先做探针。
- `final/ghostlock_y76s_v5.78.c`（`ghostlock_v5.78`）：`KS_TPROBE=1` 时，在 `br_kread` 的 stamp 之后、
  真正 `pread` 之前，用 **T.write + boot_id 通道** 读取 `T.read`（不经过 T.read 本身），异常则记录
  `TREAD-ANOM`。`B.bin_buffer` 临时设为 `g_bootid_data`；gate/偏移取 `T+0x10`，保证 `data[8]` 为
  T.write 低字节（非 0）。

## 2) 地址与区域
基线 `KS_COFF=0x70` 下：
- `C = gw_c() = g_W - 0x70`
- `T = C + 0x30 = g_W - 0x40`
- `T.read = T + 0x10 = g_W - 0x30`；`T.write = T + 0x18`。
`TINFO` 实测（O1 v10，一次成功 boot）：
`g_W=0xffffff802a773ce0 C=0xffffff802a773c70 T=0xffffff802a773ca0 Tread=0xffffff802a773cb0`。
该区域即 waiter 的 **pselect/setsockopt 内核栈窗口**（源码注释：`W`、`T` 都在该窗口；`C=g_W-0xF0` 的旧配置
在基线 `KS_COFF=0x70` 下为 `g_W-0x70`）。`F`（伪造 miscdevice）、`B`（configfs_buffer）也在同窗口/邻近位置。

## 3) 观测结果
### 3.1 写入
- 每次 waiter stamp 的 user image 中 `T.read` 打印为完整 64 位，如 `0xffffff818ef83e00`
  （`configfs_read_file.cfi_jt + slide`）或写模式的 `...3be0`；**没有发现 user 侧只写 32 位或写 0**。
- waiter 在 trigger 后确实还会执行 syscall（按 stamp 顺序）：
  - 首次 stamp：`socket()`（创建 `g_wstamp_sock`）；
  - 每次 stamp：`sched_yield()`（`KS_YIELD=1`）→ `setsockopt(...264)`；
  - base 下 `wtrace`/`getpid`/`victimop` 不执行；`KS_NOSLEEP=1` 使等待循环不调用 `usleep`。
- BRIDGE0 后、earlyheal 后、WALKORIG 前后的 `tdiag_probe`（用 T 回读 T 窗口）均读到完整 T.read/T.write，
  没有在“读回 T 自身”时发现高半为 0（一旦为 0，该探针会直接 CFI；这本身是观测事件）。

### 3.2 失败时的精确目标
所有 CFI 失败（O1/O2/A/B 多次）pstore 均为 `KE at __cfi_check_fail+0x8/0x38`，`lr=__cfi_check+0x5d22c`，
`x1` 为 `configfs_read_file.cfi_jt` 运行地址的 **低 32 位保持不变、高 32 位为 0**。例：
- slide=0x18b0e00000：正确 `0xffffff98ba383e00`，观测 `0x00000000ba383e00`；
- O1 另一 run：`0x0000000019383e00`（同样是 T.read = configfs_read_file），发生于 bridge 读取路径。
这直接证明失败源是 **T.read（伪造 fops 的 read 槽）** 被一个 32 位零写/半字清零，而不是 exit/filp_close。

### 3.3 `KS_TPROBE` 结果
- v15b（mlsave0 + TPROBE，无 heal、无 `KS_TDIAG_RB`）：一次 run 在 uptime 83.49s 仍 CFI，目标仍是
  `configfs_read_file` 高半清零；**没有 TREAD-ANOM**。事后 selc 的最后事件是 waiter stamp 完成
  （`type=11 a=75`），说明 TPROBE 的检查发生在 stamp 之后，而清零发生在 **检查之后、真正 pread 之前**。
- v15（加 `KS_HEAL=1`，最初误把 `KS_TDIAG_RB=0` 当关闭，实际 `getenv` 仍看到非 NULL 而启用了每读探针）：
  2 次均失败（1 次 no-shx、1 次 CFI），不是有效的 TPROBE 对照；修正为 `unset KS_TDIAG_RB` 后进 v15b。
- 结论：T.read 的高半清零是 **异步的**（在 stamp 与最后一次读之间，任何 user 侧 T 写入之后都可能发生）；
  不是“stamp 没写对”。这与 waiter 内核栈被后续内核活动（预占/EL0-return 陷阱/中断/栈复用）覆盖的模型一致；
  但尚未在指令级抓到具体写入点（没有内核探针/LKM 前无法直接写栈监视）。

## 4) 对 O3 的输入
- 单纯在每次读前修补 T.read（`KS_TREPAIR`）只能把窗口压到“修补→pread”，**不能消除**异步清零；
  O1 TPROBE 已在检查后仍发生 CFI，说明 repair 不足以作为最终方案（TREPAIR 只作过 1 次成功 prelim）。
- 必须让 bridge 的 `f_op` **不再指向 waiter 栈上的 T**（或彻底不依赖该间接调用）。O3 据此选择
  `KS_STABLE_T`：BRIDGE0 open 后把 fops 复制到稳定内核数据区（`modprobe_path` 的 0x90 字节窗口），
  将 `file->f_op` 改指向稳定副本；T 不再受 waiter 栈复用影响。详见 `O3_RESULTS.md`。

## 5) 局限
- 未直接抓到“谁在什么时候写 C+0x44”；结论是基于“目标低 32 位=T.read、高 32 位=0 + TPROBE 检查后仍失败 +
  失败均在 bridge 读取”的高置信推断，不是硬件/内核写监视的绝对证明。
- `KS_TDIAG_RB`/`KS_TPROBE` 会引入额外桥操作，只用于诊断，不进入验收组。
