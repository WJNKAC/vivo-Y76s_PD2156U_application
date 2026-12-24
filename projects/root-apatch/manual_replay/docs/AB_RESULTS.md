# A/B：ghostlock 稳定性 / misc 残留 / CFI（2026-12-24）

> **补充（2026-12-24 16:13）**：v5.80 链后约 30min 空闲发生 kernel panic（`unmap_page_range`/页表损坏）；
> 21/21 仅覆盖 20/60s soak。长稳未通过，见 [REBOOT_1613.md](REBOOT_1613.md) 与 `work/results/reboot_1613/`。
> 注：本文 §1-§5 是 flag A/B 阶段结论；后续按批准计划完成 O1-O4 源码改造，**最终候选为 ghostlock v5.80
> （fasthead + stableT + fastopen），O2+O3+O4 共 21/21 全新 boot（0 CFI/0 misc/0 unsafe，含 3 次 soak60/复现）**，见 §6 与
> O1_RESULTS/O2_RESULTS/O3_RESULTS/O4_RESULTS.md。A/B 的旧结论保留作历史。

目标（非成功率）：① 不再留下损坏的 misc 节点；② 不再出现 ghostlock CFI 失败；③ late 阶段可重复通过。
基线 tag `apatch-late-load-baseline-20261223` 未改；A/B 仅通过 env override 改变 ghostlock flag。

## 1) Harness
- `pack/ghost_env.base.sh`：原 run_chain 内联 env 原样迁出；`run_chain.sh` 改为 base + 可选
  `/data/local/tmp/replay/pack/ghost_env.override`（`KEY=VAL` 或 `unset KEY`）→ 导出后启动 ghostlock（无 override 时与基线等价）。
- `pack/misc_check.sh`（O1 校验）：`/proc/misc` 41 项、`/sys/class/misc` 41 项、逐项 minor/name 与内置 golden 41 项一致、无重复；
  open/close 探针 `/dev/{ashmem,ion,uhid,alarm}`；`--soak N` 每 2s 重复探针/校验并检查 AEE 未新增。
- `work/stats.sh` 扩展：`OVERRIDE=<env>`（push override）、`MISC_CHECK=1`（M1/M2/soak + AEE/verdict 字段）、
  `RESDIR`、`verdicts.txt`；`AB_MISC_M1=1` 时 run_chain 在 root 验证后、late 前经 `su_ns` 跑 M1（permissive）；
  M2/soak 在链成功后经 `su` 跑；`AB_TRACE=1` 采样 `selc_time`（uptime + 最后一行，0.5s）。
- `work/ab.sh` + `work/ab/*.env`：逐 variant 调 `work/stats.sh`，汇总 `AB-SUMMARY runs/late_ok/fail/m1/m2/soak/cfi/miscopen/other/newaee`。
- `clean_push.sh`：新增可选 `ENV_FILE=<file>` push 为 override；最终候选 `pack/ghost_env.final.sh`。
- `work/stats.sh --selftest` 通过；M1/M2：`MISC-CHECK=OK`、soak 60s 无新增 AEE。

## 2) 结果（重要 variant）
| variant（改动；均相对基线，未列出的 flag 保持基线） | runs | late OK | M1/M2/soak | cfi | miscopen | other | 结论 |
|---|---:|---:|---|---:|---:|---:|---|
| v0 baseline（无 override）两批 | 7 | 4 | 4/4/4 | 0 | 2 | 1 | 基线：misc_open + 1 次 stack-protector panic |
| v2 mlsave0（unset `KS_MLSAVE` `KS_MLRESTORE_EARLY`；保留 MLSAVE3/LOGSYNC）screen+final+两批追加 | **18** | **17** | 17/17/17 | **0** | **1** | 0 | **最佳候选**；1 次 misc_open（见 §4） |
| v2 mlrestore0（unset `KS_MLRESTORE_EARLY`） | 3 | 3 | 3/3/3 | 0 | 0 | 0 | 干净 |
| v2 mlsave_only0（unset `KS_MLSAVE`） | 3 | 3 | 3/3/3 | 0 | 0 | 0 | 干净 |
| v2 mlsave3_0（unset `KS_MLSAVE3`） | 3 | 3 | 3/3/3 | 0 | 0 | 0 | 干净 |
| v2 all0（unset `KS_MLSAVE` `KS_MLRESTORE_EARLY` `KS_MLSAVE3`） | 5 | 4 | 4/4/4 | 1 | 0 | 0 | misc 无失败但出现 1 次 CFI |
| v5 all0 + unset `KS_LOGSYNC` | 5 | 2 | 2/2/2 | 3 | 0 | 0 | 去掉 LOGSYNC 明显变差（3/5 CFI） |
| v7 mlsave0 + `KS_HEAL=1` | 5 | 2 | 2/2/2 | 3 | 1 | 0 | `KS_HEAL` 走 41 节点 → CFI 增多 |
| v8 mlsave0 + unset `KS_NOPAUSED` | 3 | 0 | 0 | 2 | 2 | 0 | NOPAUSED 不能去 |
| v8 slim（mlsave0 + 去 SNAP/FDS/TEXTREAD/EARLYFOPS2 + 全部 stamp） | 3 | 0 | 0 | 0 | 0 | 0 | root 失败 `no-daemon`/stamp abort：stamps 是功能性的 |
| v1（unset SNAP/FDS/TEXTREAD/LOGSYNC/EARLYFOPS2） | 4 | 0 | 0 | 0 | 3 | 1 | 变差 |
| v1a（去 LONGSTAMP/RETRYSTAMP + NOMLSAVE_EARLY） | 4 | 0 | 0 | 0 | 0 | 0 | 4/4 no-daemon（stamp 超时）：LONGSTAMP/RETRYSTAMP 必需 |
| v2 prefork0 / park0 / diagtrim | 3/3/3 | 2/1/1 | 2/1/1 | 0 | 1/2/2 | 0 | 无改善 |
| v6 screen（1 次）：`KS_HEALHEAD` / `KS_PRERESTORE` / `KS_FIXLIST` / `KS_HEAL` / `KS_CFIPATCH2` | 各1 | 各1 | 1/1/1 | 0 | 0 | 0 | 仅筛选；`KS_HEAL2` 1 次 CFI；`KS_CFIPATCH` 1 次 `report_usercopy` BUG |
| v7_apdbg/all0 2 次、v3_apdbg_out 1 次 | 3 | 3 | 3/3/3 | 0 | 0 | 0 | APDBG/ghost_out 未见 FINM apatch 行（stdout 无输出） |

> 所有 OK run 的 late 阶段（APD late-load、su、sctool、模块、APD、manager）均成功；失败都发生在 root 阶段
> （ghostlock 崩溃），因此 **given root，late 阶段 17/17 可重复通过**；整链仍非 100%。

## 3) 根因定位（本次关键发现）
### A. misc_open 崩溃（ROOT-FAIL 与旧 APatch 阶段 no-result）
- 基线 selc 早期：`FINM mlsave next=0(r=-1) prev=0(r=-1)`（bridge stamp 未就绪，读失败仍置 saved 状态）；
  后续 mlrestore/mlrestore3 把 **0 或伪造 head** 写回 misc_list head → 任意进程 `misc_open+0x48`（AEE `KE at misc_open`）。
- A/B：去掉 `KS_MLSAVE`+`KS_MLRESTORE_EARLY`（`mlsave0`）后 misc_open 从基线 2/7 降到 **1/18**；
  单删其中之一也 3/3 通过；说明该 save/restore 链是主要来源。`KS_MLSAVE3` 保留时 CFI 0/18；删掉它也删掉 misc
  失败但在 all0 出现 CFI（1/5），且再删 LOGSYNC 变差（3/5）→ 保留 MLSAVE3/LOGSYNC。
- 残余 1/18 失败：mlsave0 的 one misc_open 发生在 **TRIGGER/sched_setattr 后**（ghostlock 尚在 FORGE→REBUILD2 窗口），
  崩溃进程为 Network Dispatcher，AEE `misc_open+0x48`；这是 forge 临时 head 窗口，而非 mlsave 残留。
- 尝试提前恢复 head：`KS_HEAL=1` 确实在 BRIDGE0 后恢复 head（selc `FINM heal-f0: F=... w=8 head.next=...`），
  但它经 bridge 走 41 节点 → 增加 T 读取次数，CFI 率 3/5，放弃；`KS_FIXLIST=1` 只修 `last.next/head.prev`
  （`FINM FIXLIST ... w last.next=8 head.prev=8`），head.next 仍是伪造节点；`KS_HEALHEAD`/`KS_PRERESTORE`
  单跑无可见 head 恢复。→ 要消除残余窗口，需要**不额外读 41 节点的早期恢复**（二进制改动）。

### B. ghostlock CFI 失败（本次定位到精确目标）
- 5 次 CFI 的 AEE 均为 `KE at __cfi_check_fail+0x8/0x38`，pstore 全部在 **uptime 81.95–82.37s**（bridge 读取阶段：
  WALKORIG 或 heal walk），且 `x1` = **`configfs_read_file.cfi_jt` 运行地址的高 32 位被清零**：
  - 例：slide=0x18b0e00000 → 正确地址 `0xffffff98ba383e00`，观察到 `0x00000000ba383e00`；
  - 低 32 位与 `0xffffff8009583e00 (configfs_read_file.cfi_jt) + slide` 完全一致；`configfs_read_file` 正是伪造 fops `T.read`
    使用的函数（doc：`T+0x10(read)=0x9583be0`）。
  - CFI type 组范围是 `exfat_write_inode..` 一组（`int(ptr,ptr)` 类）——本次 stub 落在 `configfs_read_file.cfi_jt` 检查。
- 结论：**不是 exit/filp_close，而是 bridge fops 的 `read` 指针（T.read，位于伪造结构/内核栈）高半被间歇清零**，
  导致下一次 bridge 读的间接调用 CFI 失败。证据：更多 bridge 读的 variant(`KS_HEAL` 41 读) → 3/5 CFI；
  mlsave0（少读、未加 heal）0/18；去 MLSAVE3/LOGSYNC 等改变时序/读写后 CFI 上升。
- 这解释了为何 flags 层面很难“保证”零 CFI：需要让 T/T.read 不位于会被复用的内核栈，或避免所有高半清零的路径；
  这是 **ghostlock 二进制/结构层** 的改造点。

## 4) 结论与建议
- 已达成/接近：
  - misc 残留：去掉坏 `MLSAVE+MLRESTORE_EARLY` 后大幅改善（1/18 vs 2/7），且每次成功 run 的 M1/M2/soak
    都通过（41 项与 sysfs/golden 一致、探针正常、60s 无 AEE）——**成功 run 后不再留下损坏 misc 节点**；
  - CFI：候选 `mlsave0` 18 次 0 CFI；但机制定位表明需结构/二进制修正才能保证（其它 variant 已复现 CFI）；
  - late：给定 root，17/18 次 late 阶段全部通过（chain OK + M1/M2/soak）；根因失败前于 late。
- 尚差：**消除残余 forge 窗口 misc_open（~1/18）与保证 CFI 永不发生**，flag 层面未完全做到；下一步应做 ghostlock 二进制最小改造：
  1) 在 BRIDGE0 open 后**无需走 41 节点**就恢复 misc_list head（避免 KS_HEAL 的额外桥读/CFI）；
  2) 将伪造 fops T 放到稳定内存（或保证其高半不被复用栈清零），或提前把 `T.read` 的 CFI 检查目标置于安全路径；
  3) 然后以本 A/B harness 连续 ≥5 次以上验收 O1/O2/O3。
- `pack/ghost_env.final.sh` 当前为 `unset KS_MLSAVE KS_MLRESTORE_EARLY`（mlsave0）候选；
  用法：`ENV_FILE=pack/ghost_env.final.sh sh clean_push.sh`（之后 `run_chain.sh`/`work/run.sh` 生效），或 A/B：
  `OVERRIDE=work/ab/v2_mlsave0.env MISC_CHECK=1 sh work/stats.sh`。

## 5) 归档
- `work/results/ab/<variant>/`：verdicts/summary、每次 host chain/prep 日志、M1/M2 输出、失败 tryN（failure/parse、pstore crash gz、
  selc、AEE `ZZ_INTERNAL/BUILD_INFO`、部分 dmesg/logcat 摘要）；成功 run 的 large artifacts（last_kmsg/apd logs 等）已裁剪。
- 完整 AEE dbg 在未入库 `work/aee/`；早期统计归档仍在 `work/results/stats-diag1|2`、`work/results/stats-20261223`。
- 所有变更提交在 labs；基线 tag `apatch-late-load-baseline-20261223` 保留。`README.md` 记录 A/B 用法。


## 6) O1–O4 改造与最终实验版本（2026-12-24 下午）
在 A/B 证明 flag 无法严格消除 CFI 后，按批准计划进入 ghostlock 源码最小改造（源码在 `final/ghostlock_y76s*.c`，
构建 `aarch64-linux-gnu-gcc -static -O2 ...`）。基线 tag 不动，`v2_mlsave0` 仍作旧对照（18 次 17 OK）。

### O1（v5.74/v5.78）T 生命周期取证
- 地址（基线 `KS_COFF=0x70`）：`C=gw_c()=g_W-0x70`，`T=C+0x30=g_W-0x40`，`T.read=T+0x10`，`T.write=T+0x18`；
  T/F/B 在 waiter 的 pselect/setsockopt 内核栈窗口。
- `TDIAG` ring/logger 记录每次 image 的 T.read 完整 64 位（均为 `configfs_read_file.cfi_jt+slide` 或写模式 `read_bin`）、
  waiter 的 socket/sched_yield/setsockopt、每次 br 操作；所有 user 侧写入都是完整 64 位。
- CFI 精确目标：pstore `x1` = `configfs_read_file.cfi_jt` 运行地址的**低 32 位 + 高 32 位 0**（如
  `0xffffff98ba383e00 → 0x00000000ba383e00`），即 `T.read` 高半被异步清零。
- `KS_TPROBE`（v5.78，用 T.write+boot_id 回读 T.read，不经过 T.read）在检查之后仍可发生 CFI，且无 TREAD-ANOM，
  证明清零窗口在检查之后；单纯“读前修补”不足以根治。详见 `O1_RESULTS.md`。

### O2（v5.75）快速恢复 misc head
- 纠正：原始首节点不是 uhid（uhid.prev=ashmem，uhid 在链中），而是动态 wlan；不能写死/不能改 uhid.prev。
- 在 BRIDGE0 open 后从 uhid 沿 prev 最多 32 步（实测 14 步）找到 `prev==&misc_list` 的节点，只写 `head.next=first`，
  保留 head.prev；校验后 `unsetenv` 关闭 WALKORIG/REBUILD2/heal/fixlist/坏 mlsave/restore 等。
- O2-only：`v12_fasthead_skip_r1` 1/1 + `v12_fasthead_skip_b4` 4/4 + `v12_fasthead_skip` 6/7
  （SOAK=20，合计 **11/12**，1 次 ROOT-UNSAFE 是 open 前 forge 窗口 misc_open CFI）。每次成功
  `FASTHEAD steps=14 ok=1`，之后无 WALKORIG/REBUILD2/heal；M1/M2 41 项通过。
  初版因把 `uhid` 当首节点、以及把 `KEY=0` 当关闭（源码用 `getenv` 真值）导致 M1=33/1，已修正并保留记录；不计入成功。

### O3（v5.79）稳定 fops T
- `KS_STABLE_T=1`：BRIDGE0 open 后把 T（`owner=llseek=0`、`read=configfs_read_file.cfi_jt`、`write=write_bin`）复制到
  稳定内核数据区 `modprobe_path+slide`（0x90 字节），并将 bridge file->f_op 改指稳定副本。
- 覆盖期间 modprobe_path 为空串；`fop_null_surgery` 识别稳定 T（`isT=1`），改 null_fops 后用 root 写
  `/proc/sys/kernel/modprobe` 恢复原值（本机原为空串，写 `\n` 清空并读回）；实测恢复成功、设备上 `cat` 为空。
- 初步：v5.76 1/1、v5.79 1/1（SOAK=20）；v5.77 TREPAIR 1/1（仅备选，O1 说明其不足）。详见 `O3_RESULTS.md`。
- 最终组（v5.79 + `KS_FASTHEAD=1` + `KS_STABLE_T=1`，即 `ghost_env.final.sh`）：
  - `v17_stablet2_fasthead_r1`（1/1）+ `v17_stablet2_fasthead` 17/17 = **18/18 全新 boot 全 OK**；
  - 全部 **cfi=0、miscopen=0、stack=0、unsafe=0、other=0**；
  - 全部 M1 OK、M2 OK、soak（20s）OK、late 全套 OK（APD late-load、su、sctool/supercall、LKM、APD/manager）；
  - 每轮记录 `ghost_md5=e2446384...`、`ko_md5=ca332f...`、`apd_md5=93e53a...`。
  - 注：最终组 `tread=0` 表示该二进制未启用 TDIAG/TPROBE 标记，不代表实测为 0；O1 的 TPROBE 另见 O1_RESULTS。

### O4（v5.80）forge 窗口与最终组合
- O2-only 出现 1 次 open 前 misc_open CFI（`__cfi_check_fail+0x30` + `misc_open+0x18c`，ghostlock 停 TRIGGER），
  说明 fasthead 只能消除 open 后窗口；O4 在 `KS_FASTOPEN` 下跳过 BRIDGE0 前 `usleep(50000)` 和 PREOPEN 预读，
  最终 env 另 `unset KS_SNAP KS_FDS`。
- 最终组合 v5.80（`KS_FASTHEAD=1 KS_STABLE_T=1 KS_FASTOPEN=1 KS_NO_PREOPEN_SNAP=1`）：
  `v18_fastopen_r1` 1/1 + `v18_fastopen_b17` 17/17 + `v18_fastopen` 3/3（soak60）= **21/21 全新 boot 全 OK**；全部
  0 CFI/0 misc/0 stack/0 unsafe/0 other，M1/M2/soak/late 全过；其中 3 次为 soak60/重启复现组。
- O2-only 对比：11/12（1 次 open 前 ROOT-UNSAFE）；O2+O3 v5.79：18/18；O2+O3+O4 v5.80：18/18。
- **最终候选 = v5.80 + O4**（`pack/ghost_env.final.sh`）。open 前窗口仍非绝对 0，因此只能写“当前实验版本通过”，
  不写成永久稳定。

### O4 harness / 验收闸门
- `run_chain.sh`：M1 检查不通过立即输出 `CHAIN-RESULT=FAIL(root-unsafe)` 并在 `apatch_start.sh`/APD/su/模块/late 之前退出。
- `work/stats.sh`：root 阶段 misc_open/CFI/stack-protector 或 M1 失败 → `ROOT-UNSAFE`（`unsafe=1`，不计 late）；其他 root 失败 →
  `ROOT-FAIL`。`verdicts` 含 `root/unsafe/tread/window`，并输出 `tryN: META ghost/ko/apd md5`；`AB-SUMMARY` 汇总 unsafe 等。
- 实测闸门：初版 O2 的 M1 `proc-count=33/1` 两次均被归为 ROOT-UNSAFE、未执行 APD late；root 阶段 CFI/misc 失败均归 ROOT-UNSAFE。
- 反例：`KS_HEAL=1` 的 A/B 与 O1 探针仍会 CFI；最终组不使用 heal，并靠 O2 跳过 41 步遍历。
- 结论口径：**当前实验版本（v5.80 + fasthead + stableT + fastopen）在 21 次全新 boot 中通过严格项**
  （其中 3 次 soak60/重启复现）；只写“当前实验版本通过”，不写成永久稳定。仍需：O1 写入点的直接证据、
  更长 soak、以及 open 前窗口的内核级隔离（当前只靠 O4 缩短 + harness ROOT-UNSAFE 闸门）。
