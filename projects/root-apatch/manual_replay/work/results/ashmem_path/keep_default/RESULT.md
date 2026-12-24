# 默认 keep 重放验证（no-shx，完整 root-APatch 链）

## 1. 已有 /data/adb 保留

- 默认 `work/run.sh`（不传 `--fresh`）跑完整链：`CHAIN-RESULT=OK ... payload=ok late_load=ok su=ok module=ok apd=ok`；
- 链前 `/data/adb/apd` md5=93e53ab87c3242cd9d880e652b3ea6a0，`/data/adb/modules/apatchprobe` 存在；
- 链后 apd md5 不变，`/data/adb/modules` 仍在，`/data/adb/ap` 仍在；
- 未清空 `/data/adb`，APatch 授权/APD 状态保留；
- 酷安 pid 9212 正常，LKM、Enforcing、无 crash。

## 2. 全新 /data/adb（不存在）默认 keep 仍可启动

- 测试前将原 `/data/adb` 移到 `/data/adb.authbak`，使 `/data/adb` 缺失；
- 不传 `--fresh`，直接默认 `work/run.sh`；
- `apatch_start.sh` 默认 keep 检测到 `/data/adb` 不存在后创建目录并补装 APD：
  - `CHAIN-RESULT=OK daemon=8535 payload=ok late_load=ok su=ok module=ok apd=ok`；
  - LKM、Enforcing、APatch su 正常；
  - `/data/adb/apd`、`/data/adb/apache`、`/data/adb/modules` 正常建立；
- 测试后已恢复原 `/data/adb.authbak` 到 `/data/adb`。

## 3. 显式 --fresh 选项

- `sh work/run.sh --fresh`：`CHAIN-RESULT=OK daemon=8541 payload=ok late_load=ok su=ok module=ok apd=ok`；
- 说明 `--fresh` 仍可显式清理 `/data/adb` 后重放；
- 测试后已恢复原 `/data/adb.authbak` 到 `/data/adb`。
