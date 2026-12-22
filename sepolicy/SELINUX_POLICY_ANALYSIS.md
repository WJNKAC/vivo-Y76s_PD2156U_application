# vivo Y76s SELinux 策略分析

- 设备：vivo Y76s (PD2156U, 3538956564001EV)，Android 11 (Linux 4.14.186+)
- 分析日期：2026-12-16
- 数据来源：**设备上的明文 CIL**（0644，无需 root，无需系统镜像）
  - `/system/etc/selinux/plat_sepolicy.cil`  1,580,288 B
  - `/vendor/etc/selinux/vendor_sepolicy.cil` 1,356,711 B
  - `/vendor/etc/selinux/plat_pub_versioned.cil` 906,909 B
  - `/vendor/etc/selinux/precompiled_sepolicy` 965,039 B（二进制，运行真值）
  - 合并为 `all.cil`（53,184 行、3,960 个 type、24,486 条 allow）

> 方法论：**“策略是数据”——先读锁，再撬门。** 任何“某域能不能做 X”的问题，
> 先 grep CIL，再上设备实验。

## 一、kernel 域（u:r:kernel:s0）的全部 43 条 allow

```
(allow kernel self (capability (sys_nice)))
(allow kernel self (capability (sys_resource)))
(allow kernel self (capability (sys_boot)))
(allow kernel rootfs (dir|file|lnk_file (ioctl read getattr lock ... open search)))
(allow kernel selinuxfs (dir (ioctl read getattr lock open watch watch_reads search)))
(allow kernel selinuxfs (file (ioctl read getattr lock map open watch watch_reads)))
(allow kernel selinuxfs (file (write)))                     ← ★ 允许写 selinuxfs
(allow kernel proc_cmdline (file (ioctl read getattr lock map open watch watch_reads)))
(allow kernel file_contexts_file (file (...)))
(allow kernel rootfs (file (relabelfrom)))
(allow kernel init_exec (file (relabelto)))
(allow kernel init (process (share transition siginh rlimitinh)))
(allow kernel unlabeled (dir (search)))
(allow kernel usbfs (filesystem (mount)))
(allow kernel proc_sysrq (file (write lock append map open)))
(allow kernel tmpfs (chr_file (write)))
(allow kernel self (security (setcheckreqprot)))
(allow kernel sdcard_type (file (read write)))
(allow kernel mediaprovider (fd (use)))
(allow kernel vold (fd (use)))
(allow kernel app_data_file (file (read)))
(allow kernel privapp_data_file (file (read)))
(allow kernel asec_image_file (file (read)))
(allow kernel media_rw_data_file (dir (全权)))
(allow kernel media_rw_data_file (file (全权)))
(allow kernel vold_data_file (file (read write)))
(allow kernel apexd (fd (use)))
(allow kernel apex_data_file (file (read)))
(allow kernel staging_data_file (file (read)))
(allow kernel vendor_apex_file (file (read)))
(allow kernel system_file (file (execute)))
(allow kernel appdomain_tmpfs (file (read write)))
(allow kernel init_exec (file (read getattr map execute open)))
(allow kernel init (process (share)))
(allow kernel init (process (transition)))
(allow kernel init (process (siginh rlimitinh)))
(allow kernel otapreopt_chroot (fd (use)))
(allow kernel postinstall_file (file (read)))
```

**★ 无 `(allow kernel self (capability (sys_module)))`** —— 这就是 EPERM 的根因（两门模型的第一门）。

## 二、`sys_module` 的完整名单（allow，非 neverallow）

```
modprobe          ueventd           vendor_modprobe   init_30_0
init_insmod_sh    mtk_hal_power     system_server_30_0
vendor_init_30_0  wo_epdg_client
```

## 三、`module_load` 的完整名单（allow）

```
(allow ueventd          vendor_file       (system (module_load)))
(allow ueventd_30_0     vendor_file_30_0  (system (module_load)))
(allow vendor_modprobe  vendor_file_30_0  (system (module_load)))
(allow init_30_0        rootfs_30_0       (system (module_load)))
(allow init_30_0        vendor_file_30_0  (system (module_load)))
(allow init_insmod_sh   vendor_file_30_0  (system (module_load)))
(allow vendor_init_30_0 vendor_file_30_0  (system (module_load)))
```

**两门模型**（may_init_module → capable(CAP_SYS_MODULE) → selinux_capable `capability:sys_module`；
再 `security_kernel_read_file(READING_MODULE)` → `system:module_load` + `file:read`）：
**目标域必须同时满足 capability sys_module 和 system module_load。**

政策中 `init` 域**没有** sys_module（它不在名单中）。
`init_30_0` 有 sys_module + module_load（但没有发现进入它的 transition）。

## 四、域转换（kernel → ?）

**kernel 域全部 process 权限只有 3 条：**
```
(allow kernel init (process (share)))
(allow kernel init (process (transition)))
(allow kernel init (process (siginh rlimitinh)))
```

- **没有** `(allow kernel self (process (setexec)))` → **不能 setexeccon**
- **没有** setcurrent / dyntransition
- 唯一：`(typetransition kernel init_exec process init)`

**vmlinux 反汇编验证**（selinux_setprocattr）：写 `/proc/self/attr/exec` 检查
`avc_has_perm(sid=self, tsid=self, class=PROCESS, perm=0x20000=SETEXEC)`；
写 fscreate 检查 0x40000。

**⇒ 从 kernel 域离开的唯一方式是 exec 一个 `init_exec` 类型文件（/init 或 /system/bin/init）——
但那会让进程运行 init 的代码（SecondStageMain 等），不是我们的程序。**

## 五、init 域的能力（若能到达）

```
(allow init self (process (setexec setfscreate setsockcreate)))   ← 有 setexec
(allow init ueventd (process (transition)))                      ← 可转 ueventd
(allow init modprobe (process (transition)))                     ← 可转 modprobe
(allow init shell_exec (file (read getattr map execute open)))   ← 可 exec sh
(allow init toolbox_exec (file (... execute ...)))
(allow init 609 条 allow)
```
init 无 sys_module、无 module_load。

## 六、文件标签（file_contexts）

```
/init                              u:object_r:init_exec:s0
/system/bin/init                   u:object_r:init_exec:s0
/system/bin/ueventd -> init        u:object_r:system_file:s0 (符号链接)
/system/bin/sh                     u:object_r:shell_exec:s0
/system/bin/toybox                 u:object_r:toolbox_exec:s0
/system/bin/awk                    u:object_r:system_file:s0 (真 ELF, 137416 B)
/system/bin/bc                     u:object_r:system_file:s0 (真 ELF, 81376 B)
/vendor/bin/init.insmod.sh         u:object_r:init_insmod_sh_exec:s0
```

## 七、permissive 路线现状

- `CONFIG_SECURITY_SELINUX_DEVELOP=y`（IKCFG，实测）
- `# CONFIG_SECURITY_SELINUX_DISABLE is not set`
- vmlinux 符号表（93,583 符号）中 **无 `sel_write_enforce`**（只有 sel_write_access/bool/...）
- policy 有 `(allow kernel selinuxfs (file (write)))`；`/sys/fs/selinux/enforce` 是 `-rw-r--r-- root root`
- **shell 域写 enforce 被 DAC 拒**（euid=2000，文件 644 root）—— 不是 SELinux 拒
- kernel 域进程若 euid=0（cred 写后）→ 理论可写（DAC 通过 + SELinux allow）

## 八、待验证（一次命中即可）

1. elect 线程被写 cred 后，`/proc/tid/comm` 是否从 `U2000` 变 `U0`
2. `enforce` 是否变 0
3. 变 0 后 → `finit_module` 直接加载 .ko（permissive 下 capability + module_load 都不再拦）

## 九、更正（2026-12-16 晚）：versioned mapping

`/system/etc/selinux/mapping/30.0.cil` 里有：
```
(typeattributeset init_30_0 (init))
(expandtypeattribute (init_30_0) true)
(typeattributeset vendor_file_30_0 (vendor_file))
(typeattributeset rootfs_30_0 (rootfs))
(typeattributeset ueventd_30_0 (ueventd))
(typeattributeset modprobe_30_0 (modprobe))
```
⇒ **所有针对 `*_30_0` 的 allow 实际作用于对应的真实类型。**
⇒ 因此本文件第五节里「init 无 sys_module」的说法**是错的**：
   `(allow init_30_0 self (capability (sys_module)))` 让 **init 有 sys_module**，
   并且 init 有 `module_load` on vendor_file / rootfs。
⇒ 这也解释了 vendor init.rc 用 insmod 加载 /vendor/lib/modules/*.ko 为何能成功。
⇒ 教训：分析 Android 策略必须同时看 `mapping/*.cil`（版本映射），否则 `_XX_0` 属性下的规则会被漏掉。
