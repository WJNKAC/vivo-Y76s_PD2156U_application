# APatch late-load 链失败取证与重跑（2026-12-23 22:41–23:16）

针对上一轮统计遗留的两类问题补齐取证并重跑：
- ROOT-FAIL：保留 slide / 阶段 / w·stamp / 对象状态，失败后**立即**抓 pstore（≈last_kmsg）、AEE（`db_history` 新增行 + `db.fatal.*.KE` 元数据与 dbg）、完整 ghostlock `selc_*.log`/trace；
- APatch no-result：用增强后的 `work/stats.sh` 重跑，记录 ko md5、模块加载（`finit_module/init_module` 可见证据）、KP ready/supercall、APD 日志、`/data/adb/ap/log`、manager/APD 连接、是否重启。
基线 tag `apatch-late-load-baseline-20261223` 未被改动。

## 1) 本次工具改动
- `clean_push.sh`：打印并下发 `push_info.txt`（ko md5/sha256/size、apd/busybox sha256、APK 路径），设备端 `md5sum` 校验；目标 `kernelpatch.ko`：size=2276624、md5=`ca332fc1e00d4818244eb2cb4419b28f`、sha256=`0429287f57446ae23812c8e7d4571d6da2aa4d8acd6ad4a23294e1b3d74b5684`（与基线一致）。
- `apatch_start.sh`：`/data/local/tmp/replay/apatch_start.log`（0644）逐步记录 boot_id/uptime/date/bootreason、ko md5/sha/size + `push_info`、APD 版本、late-load 前后的 dmesg/APatchD、LKM 出现轮询、模块加载 dmesg 行、`sctool` HELLO 与 reset RC、Enforcing、busybox；LKM 未出现时额外跑同步 `apd insmod` 探针并记录 rc；失败时 dump dmesg/APatchD/`/data/adb/ap/log`/ps；enforcing 后通过 `su` 取 dmesg 与 ap 日志（root shell 下 `su` 在 Y76s 不可用的限制见 §3）。
- `run_chain.sh`：记录起始 boot_id/uptime、slide；`su` 可用后把 `/proc/last_kmsg` 存为 `last_kmsg_<TS>.txt`（262206B）；末尾记录 uptime、manager/`apd uid-listener` 进程与 `logcat`（SuperUserVM/Unable to connect/RootServices/APatchD）并把 `/data/adb/ap/log` 尾部 + dmesg KP 行 + APatchD 写到 `/data/local/tmp/replay/apd_logs_<TS>.txt`（0644）。**boot_id 会被 ghostlock 中途改值**（本机实测由 `3cc32fe4…` 变成 `00007fac-…-ffff-…`），故不要用它判重启；统计用 **uptime + bootreason + adb 是否失联**。
- `work/stats.sh`：每次尝试前快照 boot_id/uptime/`db_history` 行数；失败后（下一轮 reboot 之前）：
  - 等待设备回 boot（不先 reboot），记录 rebooted/bootreason；
  - 拷 `/data/local/tmp/replay` 全部顶层文件（selc/trace/apatch_start.log/apd_logs/last_kmsg/late*）；
  - 立即读 `/sys/fs/pstore/console-ramoops`（shell 可读；≈ `/proc/last_kmsg`）与 pmsg，生成 `dev_pstore_crash.txt`（含 -B2/-A40 上下文）并压缩原文件；`/proc/last_kmsg` shell EACCES 记录，root 可用时经 `su` 另存；
  - AEE：`/data/vendor/aee_exp/db_history` 新增行、对应 `db.fatal.*.KE/{ZZ_INTERNAL,BUILD_INFO}`、dbg 大小/设备 sha256；`*.dbg` 无压缩收益（~4.2MB，gzip 后仍 4.1–4.3MB），放**未入库的** `work/aee/<TAG>/tryN_<key>/`，结果目录只留指针 `dbg_pointer.txt`；
  - 解析 `parse.txt`：slide（host vs selc vs pstore `Kernel Offset`）、最后 FINM 阶段、最后 WSTAMP/PRESTAMP/G1STAMP、对象状态（UHID slot/STAGE0/EARLYFOPS2/CVERIFY/UNLINKF/ION/WALKORIG/WTEST）、AEE 异常点、pstore 崩溃 trace；并在 `summary.txt` 汇总。
  - `--selftest` 已验证整条采集/解析路径（`SELFTEST=OK`）。
- 结果归档：`work/results/stats-diag1/`（6 次）、`work/results/stats-diag2/`（6 次）；完整 AEE dbg 在 `work/aee/{diag1,diag2}/`（`.gitignore` 忽略）。

## 2) 重跑统计（diag1 + diag2）

| 批次 | 次数 | OK | ROOT-FAIL | APATCH-FAIL |
|---|---:|---:|---:|---:|
| diag1（22:46–22:59） | 6 | 3 | 3（全部抓齐现场） | 0 |
| diag2（23:01–23:15） | 6 | 5 | 1 | 0 |
| **本轮合计** | **12** | **8** | **4** | **0** |

累计（基线 16 次 + 本轮 12 次 = 28 次）：
- 整链 OK：**20/28 = 71.4%**；根链成功：**21/28 = 75.0%**；根链成功前提下 APatch 侧：**20/21 = 95.2%**。
- 明确 `CHAIN-RESULT=FAIL(late-*)`（APatch 逻辑/检查失败）：**0/28**。
- 8 次失败全部有内核异常证据：7 次 ROOT-FAIL + 1 次 APatch 阶段 no-result（旧 run1 try1）；见下归因。

## 3) 失败现场（ROOT-FAIL 4 次，均抓齐）

| 批次/尝试 | 时间 | slide（host=selc=pstore Kernel Offset） | ghostlock 最后阶段 | 最后 w·stamp / 对象状态 | AEE 异常点 | pstore 崩溃（Comm / pc） |
|---|---|---|---|---|---|---|
| diag1 try3 | 22:51:38 | 0x5eac00000 ✓ | `FINM UNLINKF head.next=0xffffff802a11bc98 head.prev=0xffffffc6b0f83618`（前有 `mlsave3`、`w2(caps)=40`） | WSTAMP about-socket/setsockopt=-1 errno=99；`UHID slot=0xffffff85f5210c88`、`STAGE0 ... KS_W13=- KS_W14=-`、`EARLYFOPS2 ... fo=0 r=-1` | `__cfi_check_fail+0x8/0x38` | **ghostlock_v5.73** `__cfi_check_fail+0x8`（lr `__cfi_check+0x5d22c`）；同一次 panic 中 watchdog 随后在 `misc_open+0x48` 崩溃 |
| diag1 try4 | 22:54:23 | 0x8d5000000 ✓ | `FINM stage-loop enter st=0 (armed=1 waiting=1)`（前有 `TRIGGER`/`sched_setattr`、`FORGE ENTER stage=0`、`CVERIFY ... expect minor=239 fops=C+0x20=0xffffff8026e5bc70`、`mlsave2`） | WSTAMP about-socket/setsockopt；`UHID slot=0xffffff88df610c88`、`STAGE0`、`EARLYFOPS2` | `misc_open+0x48/0x190` | **Network Dispatcher**（非 ghostlock）：`misc_open+0x48`（`chrdev_open`→`do_dentry_open`→`path_openat`） |
| diag1 try5 | 22:57:04 | 0xb9f000000 ✓ | 同上 `stage-loop` | WSTAMP about-socket/setsockopt；`UHID slot=0xffffff8ba9610c88`、`STAGE0`、`EARLYFOPS2` | `misc_open+0x48/0x190` | **watchdog**（非 ghostlock）：`misc_open+0x48` |
| diag2 try5 | 23:11:29 | 0x89a00000 ✓ | `FINM w2: about to write caps cred=0xffffffc82a13b540`（前有 `EUIDONLY`、`w1(uid)=8`） | WSTAMP about-socket/setsockopt；`UHID slot=0xffffff8094010c88`、`STAGE0`、`EARLYFOPS2` | `__cfi_check_fail+0x30/0x38` | **ghostlock_v5.73** `__cfi_check_fail+0x30`；`Kernel BUG`/Oops |

共同点：失败前 host 输出只有 `[chain] slide=...`（无 daemon/CHAIN-RESULT）；重启后 uptime 30–34s（起始 63–64s）→ `rebooted=yes`，`ro.boot.bootreason=kernel_panic`；`/proc/last_kmsg` shell EACCES（root 时保存了 262206B）；pstore/AEE/完整 selc/trace/last_kmsg 均已归档到 `work/results/stats-diag{1,2}/tryN/`（完整 dbg 在 `work/aee/`）。
- slide 全部与 pstore 的 `Kernel Offset` 一致 → **不是 slide 错**。
- 4 次崩溃都发生在 uptime 93–94s（链路开始 ~63s，约 30s 后）：两类：
  1. ghostlock 自身 CFI 检查失败（`__cfi_check_fail`，pc 在 ghostlock 进程；发生在 `UNLINKF` 后 / `w2` 写 caps 时）——ghostlock 的畸形调用/写 cred 流程；
  2. 任意其他进程在 `misc_open+0x48` 崩溃（watchdog、Network Dispatcher）：ghostlock 在 `stage-loop` 前构造/改写的 misc 设备（`CVERIFY expect minor=239 fops=C+0x20`，minor 239=uhid）残留在 misc 列表/fops 中，之后任何 **打开 misc 设备的进程** 都会被拖崩并触发 kernel panic。
- 旧 16 次中未抓到现场的 3 次 ROOT-FAIL，AEE `db_history` 记录分别为 21:50:18/21:56:54 `__cfi_check_fail+0x8`、22:01:17 `misc_open+0x48`，与本轮两类完全同型。

## 4) APatch no-result 归因与本轮检查清单

旧 run1 try1（21:29:26，根链 OK 后进入 `apatch_start.sh` 随即失联）现可在 AEE `db_history` 中对上 **21:30:55 `KE at misc_open+0x48/0x190`**；而本轮 diag1 try4/try5 直接抓到了其他进程在 `misc_open+0x48` 崩溃的完整 trace。结论：
- APatch 阶段 no-result **不是 APatch/APD/LKM 的逻辑失败**，而是 ghostlock 残留的 misc 设备损坏在任意进程打开 misc 设备时触发 kernel panic（无进程/时机选择性），恰好发生在 APatch 阶段；根因与 ROOT-FAIL 相同。
- 本轮 12 次重跑中 APatch 阶段 no-result 复现 0 次、`FAIL(late-*)` 0 次；所有 8 次成功链路的 APatch 侧检查均正常（下）。

成功链路（8 次；例：diag2 try6 / smoke）的清单证据：
- **ko md5**：`push_info`（22:46/23:01 等）`ko_size=2276624`、`ko_md5=ca332fc1e00d4818244eb2cb4419b28f`、`ko_sha256=0429287f…`；`clean_push.sh` 设备端 `md5sum` 校验一致；`apatch_start.log` 再次记录设备端 `size/md5/sha256` 与 push_info 相同。
- **finit_module/模块加载返回**：`apd late-load` 后 `apatch_start.log` 捕获 dmesg：`kernelpatch: no symbol version for module_layout` → `kernelpatch-lkm: KernelPatch LKM loading (version e00, kernel 40eba)` → `symbol resolver ready` → `patch memory ready (4.14: TTBR1 page-table RO write...)` → `accctl: 4.14 selinux translabel` → `KernelPatch LKM ready`；`/sys/module/kernelpatch` 出现（poll≈2×0.1s）；APatchD 中 `apd::insmod: cannot find kernel symbol: commit_creds/prepare_kernel_cred/...` 是自解析符号的**正常告警**（后续加载成功）。`apd late-load` launch rc=0。失败路径的同步 `apd insmod` 探针（rc+输出）已写入脚本，本轮未触发。
- **KP ready / supercall**：chain log `[late] KernelPatch LKM ready`；`sctool HELLO: HELLO 0x0000000011581158`；`sctool reset /system/bin/su` `RC 0x0000000000000000`（tries=1）。
- **APD 启动日志**：`apd: /data/adb/apd version=apd 11307`；`apd procs: /data/adb/apd uid-listener`；`/data/adb/ap/log/{logcat.log,dmesg.log}` 存在（`apd_logs_*.txt` 尾部，~58–65KB）；APatchD `late-load: SELinux set to enforcing`。
- **manager/APD 连接**：`manager start: pid=<9204 等> ok=1`；`apd procs` 含 `uid-listener`；manager-log 过滤无 `SuperUserVM`/`Unable to connect`；`ps` 含 manager/app_process 行；`/data/adb/ap/package_config` 可读。管理器「超级用户」页在此前基线已验证首开可用；本轮未再点 UI。
- **是否重启**：成功链路 uptime 64s→116s（未重启）；失败链路 uptime 降至 30–34s + `bootreason=kernel_panic`（已重启）。`/proc/last_kmsg`：shell 读取 EACCES，root/su 可读（262206B，内容≈pstore console），已先抓 pstore 以保崩溃现场。

## 5) 定位结论与下一步
- 已定位到 **ghostlock 的 misc 伪造/列表恢复问题**是 ROOT-FAIL 与 APatch 阶段 no-result 的共同根因：
  - `FORGE ENTER stage=0 ...`、`CVERIFY C=... minor=0(r=-1) fops=0(r=-1) expect minor=239 fops=C+0x20=...`、`FINM stage-loop` 表明 uhid(misc minor 239) 的节点/fops 被改写；之后的 `misc_open` 对任意进程都会崩溃（已抓到 watchdog / Network Dispatcher 两个无辜进程；旧 APatch no-result 的 AEE 同为 `misc_open+0x48`）。
  - 另一类 `__cfi_check_fail` 发生在 ghostlock 自身（`UNLINKF` 后 / `w2` 写 caps 时），是其间接调用/回调被 CFI 拒绝。
  - 两类都发生在约 uptime 93–94s（链路开始 ~30s 后）。
- 下一步（A/B，数据驱动）：
  1. 对比成功 vs 失败 run 的 `selc_*.log` 中 `FORGE/CVERIFY/REBUILD2/UNLINKF/ION-PTR/ADD/WTEST/stage-loop` 与 w/stamp，确认是哪一步留下损坏；重点测试关闭/调整 `KS_REBUILD2`、`KS_ADD_ION`、`KS_FOPNULL`、`KS_EARLYFOPS2`、`KS_UNLINKF`、`KS_WALKORIG`、`KS_WTEST` 等 flag 后的崩溃率与 AEE 异常点。
  2. 若可改 ghostlock：在获取 root/进入 stage-loop 前把伪造的 misc 节点安全卸载/恢复原 fops；或缩短/避开伪造窗口。
  3. 对 APatch 阶段：在 APatch 侧启动后不再依赖后续 misc 打开（如 manager 的 `/dev/ashmem` 访问等），或确认其 open 是否在 misc_open 前被 SELinux 拒绝；继续用增强 stats 重跑（`work/stats.sh` 已能自动记录 APatch 阶段 no-result 的 pstore/AEE/apatch_start.log）。
- 复现：`cd manual_replay && SERIAL=3538956564001EV TRIES=6 TAG=diag3 sh work/stats.sh`；`sh work/stats.sh --selftest` 验证采集路径。
