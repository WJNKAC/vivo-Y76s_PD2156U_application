# A/B：ghostlock 稳定性 / misc 残留 / CFI（2026-12-24）

目标（非成功率）：① 不再留下损坏的 misc 节点；② 不再出现 ghostlock CFI 失败；③ late 阶段可重复通过。
基线 tag `apatch-late-load-baseline-20261223` 未改；A/B 仅通过 env override 改变 ghostlock flag。

## 1) Harness
- `pack/ghost_env.base.sh`：原 run_chain 内联 env 原样迁出；`run_chain.sh` 改为 base + 可选
  `/data/local/tmp/replay/ghost_env.override`（`KEY=VAL` 或 `unset KEY`）→ 导出后启动 ghostlock（无 override 时与基线等价）。
- `pack/misc_check.sh`（O1 校验）：`/proc/misc` 41 项、`/sys/class/misc` 41 项、逐项 minor/name 与内置 golden 41 项一致、无重复；
  open/close 探针 `/dev/{ashmem,ion,uhid,alarm}`；`--soak N` 每 2s 重复探针/校验并检查 AEE 未新增。
- `stats.sh` 扩展：`OVERRIDE=<env>`（push override）、`MISC_CHECK=1`（M1/M2/soak + AEE/verdict 字段）、
  `RESDIR`、`verdicts.txt`；`AB_MISC_M1=1` 时 run_chain 在 root 验证后、late 前经 `su_ns` 跑 M1（permissive）；
  M2/soak 在链成功后经 `su` 跑；`AB_TRACE=1` 采样 `selc_time`（uptime + 最后一行，0.5s）。
- `ab.sh` + `ab/*.env`：逐 variant 调 `stats.sh`，汇总 `AB-SUMMARY runs/late_ok/fail/m1/m2/soak/cfi/miscopen/other/newaee`。
- `clean_push.sh`：新增可选 `ENV_FILE=<file>` push 为 override；最终候选 `pack/ghost_env.final.sh`。
- `stats.sh --selftest` 通过；M1/M2：`MISC-CHECK=OK`、soak 60s 无新增 AEE。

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
  用法：`ENV_FILE=pack/ghost_env.final.sh sh clean_push.sh`（之后 `run_chain.sh`/`run.sh` 生效），或 A/B：
  `OVERRIDE=ab/v2_mlsave0.env MISC_CHECK=1 sh stats.sh`。

## 5) 归档
- `results/ab/<variant>/`：verdicts/summary、每次 host chain/prep 日志、M1/M2 输出、失败 tryN（failure/parse、pstore crash gz、
  selc、AEE `ZZ_INTERNAL/BUILD_INFO`、部分 dmesg/logcat 摘要）；成功 run 的 large artifacts（last_kmsg/apd logs 等）已裁剪。
- 完整 AEE dbg 在未入库 `work/aee/`；早期统计归档仍在 `results/stats-diag1|2`、`results/stats-20261223`。
- 所有变更提交在 labs；基线 tag `apatch-late-load-baseline-20261223` 保留。`README.md` 记录 A/B 用法。
