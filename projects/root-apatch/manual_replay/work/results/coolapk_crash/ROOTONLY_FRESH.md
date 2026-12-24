# 根/ghostlock-only 新进程对照（2026-12-24 17:52）

- 新 boot（clean、Enforcing、no-LKM）→ 只跑 ghostlock root 链（不跑 APatch
  late-load、不加载 kernelpatch）→ `setenforce 1` → **force-stop 后重新启动**酷安。
- 结果：酷安仍崩，audit 明确 `avc: denied { open } path="/dev/ashmem" ... app=com.coolapk.market`；
  `/dev/ashmem` 与 `/dev/ashmem4d...` 都还存在，`/sys/module/kernelpatch` 不存在。
- 说明：**根/ghostlock 状态本身就足以让新启动的酷安走 `/dev/ashmem` 并触发 stock 的 SELinux 拒绝**；
  APatch LKM 不是必要条件。之前“root-only 正常”的对照无效，因为酷安进程是 clean boot 时启动的旧进程，
  没有 force-stop/重启；已删除该旧对照文件。
- 当前仍未解释：clean boot 的酷安为何不触发该 ashmem 路径（root 后新进程却触发）。
  注意 clean boot 存在 `/dev/ashmem4d...`（label `ashmem_libcutils_device`），
  需继续检查根/ghostlock 是否改变 libcutils 的路径选择或 `/dev/ashmem*` 布局。


补充（17:58）：后续 root-only 新进程重复 5/5 正常（见 ROOTONLY_5X.md）；17:46/17:52 的两次崩溃不能稳定复现，root-only 结论为“间歇性”，不再声称 root 必然触发。
