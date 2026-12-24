# O4｜forge 窗口与 harness 闸门（ghostlock v5.80 + stats/run_chain）

> **后续长稳回归（2026-12-24 16:13）**：v5.80 链后约 30min 空闲发生 kernel panic
> （`unmap_page_range`/页表损坏，AEE KE）；此前 21/21 仅覆盖 20/60s soak，不能代表长稳。
> 见 [REBOOT_1613.md](REBOOT_1613.md) 与 `work/results/reboot_1613/`。

目标：缩短/限制 forge 中间态（伪造 misc_list head/F/T 尚未恢复）窗口；若仍失败，harness 必须停止 late 并归类
ROOT-UNSAFE，不继续 APD late-load。

## 1) 窗口证据
- O2-only 的 1 次失败（`v12_fasthead_skip/try3`）：ghostlock 停在 `TRIGGER/sched_setattr`，pstore
  `__cfi_check_fail+0x30/0x38` + `misc_open+0x18c/0x190`，AEE CFI/misc_open；发生在 **BRIDGE0 open 之前**，
  即伪造 head/F/T 已进入 misc_list、但 fasthead 尚未执行的窗口。O2 的 fasthead 无法覆盖 open 前。
- 该窗口里原代码有 `usleep(50000)`、PRESTAMP/PRESTAMP2、预读探针、SNAP/FDS 诊断等；它们扩大其他进程
  遍历伪造节点的暴露时间。
- O3 的 stable T 也不能解决 open 前窗口（需要在 open 后才重定位 f_op）；所以 O4 必须缩短 open 前路径。

## 2) 实现（v5.80，`KS_FASTOPEN=1`）
- BRIDGE0 的 `usleep(50000)` 在 FASTOPEN 下跳过（仍保留 PRESTAMP/PRESTAMP2 必需的镜像准备）。
- 跳过 open 前的 `PREOPEN` T 字段预读（`KS_NO_PREOPEN_SNAP` 或 FASTOPEN）。
- 最终 env 另 `unset KS_SNAP KS_FDS`，去掉 open 前 SNAP/FDS 的桥读/诊断（`KS_QUIET` 仍保留）。
- 受影响的功能路径不变：open 后立即 O3 stable-T → O2 fasthead → M1 检查；fasthead 仍校验失败回退。
- O4 的窗口无法做到 **0**（没有内核隔离无法阻止其他进程在 open 前 open misc），因此 harness 必须兜底。

## 3) Harness 闸门（已实测）
- `run_chain.sh`：`AB_MISC_M1=1` 时 root 验证后跑 M1；M1 != OK 时输出
  `CHAIN-RESULT=FAIL(root-unsafe) m1=...` 并 `exit`，**不执行** `apatch_start.sh`、APD、su、模块、late。
- `work/stats.sh`：root 阶段 misc_open/CFI/stack-protector，或 M1 失败，归 `ROOT-UNSAFE`（`unsafe=1`，单独计数，
  不进入 late）；其他 root 失败归 `ROOT-FAIL`。`verdicts` 增加 `root=OK|FAIL|UNSAFE`、`unsafe=`、`tread=`、`window=`；
  `AB-SUMMARY` 汇总 `unsafe`/`tread`；并有 `tryN: META ghost/ko/apd md5`。
- 实测：初版 O2 的 M1 `proc-count=33`/`proc-count=1` 两次均被归为 ROOT-UNSAFE 且未进入 late；
  O2-only 的 open 前 misc_open CFI 被归为 ROOT-UNSAFE；root 阶段 CFI 亦同。
- APatch 侧未改：每轮记录 `ghost_md5`、`ko_md5=ca332f...`、`apd_md5=93e53a...`；late 仍检查 APD、su、
  sctool/supercall、`KernelPatch LKM ready`、APD/manager、模块、`/data/adb` 清理重放。

## 4) 结果
- O4 候选（v5.80 + KS_FASTHEAD + KS_STABLE_T + KS_FASTOPEN，SNAP/FDS off）：
  - `v18_fastopen_r1` 1/1 + `v18_fastopen_b17` 17/17 + `v18_fastopen`（soak60/复现）3/3 = **21/21 全新 boot 全 OK**；
  - 全部 **0 CFI、0 misc_open、0 stack、0 unsafe、0 other**；M1/M2/soak/late 全过；每条 META md5 一致。
  - 3 次 soak60（`v18_fastopen`）全部 `soak=OK`，作为“当前实验版本通过”后的重跑/复现组。
- 与 O2-only 对比（11/12，1 次 open 前 ROOT-UNSAFE）：O4 缩短窗口 + O3 稳定 T + O2 恢复，组合组 21/21；
  但 open 前窗口不能被证明绝对为 0，所以“当前实验版本通过”不是永久稳定。

## 5) 最终候选与用法
- `pack/ghost_env.final.sh`：`unset KS_MLSAVE KS_MLRESTORE_EARLY KS_SNAP KS_FDS; GHOST_BIN=ghostlock_v5.80;
  KS_FASTHEAD=1; KS_STABLE_T=1; KS_FASTOPEN=1; KS_NO_PREOPEN_SNAP=1`。
- 普通重放：`ENV_FILE=pack/ghost_env.final.sh sh clean_push.sh` 后跑 `run_chain.sh`（或 `ENV_FILE=... sh work/run.sh`）。
- A/B：`OVERRIDE=work/ab/v18_fastopen.env` + `MISC_CHECK=1 sh work/stats.sh`。
