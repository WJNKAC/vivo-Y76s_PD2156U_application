# APatch 注入后的 SELinux policy 与原版差异

2026-12-24 对比：stock live policy（新 boot 仅 ghostlock root-only、无 APatch/LKM）vs 注入后 live policy
（完整 v5.80 链后，APatch late-load/LKM）。

- 规则总数：stock **52,223** → post **53,252**；**removed = 0**，**added = 1,029**（纯追加）。
- 其中 **1,025 条**含 `magisk`（Magisk 域/类型/规则、`permissive magisk`、`allowxperm`、
  各 service manager 访问 magisk 等）。
- **除 Magisk 域外的差异只有 4 条**，全是 `kernel` 域：
  ```
  allow kernel adb_data_file file { ... 全部 file 权限 ... }
  allow kernel dev_type file { read write }
  allow kernel file_type file { read write }
  allow kernel fs_type file { read write }
  ```
  第 1 条很宽（含 execute/unlink/rename 等），值得单独审计。
- **没有删除任何规则**；**没有 `untrusted_app`/`system_app`/`platform_app` 规则变化**；
  **没有 ashmem 规则变化**。
- 原版与注入后都有：
  ```
  allow untrusted_app_27 ashmem_device chr_file { ... open ... }
  allow untrusted_app_25 ... open ...
  allow domain ashmem_device chr_file { ioctl read write getattr lock append map }  # 无 open
  ```
  两者都**没有** `untrusted_app` open `/dev/ashmem` 的稳定规则。
- 因此酷安崩溃**不能归因于“APatch 删掉了 app 的 ashmem allow”**；该 allow 在原版中也不存在。
  对照：root-only + setenforce 1（无 LKM）打开酷安成功；完整链（含 LKM）后崩溃。
  触发点仍需在 **APatch LKM 的运行时行为**（AVC/`avc_policy`/`memfd` fallback 等）继续定位。

完整 policy/规则/差异：`work/results/selinux_policy/`。
