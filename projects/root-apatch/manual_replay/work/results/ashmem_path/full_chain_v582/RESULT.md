# v5.82 完整 root-APatch 链 + APatch LKM 最终验证

## 结果：通过

- 执行完整 `run_chain.sh`（root-only → APatch late-load / LKM → APatch su / APD / module / manager），不是单独 root-only；
- `CHAIN-RESULT=OK daemon=9229 ... late_load=ok su=ok module=ok apd=ok`；
- `APATCH-START=OK mode=clean`；
- `/sys/module/kernelpatch` 存在，`KernelPatch LKM ready`；
- `/system/bin/su -c id`：`uid=0(root) context=u:r:magisk:s0`；
- 链后 boot_id = `57ee3e5e-4e86-48e8-8154-110153eb1bf8`，真实 UUID 节点后缀同为 `57ee3e5e-...`；
- `getenforce=Enforcing`，无 LKM 之外的额外设置、无 policy 修改、无临时 allow。

## 酷安

- 完整链后启动 `com.coolapk.market`：
  - pid `9942` 存在；
  - 进程状态正常，无 AndroidRuntime crash；
  - logcat 中无 `ashmem_create_region` 错误、无 ashmem AVC；
  - Coolapk 运行在 `u:r:untrusted_app`。

## 最小 App 复核

- `boot_id` 与 UUID 节点一致；
- direct open `/dev/ashmem`：EACCES(13)；
- direct open `/dev/ashmem57ee...`：成功；
- CursorWindow：**PASS**；
- SQLite：**PASS**。

## 结论

v5.82 的 boot_id 修复在**完整 root-APatch 链、APatch LKM 已加载、APatch su/APD/module/manager 正常**的条件下成立；酷安可以正常启动。上一轮 `apatch_start` 失败是单步 root-only 直接拷贝 `/data/adb` 的路径问题；完整链的 APatch late-load 路径本身工作正常。
