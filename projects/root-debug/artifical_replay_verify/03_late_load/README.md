# 03_late_load —— APatch APD 官方 late-load 自动重放

`run.sh`（主机）：`adb reboot` → 01_clean_push → 设备内 `run_chain.sh`（含 APD late-load 与全部自动检查）→ 解析结果；失败重启重试。

```sh
SERIAL=3538956564001EV ATTEMPTS=3 sh run.sh
```

依赖：
- 设备已安装 APatch 管理器（`me.bmax.apatch`）；APD/busybox 从它的 APK 现场提取（`01_clean_push/clean_push.sh`）；
- `root-apatch/work/build/kernelpatch.ko` 已构建（4.14 + `CONFIG_KP_414_COMPAT=y`，含 Y76s policy-load guard 绕过与 magisk 域 translabel）；
- 主机有 `adb`、`unzip`、`python3`；
- 设备 `/data/adb` 初始必须干净（无 `ap/`、`apd`、`modules/`）；链会自行清理并断言，但 LKM 必须未加载（新 boot）。

不做：`apd soft-reboot`（不重启 framework）、Magica adb-root（ro.debuggable=0 不适用）、自挂 su（已移除）。
