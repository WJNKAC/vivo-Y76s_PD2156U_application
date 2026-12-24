# 启动链完成后手动触发 misc 列表遍历（2026-12-24 16:38-16:39）

- 新 boot 后用 final env 跑完整链：`CHAIN-RESULT=OK`，`LATE-LOAD/SU/MODULE/APD=OK`，
  `ghostlock_v5.80` root daemon 保留，`kernelpatch` LKM 已加载。
- 链完成后立即手动触发列表遍历（host helper `work/post_chain_traverse.sh`，通过官方 `su`）：
  - `cat /proc/misc`：**41 项**，md5 `ab8746dcfdc9ded2e73b08617345b536`；
  - `misc_check.sh --mode m2`：`MISC-LIST=OK(count=41,proc==sysfs==golden)`，
    `PROBE=OK /dev/ashmem /dev/ion /dev/uhid /dev/alarm`，`MISC-CHECK=OK`。
- 结果：**链后立即做一次 misc 列表遍历没有出错，也没有复现 Oops/重启**。
  列表遍历此刻是干净的；16:13 的 `unmap_page_range` 页表损坏不是“链后列表已坏”的即时表现。
- 调试注意：late 后通过 `su_ns -c` 跑 `misc_check` 会因 SELinux enforcing/shell 域临时文件权限
  得到 `can't create temporary file ...` / `MISC-CHECK=FAIL(proc-count=0)`，**这不代表列表损坏**；
  post-late 必须用官方 `su -c`（magisk 域），见 `misc_check_m2_su_ns_failure.log`。
- 仍待做：把遍历放到 30min 空闲后重试，并做无链/ghostlock-only/LKM 对照；本结果只排除
  “链完成后立即遍历即坏”。
