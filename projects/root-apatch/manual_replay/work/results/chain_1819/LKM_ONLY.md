# 18:21-18:23：杀掉 APatch manager/APD 后，LKM 在场仍使酷安崩溃

- 18:21 完整 v5.80 链成功（LATE-LOAD/SU/MODULE/APD=OK，LKM 已加载）。
- 先 `am force-stop me.bmax.apatch`，manager 消失；APD 仍在。
- 再通过官方 `su -c` kill APD（`killall apd`）；确认 `pidof apd=`、`pidof me.bmax.apatch=`。
- **LKM 仍为 `/sys/module/kernelpatch` 存在**；此时 force-stop/重启酷安：
  - 仍崩溃；AVC `app=com.coolapk.market open /dev/ashmem`；
  - `CursorWindow: ashmem_create_region() failed errno=13`。
- 所以触发不是 APatch manager，也不依赖 APD 当前进程；**剩下的是 kernelpatch LKM 及其运行时状态**。
- 对照：root-only（无 LKM）多次新进程正常；policy diff 无 app 规则变化。
- 当前未定位 LKM 的哪一段逻辑（AVC hook/avc_mode/selinux_hide/seccomp/其它）改变了 app 的 ashmem 路径；
  下一步需围绕 LKM 运行时继续。

补充（18:25）：尝试不经过 APatch late-load、直接在 root-only（无 LKM）root shell 里 `insmod` kernelpatch.ko，
结果 `insmod: failed to load ... Operation not permitted`（SELinux 仍 Enforcing，root shell 不能写 enforce），
无法得到“LKM-only + stock policy”对照；因此 LKM 与 APatch policy 注入目前仍耦合。
