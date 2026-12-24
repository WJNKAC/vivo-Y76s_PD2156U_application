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
- 结论：问题只在完整链（含 APatch late-load/LKM）后出现，不是酷安自身，也不是数据库/包损坏；
  直接近因是 app 打开 `/dev/ashmem` 被拒。policy 对比见下，**不能归因于注入规则改动**。

## 根因修正（17:20-17:27）
后续 policy 对比：stock 与 APatch post policy 的 app/ashmem 规则**完全相同**，post 是 stock 的纯超集
（+1029，removed 0）；stock 本身就没有 `untrusted_app` open `/dev/ashmem` 的规则。
因此**不能归因于“APatch 注入删掉 app ashmem allow”**。
详见 `../selinux_policy/RESULT.md` 与 `../../docs/SELINUX_POLICY_DIFF.md`。

## 当前判断
- 直接近因：`untrusted_app` open `/dev/ashmem` 被 SELinux 拒绝（AVC），`ashmem_create_region` EACCES(-13)；
  这是 stock policy 就存在的行为，不是 APatch 注入规则删掉的。
- 触发对照：
  - clean boot + Enforcing：酷安正常；
  - **root-only（ghostlock，无 APatch LKM）+ setenforce 1**：酷安正常；
  - 完整链（含 APatch LKM/late-load）：酷安/图库/输入法崩溃，AVC 出现。
  - 因此与 **APatch LKM/late 的运行时行为**相关，但当前 **policy --print-rules 差异没有 app 规则变更**；
    需要继续查 LKM 的 AVC hook/`avc_policy`、app 的 ashmem/memfd 路径或未在 `--print-rules` 体现的 in-memory 状态。
- 临时绕过：`setenforce 0`，或追加 app ashmem allow 只能验证；不是根因修复。
- 验收建议：链后增加 **app smoke test**（酷安 + 图库/输入法）并检查 ashmem AVC 为 0。

## 关联与边界
- 这与此前 16:13 的 `unmap_page_range` 页表 panic 是两类独立故障：本次是用户态 app 的 SELinux EACCES，
  没有 kernel Oops；16:13 是内核页表损坏。两者都在完整链后出现，需要分别修。
- 文件：`crash_buffer.log`（完整 crash buffer）、`coolapk_ashmem_excerpt.log`（AVC/CursorWindow）、
  `chain_state_avc.log`、`clean_boot_control_*`、`package.txt`。
