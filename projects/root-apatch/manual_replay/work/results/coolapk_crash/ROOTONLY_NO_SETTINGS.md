# 2026-12-24 19:11：root-only 链后不加任何设置，酷安直接崩溃

- clean boot（Enforcing、no-LKM）上，从 /data/local/tmp 直接跑 v5.80 的 root-only 链
  （rootonly_base.sh，不跑 APatch late、不加载 kernelpatch、不执行 setenforce）。
- 链成功后实际状态：`Enforcing`、`no-LKM`；没有做任何额外的属性/设置/删除。
- 直接 force-stop 后 monkey 启动酷安：**崩溃**，AVC
  `app=com.coolapk.market open /dev/ashmem`，errno=13。
- 随后 reboot 回 clean boot（Enforcing、no-LKM），同样 force-stop/启动酷安：**正常**，pid 存在，无 AVC/crash。
- 说明：本 boot 的 v5.80 root-only 链本身就把 SELinux 留在 Enforcing，所以这里“恢复 SELinux”
  不是一个实际的 permissive→enforcing 切换测试；能确认的是 **仅跑 root-only 链、不加额外设置就足以触发酷安崩溃**
  （本次 2 个进程均崩溃）。root-only 以前也出现过 5/5 正常，故仍属间歇可复现。
