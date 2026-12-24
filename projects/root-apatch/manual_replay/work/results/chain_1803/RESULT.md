# 2026-12-24 18:03 完整链 root 阶段失败（O3 STABLET / configfs_read_file）

## 现场
- 18:02:44 新 boot 后跑完整 v5.80 链（final env）。
- 链日志 `selc_180243.log` 最后停在：
  `FINM STABLET ok T_new=0xffffff9cdc2dc028 (oldT=0xffffff8028653ca0) Tread=... Twrite=...`
  后面没有 `CHAIN-RESULT`；设备重启。
- AEE：`KE at configfs_read_file+0x50/0x1e8, 18:03:35`。
- pstore：
  - `Unable to handle kernel NULL pointer dereference at virtual address 00000058`
  - `pc : configfs_read_file+0x50/0x1e8`
  - 进程 `ghostlock_v5.80`
  - 随后 `Kernel panic - not syncing: stack-protector: Kernel stack is corrupted`
  - 此时 `Modules linked in` 尚无 kernelpatch（APatch 尚未加载），即错误发生在 **root 链 / O3 STABLET 之后**。

## 步骤与逻辑
- **步骤**：`o3_stabilize_t()`（`KS_STABLE_T`，v5.79/v5.80）把伪造的 fops `T` 复制到 `modprobe_path`，
  再 `fop_move_to(mp)` 把 bridge file 的 `file->f_op` 指向该稳定副本；日志确认到了 `FINM STABLET ok`。
- **直接逻辑错误**：下一次走 bridge 读时调用 `T.read = configfs_read_file`，它从
  `file->private_data` 取 `struct configfs_buffer *buffer`，然后访问 `buffer->...`；
  现场 `NULL + 0x58`，即 **`file->private_data` 为空/不可用**，随后 stack-protector panic。
- **设计缺口（候选根因）**：O3 只把 **T（file_operations）** 稳定化到 `modprobe_path`，
  **没有把 bridge 侧配套的 fake `configfs_buffer`/`private_data`（原 F/B 在 waiter 栈上）一起稳定化**，
  也没有在 `fop_move_to` 前校验/设置 `file->private_data`。因此 f_op 指向稳定 T 后，读路径仍依赖
  旧 waiter 栈上的/可能已失效的 B；这次在 `STABLET ok` 后立即以 `private_data == NULL` 暴露。
- 这解释了为什么 21/21 短测能过但本次 root 链失败：O3 只稳定了 T，没稳定读路径需要的 B/private_data；
  属于 **O3 `KS_STABLE_T` 的 logic 缺口**，不是 APatch。

## 证据
- `selc_180243.log`（链日志，停在 STABLET ok）
- `AEE_line.txt`
- `pstore_ro.txt.gz`（root-only 从 `/sys/fs/pstore` + last_kmsg + dmesg 读取）
- `pstore_crash_excerpt.txt`（configfs/stack-protector 片段）
