# 无 shx daemon/socket 的完整 root-APatch 链

方案：ghostlock root daemon 通过 `rd.req` 直接执行 `pack/root_payload.sh`；
root payload 调用 `apatch_start.sh` 做官方 APD late-load；之后统一使用 `/system/bin/su`。
`run_chain.sh` 不再启动 shx srv、不创建 shx socket、不复制/调用 su_ns。

## 结果

| 轮次 | CHAIN-RESULT | LKM | su | 酷安 pid | crash | ashmem AVC |
|---|---|---|---|---|---|---|
| 1 | OK（payload=ok） | 有 | u:r:magisk | 未单独采集 | 未单独采集 | 未单独采集 |
| 2 | OK（payload=ok） | 有 | u:r:magisk | 9367 | 无 | 无 |
| 3 | OK（payload=ok） | 有 | u:r:magisk | 9343 | 无 | 无 |
| 4 | OK（payload=ok） | 有 | u:r:magisk | 9362 | 无 | 无 |
| 5 | OK（payload=ok） | 有 | u:r:magisk | 9356 | 无 | 无 |

- 每轮 `CHAIN-RESULT=OK daemon=... payload=ok late_load=ok su=ok module=ok apd=ok`；
- 全程 `ps` 中没有 `shx` 进程，也没有 `rd_daemon` 之外的 shx socket；
- 第 2–5 轮酷安正常启动，无 AndroidRuntime crash、无 ashmem AVC；
- 日志：`root_payload_*.log` 和 `root_payload.result` 为 0666，`apatch_start.log` 0666，`replay` 0777。

## 文件

- `pack/root_payload.sh`：root payload；
- `pack/run_chain.sh`：改为直接投递 payload，移除 shx/su_ns 引导；
- `work/tools/cleanup_tmp.sh`：清理 root-owned tmp 并设置日志权限。
