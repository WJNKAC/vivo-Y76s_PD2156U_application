# APatch late-load 链成功率统计（2026-12-23）

- 基线：git tag `apatch-late-load-baseline-20261223` / commit `30503a9`（链脚本与 LKM 源码同 2656298）；
  kernelpatch.ko `0429287f…`、apd `0dda7b52…`、busybox `4d60ab3f…`。详见 [BASELINE.md](BASELINE.md)。
- 设备：3538956564001EV（vivo Y76s，Android 11，kernel 4.14.186+）。
- 方法：`manual_replay/stats.sh`，每次尝试 = `adb reboot` 全新 boot → `clean_push.sh` → 设备内 `run_chain.sh < /dev/null`，
  按 `CHAIN-RESULT` 分类；共 3 批 16 次（2026-12-23 21:29–22:03）。
  - **OK**：`CHAIN-RESULT=OK ... late_load=ok su=ok module=ok apd=ok`
  - **ROOT-FAIL**：根链（pslide3/ghostlock/shx/su_ns）失败或无结果（输出未到 `[chain] su_ns id: uid=0(root)`）
  - **APATCH-FAIL**：`CHAIN-RESULT=FAIL(late-*)`，或根链已通过但 APatch 阶段无结果（设备失联/重启）
- 单次 host 输出与失败诊断在 `results/stats-20261223/`。

## 汇总

| 批次（时间） | 次数 | OK | ROOT-FAIL | APATCH-FAIL |
|---|---:|---:|---:|---:|
| run1（21:29–21:43） | 6 | 5 | 0 | 1（无结果） |
| run2（21:43–21:56） | 6 | 5 | 1（无结果） | 0 |
| run3（21:55–22:03） | 4 | 2 | 2（无结果） | 0 |
| **合计** | **16** | **12** | **3** | **1** |

- 整链成功率：**12/16 = 75.0%**
- 根链成功率：**13/16 = 81.3%**
- 根链成功前提下 APatch 侧成功率：**12/13 = 92.3%**
  - 唯一 APatch 侧失败为 run1 try1 的「APatch 阶段无结果」；当时未抓到设备侧日志（见下），无法区分 ghostlock 延迟崩溃
    还是 LKM/APD 阶段问题；之后 run2/run3 的 10 次未复现。若该次归因 ghostlock 延迟崩溃，APatch 侧为 13/13。
- 明确 `CHAIN-RESULT=FAIL(late-*)`（APatch 逻辑/检查失败）次数：**0**。
- 所有明确失败均为设备在 `ghostlock_v5.73` 阶段内核重启（ROOT-FAIL 3 次），属 exploit 稳定性问题，与 APatch 链无关。
- 驱动 `run.sh` 对每次尝试会自动 `adb reboot` 重试（默认 ATTEMPTS=3）；本统计按「每次全新 boot 单次」计，不隐藏失败。

## 逐次结果

| 批 | 尝试 | 结果 | 关键信息 |
|---|---|---|---|
| run1 | 1 | APATCH-FAIL(no-result) | 根链 OK（REPLAY-OK / su_ns uid=0），`[late] apatch_start.sh` 后设备失联；`results/.../run1_try1_chain.log` |
| run1 | 2–6 | OK | 5 次 `CHAIN-RESULT=OK`（`results/.../run1_try2..6_chain.log`） |
| run2 | 1–3 | OK | `CHAIN-RESULT=OK` |
| run2 | 4 | ROOT-FAIL(no-result) | CHAIN START 21:49:22，slide=0x9f9c00000；ghostlock 在 FINM WALKORIG 重启；诊断 `run2_try4_diag.txt` |
| run2 | 5–6 | OK | `CHAIN-RESULT=OK` |
| run3 | 1 | ROOT-FAIL(no-result) | CHAIN START 21:55:58，slide=0x1062a00000；ghostlock 在 FINM REBUILD2 重启；诊断 `run3_try1_diag.txt` |
| run3 | 2 | OK | `CHAIN-RESULT=OK` |
| run3 | 3 | ROOT-FAIL(no-result) | CHAIN START 22:00:21，slide=0x18e6800000；ghostlock 在 stage-loop 重启；诊断 `run3_try3_diag.txt` |
| run3 | 4 | OK | `CHAIN-RESULT=OK` |

## 失败原因与具体日志

### A. ROOT-FAIL：ghostlock 根链阶段内核重启（3 次）

现象一致：host 输出只到 `[chain] slide=...`（无 daemon/CHAIN-RESULT）；设备随即重启；诊断抓取时设备已是新 boot
（uptime 0 分钟、Enforcing、`/sys/module/kernelpatch` 不存在、`su` unavailable；旧 boot 的 dmesg/logcat 未保留，无 pstore 访问）。
设备侧 `selc_*.log`（ghostlock 日志，重启后仍在 `/data/local/tmp/replay/`）停在 exploit 的不同阶段：

- **run2 try4**（21:49:22，slide=0x9f9c00000，`selc_214922.log`）— FINM WALKORIG：
  ```
  FINM WALKORIG dup minor=239 'uhid'
  ```
  host 输出全文：
  ```
  == CHAIN START Wed Dec 23 21:49:22 CST 2026 log=/data/local/tmp/replay/selc_214922.log mnt=/data/local/tmp/replay/mnt_214922
[chain] slide=0x9f9c00000
  ```
  诊断：`results/stats-20261223/run2_try4_diag.txt`
- **run3 try1**（21:55:58，slide=0x1062a00000，`selc_215558.log`）— FINM REBUILD2：
  ```
  FINM REBUILD2 nodes=41 ok=41 lastw=8/8
  FINM REBUILD2 rb head.next=0xffffff906d010c90 head.prev=0xffffff9065503aa8
  ```
  host 输出全文：
  ```
  == CHAIN START Wed Dec 23 21:55:58 CST 2026 log=/data/local/tmp/replay/selc_215558.log mnt=/data/local/tmp/replay/mnt_215558
[chain] slide=0x1062a00000
  ```
  诊断：`results/stats-20261223/run3_try1_diag.txt`
- **run3 try3**（22:00:21，slide=0x18e6800000，`selc_220021.log`）— FINM stage-loop：
  ```
  FINM stage-loop enter st=0 (armed=1 waiting=1)
  ```
  host 输出全文：
  ```
  == CHAIN START Wed Dec 23 22:00:21 CST 2026 log=/data/local/tmp/replay/selc_220021.log mnt=/data/local/tmp/replay/mnt_220021
[chain] slide=0x18e6800000
  ```
  诊断：`results/stats-20261223/run3_try3_diag.txt`

归因：`ghostlock_v5.73` exploit 阶段偶发内核重启（此前 19:03/19:17/21:03/21:49/21:55/22:00 等多轮均在
WALKORIG/REBUILD2/stage-loop 出现过同类现象），与 APatch late-load 无关；`run.sh` 的重启重试可覆盖。

### B. APATCH-FAIL(no-result)：APatch 阶段无结果（1 次）

- **run1 try1**（CHAIN START 21:29:26，slide=0x1dda200000，log `selc_212926.log`）：根链已通过，随后进入 APatch 单入口，
  之后 adb 会话中断、无 `CHAIN-RESULT`。host 输出全文：
  ```
  == CHAIN START Wed Dec 23 21:29:26 CST 2026 log=/data/local/tmp/replay/selc_212926.log mnt=/data/local/tmp/replay/mnt_212926
[chain] slide=0x1dda200000
[chain] daemon spawn pid=8862
[chain] shx ready=1 pid=8888 (wait 2s)
[chain] su_ns: -rwxr-xr-x 1 shell shell 2175248 2026-12-23 21:30 /data/local/tmp/su_ns
/dev/pts/24
uid=0(root) gid=0(root) groups=0(root),1004(input),1007(log),1011(adb),1015(sdcard_rw),1028(sdcard_r),3001(net_bt_admin),3002(net_bt),3003(inet),3006(net_bw_stats),3009(readproc),3011(uhid) context=u:r:shell:s0
REPLAY-OK
[chain] su_ns id: uid=0(root) gid=0(root) groups=0(root),1004(input),1007(log),1011(adb),1015(sdcard_rw),1028(sdcard_r),3001(net_bt_admin),3002(net_bt),3003(inet),3006(net_bw_stats),3009(readproc),3011(uhid) context=u:r:shell:s0
[late] apatch_start.sh (single entry): clean /data/adb + official apd late-load ...
  ```
  归档：`results/stats-20261223/run1_try1_chain.log`
- 当时 `stats.sh` 还没有失败诊断采集（run1 后新增），下一轮 `clean_push` 又清掉了 `/data/local/tmp/replay` 与 `/data/adb/ap`，
  该次设备侧 `apatch_start.log` / `selc` / dmesg / logcat 已不可恢复；只有上面的 host 输出。
- run2/run3（10 次）未再出现 APatch 阶段失败；明确 `FAIL(late-*)` 0 次。该次无法区分是 ghostlock 延迟崩溃还是 LKM/APD
  阶段问题；现 `stats.sh` 已在失败时抓取 `apatch_start.log`、最新 `selc` 日志、设备状态、dmesg、logcat APatchD 与
  `/data/adb/ap/log`，供后续复现取证。

## 复现

```
cd projects/root-apatch/manual_replay
SERIAL=3538956564001EV TRIES=6 TAG=run4 sh stats.sh
```
结果：`/tmp/apatch_stats_<TAG>_summary.txt`、`/tmp/apatch_stats_<TAG>_<i>.log`，失败诊断
`/tmp/apatch_stats_<TAG>_<i>_diag.txt`；本报告的三批日志已归档到 `results/stats-20261223/`。
