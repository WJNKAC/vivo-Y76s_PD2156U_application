
> **2026-12-24 19:39 O3 探针结论**：v5.81d 探针显示 O3 前后 `file->private_data` 都是 F（非空），
> f_op 正确切到 stable T；`B` 是每次 `br_stamp()` 动态重建的，直接复制 B/private_data 到固定区会破坏
> 后续 bridge target 更新。原“复制 B/private_data”修复与 stamp 机制冲突，尚未实施。


> **2026-12-24 18:03 回归（O3）**：完整 v5.80 链在 root 阶段、`FINM STABLET ok` 之后
> `configfs_read_file+0x50` 空指针（`file->private_data`/fake configfs_buffer 为空）并
> stack-protector panic；未到 APatch。O3 只稳定了 T（file_operations），未稳定配套的 B/private_data。
> 见 `work/results/chain_1803/RESULT.md`；此前的 O3 18/18 仅代表短测，不代表该逻辑完备。

# O3｜T 生命周期处理（ghostlock v5.76/v5.79）

目标：O1 证明 T.read 高半会被异步清零后，让 bridge 的 `f_op` 不依赖 waiter 栈上的 T；并明确建立/使用/撤销与引用。

## 1) 选择
- **首选：稳定内核数据区（`KS_STABLE_T=1`）**
  - 在 BRIDGE0 open 后立即：
    1. 从 `modprobe_path` 地址（backup 链接地址 `0xffffff800a4dc028 + slide`）读原 0x90 字节；
       Android 运行时原值为空串；保存原始内容；
    2. 读当前栈上 T 的 0x90 字节，显式置 `T.owner=0`、`T.llseek=0`（同时使覆盖期间的
       `modprobe_path` 为空串，避免误触发 modprobe）、`T.read=configfs_read_file.cfi_jt+slide`、
       `T.write=configfs_write_bin_file.cfi_jt+slide`；
    3. 把稳定 T 写入 `modprobe_path` 区域；
    4. 通过 fd 表找到 bridge `file`，写 `file->f_op = 稳定 T`（`FINM FMOVE`）；
    5. 之后所有 bridge 读/写由稳定 T 发起；waiter 的 stamp 仍写栈窗口，但 file 不再引用栈上 T。
  - **撤销**：`fop_null_surgery` 识别 `g_stable_T`，在把 `file->f_op` 改为 `null_fops` 后（此时已不能用桥），
    通过 root 写 `/proc/sys/kernel/modprobe` 恢复原内容（原为空串时写 `\n` 清空）；随后 `g_stable_T=0`。
    `FOPNULLDBG isT=1` 已实测；恢复后读回 `modprobe` 为空；设备查询 `cat /proc/sys/kernel/modprobe` 为空。
  - **引用/关闭检查**：fopnull 之前 `file->f_op` 指向稳定 T；之后改 null_fops，T 不再被任何文件引用；
    `FOPNULL_PREINSTALL` 在后续阶段执行；bridge fd 的关闭路径不再调用 T。若在 fopnull 前异常退出仍有风险，
    验收失败按 ROOT-UNSAFE 处理（不进入 late）。
  - 备选实现（v5.76 早期）恢复时因原值为空写 0 字节，留下 T 在 modprobe_path；v5.79 修正为 `len==0` 时写 `\n` 并读回校验。
- **不作为最终：`KS_TREPAIR`（v5.77，每次 pread 前通过 T.write 写回 T.read）**
  - 1 次 prelim OK；但 O1 TPROBE 显示清零可发生在检查之后、pread 之前，修补不能消除异步窗口，故只保留为诊断/备选。

## 2) 结果（初步）
- `v14_stablet_fasthead`（v5.76）+ `v17_stablet2_fasthead`（v5.79）：各 1/1 OK（SOAK=20），
  M1/M2/soak、late 全过，0 CFI/0 misc；修正后日志：
  `FMOVE ... fop=... -> modprobe+slide w=8`、
  `STABLET ok Tread=...3e00 Twrite=...0cc8`、
  `FASTHEAD steps=14 ... ok=1`、`FOPNULLDBG ... isT=1`、
  `STABLET restore modprobe len=0 w=1`、`modprobe readback='\n'`（空）。
- O3 最终验收使用 v5.79 + `KS_FASTHEAD=1` + `KS_STABLE_T=1`（`ghost_env.final.sh`）：
  - `v17_stablet2_fasthead_r1` 1/1 + `v17_stablet2_fasthead` 17/17 = **18/18 OK**；全部
    M1/M2/soak(20s)/late OK、**0 CFI、0 misc、0 unsafe、0 other**；每轮 md5 记录一致。
  - 这 18 次与 O2-only 的 11/12 对比，说明稳定 T 修复了“open 后 T.read 被 waiter 栈复用清零”的 CFI 类；
    O2-only 那 1 次是 open 前 forge 窗口的 misc_open CFI，属于 O4 窗口问题（见 O2_RESULTS/O4）。
  - O4 最终组合 v5.80（追加 KS_FASTOPEN/去 SNAP/FDS）另 **21/21**（`v18_fastopen_r1` + `v18_fastopen_b17` +
    `v18_fastopen` soak60 3 次）；这是 `ghost_env.final.sh` 当前指向的版本。
- TREPAIR：`v13_trepair_fasthead` 1/1 OK；但不作为最终（O1 TPROBE 证明读前修补仍有检查后→pread 窗口）。

## 3) 边界
- 稳定 T 仅解决 **T.read/T.write 所在 fops 指针** 被栈复用清零的问题；B/private_data 仍在 waiter 栈窗口，
  恢复头/读目标字段仍由 stamp 写入。若后续观察到 B 字段被异步破坏导致读错，需继续把 B 迁移（本轮到目前未观察到）。
- `modprobe_path` 作为稳定缓冲区是临时借用；覆盖期间设为空串、fopnull 后立即恢复（原为空则清空）。
  若未来内核/ROM 的 `/proc/sys/kernel/modprobe` 不可写，需要换用其他稳定内核缓冲区。
- 若进程在 fopnull 前异常退出，modprobe_path 可能残留空串/稳定 T；这是需要 harness ROOT-UNSAFE 与后续清理兜底的已知边界。
