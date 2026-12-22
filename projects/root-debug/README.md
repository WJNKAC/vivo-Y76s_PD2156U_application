# root-debug — GhostLock Y76s root 固定流程

三个二进制 + 一组脚本：

| 文件 | 作用 |
|---|---|
| `ghostlock` | 提权（FINM 桥：root + permissive）。root 后 `exec su -d`（KS_SUD） |
| `su` | `-d` = daemon（绑 `@rootd`，收命令 → `sh -c "cmd; exec su -d"` 自愈）；无参 = 客户端（`-c "cmd"` / shell） |
| `busybox` | arm64 静态 busybox（NDK r24，取自 Y66i 项目），overlay 挂到 `/system/xbin` |
| `run.sh` | 设备侧一键：提取 → chmod → 取 slide → ghostlock → 等 `@rootd` → `su -c rootstage.sh` |
| `rootstage.sh` | 以 root 跑：busybox overlay/tmpfs 挂 `/system/xbin`（+ 可选 insmod test.ko） |
| `adb_run.sh` | 主机侧：push + 跑 run.sh |

## 用法

```
SERIAL=3538956564001EV ./adb_run.sh
# 之后：
adb shell "/system/xbin/su -c 'id'"
adb shell "/system/xbin/su -c 'insmod /data/local/tmp/test.ko'"
```

## 注意 / 已知限制

- **fork 不可用**：root 后（cred 改写后）`fork()` 会 panic（KS_FORKT2/KS_FORKT3 两次复现）。
  ⇒ su daemon 全程 **不 fork**：daemon 收到命令后 `exec sh -c "cmd; exec su -d"` 自愈（下一条命令前重新绑回 `@rootd`）。
- **root 是进程级 + 运行时状态**：设备重启即失效（KASLR slide 变；permissive 复位）。
- 若 `@rootd` 起不来：看 `/data/local/tmp/root-debug/sel.log`（ghostlock 的 FINM 日志）。
- 待验证：`exec` 之后新进程里 `fork()` 是否恢复正常（若能，可换成 gl_root.c 那样 fork 版 daemon）。

## Superuser su（always-allow，调试用）

- 来源：`refs/Superuser`（phhusson/Superuser）的 `jni/su`；说明镜像：`docs/refs/Superuser_README.md`（refs/ 本体不进 git）。
- 补丁（2 处，源码在 `su-src/`，副本）：
  1. `su.c`：`dballow = database_check(&ctx); dballow = ALLOW;` —— 默认允许，不走客户端申请；
  2. `su.c`：`su_main()` 直接 `return su_main_nodaemon(...)` —— 不走 daemon（Y76s fork 不可用）。
- 构建：`aarch64-linux-gnu-gcc -static ...`（见 su-src；libselinux/cutils 用 stub）。
- 产物：`su`（1.7MB 静态）→ rootstage 装到 `/system/xbin/su`（chown 0:0, chmod 4755 setuid）。
- `sudaemon`：本项目自写的引导 daemon（@rootd，`exec sh -c "cmd; exec sudaemon -d"`）；只用来跑 rootstage。
- 流程：ghostlock → root → exec sudaemon -d → run.sh: sudaemon -c 'sh rootstage.sh' →
  rootstage: busybox overlay + setuid su 安装 → 之后 `su -c "..."` 可反复用（setuid root）。

## 归档与 git 约定（2026-12-22）

- 旧版迭代二进制已归档到 `projects/root-debug/work/`（**不提交**，.gitignore 已忽略）：
  - `work/ghostlock_rootdebug/`：原 root-debug/`ghostlock*`（含上面脚本用的 `ghostlock`）
  - `work/ghostlock_final/`：原 `final/ghostlock_v*`、`final/ghostlock_y76s_v*`（旧版本）
  - `work/ghostlock_pack/`：原 `artifical_replay_verify/pack/ghostlock_v5.54…v5.72`
- 当前基线保留在仓库：`final/ghostlock_y76s`（=v5.73）、`final/ghostlock_v5.73`、`artifical_replay_verify/pack/ghostlock_v5.73`。
- 仓库根 `.gitignore` 忽略：镜像/内核/固件（`*.img`/`*.elf`/`*.zip`）、`backup/`、`work/`、`refs/`、`kaslr/ksnitch/_history/`、`projects/root-debug/work/` 以及旧版 ghostlock。
- 旧脚本 `run.sh` / `run_short.sh` / `exp_run.sh` 假设 `./ghostlock` 在本目录：复现旧流程时把
  `work/ghostlock_rootdebug/ghostlock` 复制回本目录即可。

## su_ns / shx 在 Termux 下的崩溃与修复（2026-12-22）

- `shx` 是 server/client 合一：`shx srv` 由 root daemon 启动（抽象 socket `\0SHX`）；`su_ns` 是同一二进制的改名，`su_ns [-c CMD]` 给 root shell。
- **Termux 下旧版（glibc static，md5 `582be3…`）起不来**：AEE logcat
  `signal 31 (SIGSYS)`、`x8=0x63`（arm64 syscall 99 = `set_robust_list`）、
  `#00 pc … /product/bin/su_ns (__tls_init_tp+136)`。
  原因：Termux 属于 `untrusted_app`，其 seccomp 过滤禁止 `set_robust_list`；静态 glibc 在
  `__tls_init_tp`（启动阶段）就调用它 → 内核送 SIGSYS → core dump。
  **不是 y66i 的 `SO_PEERCRED`/`SO_PEERSEC`/`hidepid` 一类跨域限制**（日志里的 avc denied 是 permissive=1，不拦）。
- **修复**：用 Android NDK 的 bionic（Android 30）静态重编 `shx`/`su_ns`（bionic 静态不调用 `set_robust_list`）。
  ```
  NDK=/data/software/apps/android_studio/main/x86_64/installed/android-sdk/ndk/android-ndk-r29
  $NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang -static -O2 -o shx shx.c
  ```
  新二进制 md5 `314b8b97d250f906e309564410df0ec1`（2.17MB；2026-12-22 后修 exit code/僵尸，见下）。
- **验证**：`sectest.c`（seccomp 过滤屏蔽 syscall 99 后 exec 目标，模拟 Termux）：
  旧版 `Bad system call (core dumped)`，新版正常；在设备上 `sectest <su_ns> cli -c 'echo TERMUX-SIM-OK; id'`
  → `TERMUX-SIM-OK` + `uid=0`。
- 顺带修的：
  - `server()` 用 SIGCHLD handler + `waitpid(-1,WNOHANG)` 回收（原先每连接留 `[shx]` 僵尸；不能用 `SIGCHLD=SIG_IGN`，否则子进程 `waitpid` ECHILD 会把退出码变成 0——已改并验证 `shx cli -c "exit 7"`→7、`su_ns -c "exit 9"`→9）；
  - client 收到 `SIGTERM/SIGHUP` 时恢复 tty（退出码 130），`SIGPIPE` 忽略；
  - 本地 stdin EOF（Ctrl+D）现在向远端 pty 发 `0x04`，远端 shell 会退出（原先 client 只是停止转发、会卡住）。
- **交互说明**：raw 模式下 **Ctrl+C 是发给远端**（中断远端命令/显示 `^C`），**不是退出客户端**（SSH 同样行为）；
  退出请用 `exit` 或 **Ctrl+D**。
- **关于 Superuser 弹窗**：`su_ns` 走自己的 `\0SHX` socket，**不经过 Superuser app**；当前 chain 也没有启动
  Superuser daemon（`\0SUPERUSER` 不存在）。所以 `su_ns` 不会弹窗。若要走 Superuser 弹窗，需启动 Superuser 的
  `su --daemon` + 安装 Superuser app（其 `su` 客户端也是静态 glibc，同样要 bionic 重编才能从 Termux 启动）。
- 旧 glibc 版 shx/su_ns 已归档在 `work/shx_glibc/`（本地，不提交）。

## 2026-12-22 晚：移除 Superuser 依赖（卸载应用 + 删目录）

- 当前 root shell 用的是 `shx`/`su_ns`（`\0SHX`），**不依赖 Superuser app 或它的数据目录**。
- 已卸载 Superuser 应用：`pm uninstall me.phh.superuser` → `Success`（`pm list packages | grep -c superuser` = 0），并删除了 `/data/data/me.phh.superuser`（卸载后重启不再重建；之前只删目录时重启会被系统/应用重建）。
- 测试（卸载后 fresh boot → clean_push → run_chain）：`CHAIN-RESULT=OK`；`REBUILD2 nodes=41 ok=41`；`/proc/misc=41`；`su_ns -c id` → uid=0；Termux seccomp 模拟 `sectest /product/bin/su_ns cli -c …` → `TERMUX-SIM-OK`；matrix_check：termux/settings resumed、render_crash=0、services=246、logcat_fatal=0、shxrc=7。
- `su`（Superuser setuid）本来就不可用（从 shell 执行时 setuid 未生效：`seteuid (root) failed with 1: Operation not permitted`；以 root 运行虽可，但不使用）；本目录的 `su`/`su-src` 仅留作参考。

## 为什么要做 shx（旧版 su_ns 的 caps 限制，2026-12-22 补记）

- 旧版阶段（shx 之前）：`su_ns` 只是 `su` 的**改名副本**（不测 su 本体）。**注意：这份 su 打了 `nodaemon` 补丁**（`su_main→su_main_nodaemon`、`dballow=ALLOW`）——`set_identity`+`execvp` 全在调用进程，**不是 C/S、不转发**；`shx` 才是真正的 C/S（daemon 开 pty 跑 shell）。Superuser 原版 daemon 模式（也是 C/S）本机没用（fork 不可用/授权/依赖）。
- 对比两种上下文（都 shell 域 `u:r:shell:s0`）：
  1. shell 域 + caps 为 adb 默认（`CapEff=0`）：`su_ns -c id` 失败（logcat `Allowing shell.` → `seteuid (root) failed ... EPERM`，rc=1）；
  2. daemon 中 caps 保留（`CapEff=3fffffffff`）后切 shell 域：`su_ns -c id` → `uid=0(root)`。
- 原因：`su_ns`（改名的 su）的 `set_identity()`（`seteuid(0)`→`setresgid/setresuid(0)`）在**客户端进程**；本机从 shell 执行时 setuid 位未生效（euid 2000）→ 需要执行进程当下有 `CAP_SETUID`；daemon 的 full caps 不会传给 adb shell(caps=0) 调用方。
- ⇒ 实现 `shx`：把 shell 的 exec+pty 放到 daemon 侧、客户端只做 socket 转发 → `adb shell(uid=2000, caps=0)` 得 root shell，不需客户端 caps、不依赖 Superuser、名不是 su。详见 `final/Y76s_限制清单.md` §八 与复现工程 `projects/su-daemon/`。

## ⚠ 安全说明：@SHX 无鉴权（当前阶段刻意如此）

- **现状**：`shx srv` 绑定的抽象 socket `\0SHX` **不做任何 peer 身份校验**（`shx.c` 没有用 `SO_PEERCRED`/`SO_PEERSEC`）；任何能在设备上执行代码的进程（任意 app、Termux 等）只要 connect 并按协议发请求，就能直接拿到 **uid=0 root shell**，**无弹窗、无确认**。
- `su_ns`/`shx` 权限 0755，`/product/bin` 是 0777 overlay，进一步降低了门槛。
- **决定（当前阶段）**：**不接入 Superuser 授权/弹窗**，也不加 uid 白名单；保持调试便利。
  - 因此本链路**仅限个人调试机 / 离线测试**使用；不要在存有敏感数据、或会运行不可信 app 的日常设备上常驻该 daemon。
- 以后若要收紧（可选，尚未实现）：
  1. server 在 `accept()` 后用 `getsockopt(SO_PEERCRED)` 只允许 uid 0 / 2000(`shell`)（Termux 等 app uid 会被拒），其余拒绝；
  2. 或接入 Superuser：启动其 `su --daemon`（`\0SUPERUSER`）+ Superuser app 弹窗授权（其 `su` 客户端也要用 bionic 重编才能从 Termux 启动）。


