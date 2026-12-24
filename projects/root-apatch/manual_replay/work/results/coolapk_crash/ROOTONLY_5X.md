# root-only 新进程重复启动（2026-12-24 17:58）

- 设备：root-only（ghostlock final，**no APatch/LKM**），Enforcing，`/data/local/tmp/su_ns` 可用；
  启动前 `am force-stop com.coolapk.market`，每次重新 monkey 启动，等待 5s。
- 结果：连续 **5/5** 启动成功：`pidof` 有进程，`crash=0`，`ashmem_create_region errno=13 =0`；
  随后再做一次 `setenforce 1` + force-stop/重启也成功。
- 与 17:46/17:52 的两次 root-only 崩溃（ashmem AVC）矛盾：**root-only 下该崩似乎是间歇性的**，
  不是稳定复现；因此不能把它简单归为“root 必然触发”。
- 对照 history：
  - full chain 15:43/16:38 后多次（16:43）酷安崩溃；
  - root-only 17:46、17:52 两次崩溃；
  - root-only 17:58 连续 5 次正常；
  - baseline v5.73 root-only 17:56：`__cfi_check_fail` panic（未到 app）；
  - v5.79 root-only 17:57：`misc_open` panic（未到 app）。
- 结论：错误步骤仍未完全锁定；policy 注入已排除；root/ghostlock 是候选触发域，但重复性不一致。
  下一步必须做可重复的出现条件（app 数据/节点/时序）实验，不能用单次 root-only 对照判定。
