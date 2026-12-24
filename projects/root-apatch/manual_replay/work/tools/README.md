# 调试工具目录

`pack/` 只保留当前 root-APatch 基线（ghostlock v5.82 + 完整 run_chain/APatch late-load 链）。
非基线版本和调试 env 放在本目录，不随 `clean_push.sh` 推送。

## 目录

- `ghostlock/`：历史/调试 ghostlock 二进制（v5.73–v5.81d、v5.83）。v5.82 基线在 `pack/ghostlock_v5.82`。
- `env/`：调试 env（`ghost_env.o3debug.sh`、`ghost_env.v582.sh`、`ghost_env.v583.sh`）。
- `../ab/*.env`：既有 A/B env；这些 env 引用的旧 ghost 二进制现在在 `ghostlock/`。
- `../ashmem_path/minimal_app/`：最小 ashmem/CursorWindow 探测 App 源码与 APK 构建产物。

## A/B 使用方式

当前 `pack/` 默认自动加载 `ghost_env.final.sh`（v5.82 基线）；
`work/ab/*.env` 或 `work/tools/env/*.sh` 作为 override 时需要对应 ghost 二进制。
实验时不要改本地 `pack/` 基线；先按基线 clean_push，再把变体复制到设备侧 pack，
并推送对应 env override（`clean_push.sh` 会重建 `/data/local/tmp/replay`，所以顺序不能反）：

```sh
sh clean_push.sh
adb push work/tools/ghostlock/ghostlock_v5.80 /data/local/tmp/replay/pack/
adb push work/tools/env/ghost_env.v582.sh /data/local/tmp/replay/pack/ghost_env.override
adb -s 3538956564001EV shell "sh /data/local/tmp/replay/pack/run_chain.sh < /dev/null"
```

注意：pack 默认基线与完整 APatch 链验收使用 v5.82，不要把调试版本留在 pack 中冒充基线。
