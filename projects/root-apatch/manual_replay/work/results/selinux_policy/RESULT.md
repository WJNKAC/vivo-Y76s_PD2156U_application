# SELinux policy injected by APatch vs stock (2026-12-24 17:20-17:23)

## 方法
- Stock live policy：新 boot 仅跑 ghostlock root-only（不加载 APatch/LKM），`su_ns -c` 读 `/sys/fs/selinux/policy`
  → `stock_live.policy`（965075B），`apd sepolicy --load ... --print-rules` → `stock_live_rules.txt`。
- Post-injection live：完整 v5.80 链（APatch late-load/LKM）后同样读 `/sys/fs/selinux/policy`
  → `post_live.policy`（979398B），同法打印 → `post_live_rules.txt`。
- 对照：`/vendor/etc/selinux/precompiled_sepolicy` 打印（`stock_rules`）与 stock live 仅差 1 行
  `dontaudit adbd su process { dyntransition }`；其余一致。

## 规则集合差异（排序去重后）
| | 规则数 |
|---|---:|
| stock live | 52223 |
| post-APatch live | 53252 |
| **removed（只在 stock）** | **0** |
| **added（只在 post）** | **1029** |
| 其中含 `magisk` 字样 | **1025** |
| 不含 `magisk` 字样 | **4** |

- **没有任何原规则被删除**；链路注入是 **纯追加**（至少从 `--print-rules` 的持久规则看）。
- 非 Magisk 的 4 条新增，全是 **kernel 域**：
  1. `allow kernel adb_data_file file { ioctl read write create getattr setattr lock relabelfrom relabelto append map unlink link rename execute quotaon mounton audit_access open execmod watch watch_mount watch_sb watch_with_perm watch_reads execute_no_trans entrypoint }`
  2. `allow kernel dev_type file { read write }`
  3. `allow kernel file_type file { read write }`
  4. `allow kernel fs_type file { read write }`
- 其余 1025 条都是 Magisk 域/类型/规则（`type magisk`、`magisk_file`、`permissive magisk`、
  `allow/allowxperm ... magisk ...`、`allow {servicemanager,vndservicemanager,hwservicemanager} magisk ...`）。
  没有新增/修改 `untrusted_app`、`system_app`、`platform_app` 的规则；没有 ashmem 相关变化。

## 与 app 崩溃的关系（重要修正）
- Stock 和 post 的 app/asmem 规则相同：
  - `allow untrusted_app_27 ashmem_device chr_file { ioctl read write getattr lock append map open watch watch_reads }`
  - `allow untrusted_app_25 ...` 同上
  - `allow domain ashmem_device chr_file { ioctl read write getattr lock append map }`（**没有 open**）
  - `untrusted_app` **没有** `/dev/ashmem` 的 open allow。
- 所以 **“APatch 注入后删掉了 app 的 ashmem allow / 导致酷安崩溃”这个之前的推断不成立**：
  post 没有删除任何规则，app/ashmem 规则与 stock 完全一致；stock 本身就不允许
  `untrusted_app` open `/dev/ashmem`。
- 对照实验：
  - clean boot（无链、Enforcing）和 **root-only + setenforce 1（无 APatch LKM）** 下打开酷安成功、无 ashmem AVC；
  - 完整 v5.80 链（含 APatch LKM/late-load）后酷安/图库/车联网/输入法崩溃，出现 ashmem AVC。
  - 因此 **触发因素是 chain 的 APatch late-load/LKM 运行状态**，但**不是这份持久 policy 的 app 规则差异**；
    需要继续查 LKM 的运行时行为（包括 KernelPatch `avc_policy`/AVC hook、是否改变 app 走 ashmem 的路径/`memfd` fallback），
    以及是否有未在 `--print-rules` 体现的 in-memory policy。
- 另：非 Magisk 的 4 条 `allow kernel file/dev_type/fs_type` 很宽（尤其 `kernel adb_data_file` 含 execute/unlink 等）；
  这是除 Magisk 域外唯一差异，值得单独审计，但它不是 app 域规则，不能直接解释 app 打开 ashmem 被拒。

## 文件
- `stock_live.policy`, `post_live.policy`：二进制 SELinux policy。
- `stock_live_rules.txt.gz`, `post_live_rules.txt.gz`：完整规则。
- `policy_added.txt`（1029 行）、`policy_added_nonmagisk.txt`（4 行）、`policy_removed.txt`（0 行）。
