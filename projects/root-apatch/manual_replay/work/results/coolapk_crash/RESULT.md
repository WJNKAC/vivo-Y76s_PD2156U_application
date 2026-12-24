# 打开酷安崩溃：不是酷安自身，是链后 all-app `/dev/ashmem` 被 SELinux 拒绝

## 现象（16:43-16:45，16:38 完整链之后）
- `com.coolapk.market` 启动即崩，stack：
  `MyApplication.onCreate` → `DownloadStore` → `SQLiteCursor.getCount` →
  `CursorWindow.nativeCreate` → `could not allocate CursorWindow ... error -13 (EACCES)`。
- logcat 明确：`CursorWindow: ashmem_create_region() failed: errno=13`。
- 不是酷安 DB 损坏：同一时段 `com.vivo.gallery`、`com.vivo.car.networking`、
  `com.iflytek.inputmethod` 也因为同一原因崩。
- 审计：`avc: denied { open } ... path="/dev/ashmem" ... tcontext=u:object_r:ashmem_device:s0
  ... scontext=u:r:untrusted_app...`；还有 `system_app`、`platform_app`（包括 `me.bmax.apatch` 自己）。
- 链后 `/dev/ashmem` 仍是 `crw-rw-rw-`；DAC 正常，拒绝来自 **SELinux policy**。

## 对照
- 16:47 全新 boot（无 LKM/无链、Enforcing）：启动酷安成功，主界面在前台，无 crash、无 ashmem AVC；
  见 `clean_boot_control_*.txt`。
- 16:38 完整链（ghostlock v5.80 + APatch late-load、LKM）后：AVC 立刻从 16:38:39 开始（manager 启动时），
  应用域均被拒；酷安随后启动崩溃。
- 结论：问题来自 **链的 APatch late-load/LKM 之后的 SELinux 策略状态**，不是酷安，也不是数据库/包损坏；
  **所有使用 CursorWindow/ashmem 的应用都会崩**。若修复，不应只针对酷安。

## 根因修正（17:20-17:27）
后续 policy 对比发现：stock 与 APatch post policy 的 app/asmem 规则**完全相同**，post 是 stock 的纯超集
（+1029，removed 0）；stock 本身就没有 `untrusted_app` open `/dev/ashmem` 的规则。
因此**不能归因于“APatch 注入删掉 app ashmem allow”**。对照：root-only+setenforce 1（无 LKM）酷安正常，
完整链（含 LKM）崩溃。触发与 **APatch LKM 运行时行为**相关，尚需继续定位。
详见 `../selinux_policy/RESULT.md` 与 `../../docs/SELINUX_POLICY_DIFF.md`。

## 根因判断（早期记录，已被上面的 policy 对比修正）
- 直接原因：SELinux policy 不再允许 app 域打开 `/dev/ashmem`（AVC `open`），
  `ashmem_create_region` 返回 EACCES(-13)，CursorWindow 分配失败，Java 层异常退出。
- 时间点：链日志 `apd::late_load: SELinux set to enforcing`、policy-load guard bypassed、
  `Re-privilege apd profile after injecting sepolicy`；AVC 随即出现。ghostlock 自身只把 SELinux 置 permissive，
  APatch late-load 才把它恢复 enforcing 并注入/加载 policy。**问题在 APatch/LKM 的策略注入/加载，至少是
  policy 缺少 app 域对 `ashmem_device:chr_file` 的 allow**；需在 APatch/LKM 侧修，不应靠酷安 workaround。
- 可能的临时验证/绕过（未在本次修改设备）：
  - `setenforce 0` 可立即让 app 重新打开 `/dev/ashmem`，但降低安全性；
  - 或在 late 后用 `/data/adb/ap/bin/magiskpolicy --live` 追加
    `allow { untrusted_app untrusted_app_27 system_app platform_app ... } ashmem_device:chr_file
    { open read write getattr ioctl map }`，验证是否仅缺这一条 allow；
  - 正式修复应让 APatch 注入的 policy 保留原厂 policy 的 app/ashmem allow（并排查 policy-load guard/
    sepolicy 注入的规则来源）。
- 验收建议：链后必须加 **app smoke test**（启动酷安 + 图库/输入法），并检查 ashmem AVC 为 0；
  21/21 只测了链自身，没有测普通应用。

## 关联与边界
- 这与此前 16:13 的 `unmap_page_range` 页表 panic 是两类独立故障：本次是用户态 app 的 SELinux EACCES，
  没有 kernel Oops；16:13 是内核页表损坏。两者都在完整链后出现，需要分别修。
- 文件：`crash_buffer.log`（完整 crash buffer）、`coolapk_ashmem_excerpt.log`（AVC/CursorWindow）、
  `chain_state_avc.log`、`clean_boot_control_*`、`package.txt`。
