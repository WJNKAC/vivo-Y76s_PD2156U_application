# 5 轮完整 root-APatch 链回归（v5.82 基线，fresh clean_push）

每轮均为：work/run.sh → 重启 → clean_push（fresh）→ 完整 run_chain（root-only → APatch late-load/LKM → su/APD/module/manager）→ Coolapk → cleanup_tmp。

| 轮次 | CHAIN-RESULT | LKM | APatch su | Coolapk pid | crash | ashmem AVC |
|---|---|---|---|---|---|---|
| 1 | OK | 有 | u:r:magisk | 9373 | 无 | 无 |
| 2 | OK | 有 | u:r:magisk | 9404 | 无 | 无 |
| 3 | OK | 有 | u:r:magisk | 9361 | 无 | 无 |
| 4 | OK | 有 | u:r:magisk | 9388 | 无 | 无 |
| 5 | OK | 有 | u:r:magisk | 9381 | 无 | 无 |

- 每轮 `CHAIN-RESULT=OK ... late_load=ok su=ok module=ok apd=ok`；
- `Enforcing`，boot_id 与 UUID ashmem 节点后缀一致；
- 无 AndroidRuntime crash、无 ashmem AVC。

## 全新 push 失败根因

fresh `clean_push` 只把 busybox 放到 `pack/late/busybox`，没有放到 ghostlock daemon 需要的 `pack/busybox`；
`ghostlock` 报 `busybox=-1`，`daemon spawn` 后子进程 execl 失败，rd_daemon 未运行，rd.req 无人处理，
因此 `shx ready=0` → `CHAIN-RESULT=FAIL(no-shx)`。已在 `clean_push.sh` 中同时推送设备侧 `pack/busybox`，5/5 通过。

## 权限与清理

- `apatch_start.log`、`shx_*.log`、`lateprobe.log`、`rd.log` 等 root 生成的日志为 0666（可读写）；
- `selc_*.log` 为 0644（可读）；`replay` 目录 0777；
- 每轮后 `work/tools/cleanup_tmp.sh` 清掉 root 产生的 `del_me`/`prod-*`/`rd-upper`/`rd-work`/`rdbusy`/`rd_result` 等；
- 最终 `/data/local/tmp` 只剩 `replay/`（0777）与 `su_ns`，无 root 独占目录。
