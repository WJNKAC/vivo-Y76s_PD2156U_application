# O2｜去掉 41 次桥读恢复（ghostlock v5.75）

目标：不靠 WALKORIG（41 节点桥读）/REBUILD2 重建 misc_list，而是在 BRIDGE0 open 后立即用已知/可推导的
原始 head.next 恢复，并跳过所有遍历/重建/坏的 save-restore。

## 1) 发现与修正
- 原以为原始首节点是 uhid（`0xffffff800a610c90`）；实测不对。WALKDBG 从 ion 沿 prev 走出的原始链尾部是：
  `... usb_accessory → mtp_usb → wlan → head`，**首节点是动态的 wlan**（地址随 boot 变化），uhid 位于链中间，
  `uhid.prev=ashmem`。因此不能写死 uhid，也不能改 `uhid.prev`。
- 最终算法（`KS_FASTHEAD=1`，在 BRIDGE0 open 后立即执行，早于 earlyheal/preload/printf）：
  1. 从 `uhid` 节点（`g_uhid_slot+8`）沿 `list.prev` 最多 32 步，找到 `prev==&misc_list` 的节点（通常 14 步）＝原始首节点；
  2. 只写 `head.next = first`，**不改 head.prev、不改 uhid.prev**；
  3. 回读校验：`head.next==first`、`first.prev==head`、`head.prev` 有效且 `tail.next==head`；
  4. 成功后 `unsetenv` 关闭 `KS_UNLINKF`、`KS_WALKORIG`、`KS_REBUILD2`、`KS_HEAL`、`KS_HEAL2`、`KS_FIXLIST`、
     `KS_REBUILDLIST`、`KS_HEALHEAD`、`KS_MLSAVE`、`KS_MLRESTORE_EARLY`、`KS_MLRESTORE`、`KS_MLSAVE3`、`KS_MLRESTORE3`。
    （注意：源码里部分开关只做 `getenv()` 判断，写 `KEY=0` 仍为真，必须 `unsetenv`；这是初版失败的原因。）
- 反例/修正记录：
  - 第一版写 `head.next=uhid` 并修 `uhid.prev=head`，把链切成 33 节点，M1 报 `proc-count=33`；纠正为“不动 uhid.prev”。
  - 第二版 `KS_FASTHEAD_VERIFY=1` 时只加了 `setenv("KS_FIXLIST","0")` 等，`REBUILDLIST` 仍执行并把 head 改成
    `head↔uhid`，M1 报 `proc-count=1`；改为 `unsetenv` 后正常。
  - 以上初版失败均在 `v11/v12_fasthead_skip` 及早期试次中保留/已清理；不计入 O2 成功统计。

## 2) 结果
- O2-only（`unset KS_MLSAVE KS_MLRESTORE_EARLY; GHOST_BIN=ghostlock_v5.75; KS_FASTHEAD=1`）：
  - `v12_fasthead_skip_r1`：1/1 OK（SOAK=20）
  - `v12_fasthead_skip_b4`：4/4 OK（SOAK=20）
  - `v12_fasthead_skip` 追加 7 次：6 OK + **1 ROOT-UNSAFE**（forge 窗口：在 BRIDGE0 open 之前，其他进程
    `misc_open` 踩到伪造 F/T；pstore `__cfi_check_fail+0x30`、`misc_open+0x18c`，ghostlock 停在
    `TRIGGER/sched_setattr`，AEE CFI/misc_open）。因此 O2-only 合计 **11/12 OK，1 次 ROOT-UNSAFE**；
    说明 O2 的 fasthead 只能消除“恢复后”的窗口，**open 前的 50ms/诊断窗口仍需 O4**，且 T 的栈生命周期需 O3。
  - 成功 run 每个都 FASTHEAD steps=14、ok=1，之后日志中没有 WALKORIG/REBUILD2/heal/UNLINKF；M1/M2 41 项通过。
  - 另有 O2+O3 组合 18/18；O2+O3+O4 组合 18/18（`ghost_env.final.sh` v5.80），见 O3/O4 与 AB_RESULTS。
- 效果：不再做 `WALKORIG` 41 节点桥读 + `REBUILD2` 链接写；head 在 open 后约 14+几次桥读内恢复，窗口后移/缩短；
  M1（root 后）与 M2（late 后）的 41 项均通过，说明恢复结果与原始链表一致。

## 3) 当前残余
- 恢复仍需要从 uhid.prev 做 14 步小遍历；虽远小于 41，但仍是桥读。后续如要再缩短，可缓存/推导动态 wlan 节点，
  但必须保持“原 head 语义不变”，不能在证据不足时写死。
- fasthead 成功才跳过遍历；校验不通过会自动回退到原有 WALKORIG/REBUILD2 路径（代码保留）。
