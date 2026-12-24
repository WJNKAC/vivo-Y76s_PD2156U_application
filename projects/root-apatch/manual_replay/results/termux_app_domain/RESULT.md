# Termux/APP 域跑链测试（2026-12-24 15:34-15:37）

## 方法
- 全新 boot（无 LKM/root；`/data/local/tmp/replay` 已删；Shizuku 未运行；`/system/bin/su` 不存在；屏幕解锁）。
- 包：`/sdcard/Download/replay_sd_pack`（`pack` + `late`，late 含 APD/busybox/kernelpatch.ko/apatchprobe.zip/sctool）。
  在 Termux 中执行 `sh /sdcard/Download/replay_sd_pack/termux_setup.sh`，复制到
  `~/replay_sd_pack` 并 chmod（`copy_rc=0`、`chmod_rc=0`）；Termux 进程域
  `u:r:untrusted_app_27:s0:c97,c257,c512,c768`，uid `10353`。
- 先跑探针 `termux_probe.sh`，再按原样跑 `sh ~/replay_sd_pack/pack/run_chain.sh`（记录到 `termux_chain.log`）。

## 结果：APP 域原样跑不通
`termux_chain.log`：
```
== CHAIN START ... log=/data/local/tmp/replay/selc_153432.log ... uptime=s
Bad system call (core dumped)
CHAIN-RESULT=FAIL(no-slide)
CHAIN_RC=1
```
`pslide3` 在 APP 域被 **seccomp SIGSYS**（Bad system call）直接杀掉，链在 `pslide3` 失败，未进入
ghostlock/overlay/APatch。`uptime=s` 为空是因为 `/proc/uptime` 也被 SELinux 拒绝。

## APP 域实测限制（untrusted_app_27，Seccomp=2，NoNewPrivs=0，perf_event_paranoid=-1）
### 设备/文件
- 允许：`/dev/ashmem`（open_rw=0）、`/dev/null`、`/sdcard` 读写、`$HOME` 读写、执行 home 下的
  `pslide3`（exec 成功，死于 perf 的 SIGSYS）、`/proc/sys/kernel/random/boot_id`、`/proc/meminfo`。
- 拒绝：`/dev/uhid`（DAC：root:uhid 660；APP 也没有 uhid 组；SELinux）、`/dev/ion`、`/dev/uinput`、
  `/dev/alarm`、`/proc/misc`、`/proc/uptime`、`/proc/kallsyms`、`/proc/modules`、
  `/proc/sys/kernel/modprobe`、`/proc/sys/kernel/kptr_restrict`、`/data/local/tmp`（即使目录 0777 也
  SELinux 拒绝）、`/data/adb`。
- 因此 O1/验收里的 `/proc/misc` M1 校验、`/data/local/tmp` RUNDIR、`/dev/uhid` fake open 都不能在
  APP 域直接做；`KS_ION` 也无效（/dev/ion 拒绝）。

### seccomp 直接拒绝的系统调用（实测 `sysprobe`/`sysprobe2`，全部 SIGSYS rc=159）
`perf_event_open`, `sched_setattr`, `setresuid`, `setresgid`, `setgroups`, `capset`, `mount`, `unshare`,
`init_module`, `finit_module`。
- 这些正是链的核心：pslide3/ghostlock 用 perf + sched_setattr；ghostlock 用 setresuid/setresgid/capset；
  rd_install_root 用 mount/unshare；APatch late 用 finit_module/init_module。
- **seccomp 过滤器是 per-thread 且随 fork/exec 继承，不会被 euid0 自动移除**；即使未来通过别的路径拿到
  euid0，同一个 APP 线程/子进程仍调不了这些syscall。要跑现链必须换到非 APP 的 seccomp 域（ADB shell /
  Shizuku shell / 其它 root daemon），或做“无 perf/无受禁 syscall”的利用重写并在内核层切换域。

## 还缺什么（按优先级）
1. **非 APP 域执行器（决定性）**：需要 ADB shell / Shizuku(shell) / root daemon 来跑 pslide3/ghostlock/
   APatch late。纯 Termux APP 域无法绕过 seccomp；`moe.shizuku.privileged.api` 已安装但新 boot 后
   `pidof` 为空，启动它需要 ADB/root；启动后链是 shell 域（不是 APP 域）。`/system/bin/su` 在新 boot 也
   不存在（无 LKM）。
2. **允许的 misc 设备路径**：APP 可开 `/dev/ashmem`；`/dev/uhid`/`/dev/ion` 不可。若仍要在 APP 域（假设
   seccomp 问题解决）需要新增 `KS_ASHMEM`/路径选项，fake 节点 minor 用 107（当前硬编码 uhid 239 或
   ion 127），并验证 ashmem 路径的 fake open/read。
3. **/data/local/tmp 路径解耦**：`run_chain.sh` 的 RUNDIR、`/data/local/tmp/su_ns`、`ghost_env.override`、
   `lateprobe.log`；`apatch_start.sh` 的 LOG/push_info；ghostlock 内 `/data/local/tmp/{rootd.log,ctx.log,
   child_alive,rdbusy,rd-upper,rd-work,rd_result,root-debug,ghchild_alive}` 和 test module 的
   `/data/local/tmp/replay/lateprobe.log`。APP 域只能写 home/SD；需要把前置路径改到 home，root 后再
   处理模块固定路径（或模块重建）。
4. **SELinux 受限 proc**：`/proc/misc`、`/proc/uptime`、`/proc/kallsyms`、`/proc/modules`、
   `/proc/sys/kernel/modprobe`；`sdcard`/home 正常。M1（/proc/misc）、O3 的 modprobe 恢复、运行时间
   记录在 APP 域都受影响；需要 shell/root/permissive 或改走可访问来源。
5. **包与权限**：SD 包必须带 `late/`（APD/busybox/kernelpatch.ko/apatchprobe.zip/sctool）；SD 复制后
   要 chmod 可执行；Termux 需 `termux-setup-storage` 读 SD。这些步骤已实测成功（copy_rc=0）。
6. **`/proc/sys/kernel/modprobe`** 在 APP 域即使能到 O3 也不能直接读写；O3 的 sysctl restore 需要在
   root/shell/permissive 下做（当前链从 adb shell 跑没问题）。
7. **`/data/local/tmp` 等硬编码**：即使给 APP 一个 root 进程，`rd_install_root` 用的 upper/work 仍在
   `/data/local/tmp`，且 `mount` 被 seccomp；所以不是“补一个 chmod/路径”能解决。

## 结论
- **纯 Termux APP 域跑现链：不行**。第一失败点是 `pslide3` 的 `perf_event_open` 被 seccomp SIGSYS；即使
  替换 slide 方法，ghostlock/APatch 还会撞上 `sched_setattr/setresuid/setresgid/capset/mount/unshare/
   init_module/finit_module` 以及 `/dev/uhid`、`/data/local/tmp`、`/proc/misc` 等 SELinux 限制。
- 现链需要 **shell/ADB/Shizuku 域**（之前已验证 adb shell 可完整通过）；Termux 想“点一下跑链”必须通过一个
  shell 域 helper 或重写利用，不能只在 APP 域改路径。
- 若用户要求“仅 Termux 且纯 APP 域”，下一步应先确认是否接受 Shizuku/ADB helper；否则要立项改
  pslide3/ghostlock 与 APatch late 的 syscall/路径依赖（大改）。
