# su-daemon —— 复现旧版 `su_ns`（由 `su` 改名）在两种 caps 上下文下的提权差异

> **测试对象是 `su_ns`（只是 `su` 的改名副本），不是 `su` 本体**（`../root-debug/su`）。
> 旧版阶段（shx 之前）：`su_ns` 就是把这个 `su` 改了名（绕开/对齐命名）；旧版与后来的 shx **都是"客户端把命令交给 root daemon 执行"**。
> 关键差异（代码为准）：**旧 `su_ns`（改名的 su）打过 `nodaemon` 补丁**（`su_main()`→`su_main_nodaemon()`、`dballow=ALLOW`），
> `allow()` 里的 `set_identity()`（`seteuid(0)`→`setresgid/setresuid`）+`execvp(shell)` 全在**调用进程**；**不是 C/S、不转发**。
> 真正的 C/S（Superuser 原版 daemon 模式）由 daemon 做 setuid+exec，本机当时没用（fork 不可用/授权/依赖）。
> `shx` 才是 C/S：client 只转发，server（daemon）`posix_openpt`+`fork`+`execve`。
>
> 本工程对比两种上下文：
> 1. **shell 域**，caps 为 adb 默认（`CapEff=0`，uid 2000）
> 2. **daemon 中 caps 保留**（`CapEff=3fffffffff`，euid/uid 0）**后切到 shell 域**
> 在两者里运行同一个 `su_ns`。

## 文件

| 文件 | 作用 |
|---|---|
| `su_ns` | `su` 的改名副本（= 旧版 `su_ns`；`cp ../root-debug/su ./su_ns`） |
| `capchild.c` / `capinfo.c` | 辅助诊断：造 `Uid: 2000 0 0 0`+caps 的上下文、打印 uid/CapEff、测 `/proc/1/exe` 可读性（hidepid=2） |

## 前置

- 当前链已跑（`/product/bin/su_ns` = shx，root 通道）；`/data/local/tmp/su_ns_old` = 本工程的改名 `su_ns`。
- `su_ns` 内部仍会 `stat("/data/data/me.phh.superuser")`（Superuser app 目录）。**该 app 已卸载/目录已删**；复现时临时重建（`root:root`，`uid==gid`）满足该检查，**测完删除**。

## 复现（2026-12-22 实测）

```
# ① shell 域 + caps=adb 默认
$ adb shell 'grep CapEff /proc/self/status; /data/local/tmp/su_ns_old -c id; echo RC=$?'
CapEff: 0000000000000000
RC=1
# logcat:
#   D su: su invoked.
#   D su: Allowing shell.
#   E su: seteuid (root) failed with 1: Operation not permitted

# ② daemon 里 caps 保留后切 shell 域
$ adb shell '/product/bin/su_ns -c "grep CapEff /proc/self/status; /data/local/tmp/su_ns_old -c id"'
CapEff: 0000003fffffffff
uid=0(root) gid=0(root) groups=0(root),...      (context=u:r:shell:s0)
# logcat:
#   D su: Allowing root/system/radio.
```

## 真 C/S 对照（shx；daemon 侧执行）

- `shx`（`../root-debug/shx.c`）是真正的 C/S：client 只转发，**daemon 侧** `posix_openpt`+`fork`+`execve` 跑 shell。
- **同样的 shell 域 + caps=adb 默认（`CapEff=0`）**下：
  `su_ns`（shx）`-c id` → `uid=0(root)`（`@SHX` daemon 保留 caps、由它执行 shell）。
- 对照结论：**"shell caps=0 拿不到 root"只发生在 nodaemon 的旧 su_ns 上**（它把 setuid/exec 做在调用进程）；
  真 C/S（daemon 做 setuid/exec）不受客户端 caps 限制——`shx` 就是按这个原理做的（另外加 pty/退出码/SIGWINCH/仿 su 环境）。

## 传统 C/S 对照（Superuser 原版 daemon 模式）

- 把 `../root-debug/su-src` 复制一份，**只恢复 `su_main()` 的 daemon 客户端分支**（原版：非 root/uid==shell/api>=19 → `connect_daemon()`；补丁见 `su_cs_client.patch`），保留 `dballow=ALLOW`。
- 构建（静态；需要 prelude 头 `limits.h/grp.h/sys/ioctl.h/termios.h/fcntl.h/unistd.h/signal.h/sys/wait.h`）：
  ```
  aarch64-linux-gnu-gcc -static -O2 -w -D_GNU_SOURCE -include pre.h     -DREQUESTOR='"me.phh.superuser"' -DREQUESTOR_PREFIX='"me.phh.superuser"'     -I. -Istub -I<refs>/Superuser/Superuser/jni/sqlite3     su.c utils.c daemon.c db.c hacks.c activity.c binds.c pts.c stub.c <…/sqlite3.c> -o su_cs
  ```
- 设备上以 root 起 `su_cs --daemon`（绑定 `@SUPERUSER`；日志 `/data/local/tmp/su_cs_daemon.log`）；从 **adb shell（caps=0，shell 域）** 跑客户端：
  ```
  $ adb shell 'grep CapEff /proc/self/status; /data/local/tmp/su_cs -c id'
  CapEff: 0000000000000000
  uid=0(root) gid=0(root) groups=0(root),...
  # logcat:
  #   su: Allowing shell.
  #   su: 2000 /data/local/tmp/su_cs executing 0 id using binary /system/bin/sh : sh -c id
  #   su: sending code
  #   su: client exited 0
  ```
- ⇒ **传统 C/S（daemon 侧 setuid/exec）从 caps=0 也能拿 root**；caps 限制只属于 **nodaemon** 补丁版的旧 `su_ns`。

## 说明/旁证

- 两个上下文都在 shell 域（`context=u:r:shell:s0`）；差别是 caps（0 vs full）以及相应的 uid/euid（2000 vs 0）。
- `su_ns` 把 `set_identity()`（`seteuid(0)`→`setresgid/setresuid(0)`）做在**客户端进程**；本机从 shell 执行时 `/product/bin/su` 的 setuid 位未生效（euid 仍 2000），所以需要执行进程当下有 `CAP_SETUID`（daemon 的 full caps 不会传给 adb shell 客户端）。
- 旁证（capchild/capinfo）：`PR_SET_KEEPCAPS` 在本机返回 EPERM；`capset`+`ambient`（raised=38）在 `Uid: 2000 0 0 0` 下 exec 后 `CapEff` 变 0；`hidepid=2`（gid=3009）下 ruid=2000 的进程 `readlink /proc/1/exe` → EACCES。

## 结论：为什么实现 `shx`

- 旧版 `su_ns`＝改名的 `su`：身份切换/shell 在**客户端**侧做 → 需要客户端 caps；daemon 有 full caps 帮不了 adb shell(caps=0)。
- 所以实现 `shx`（`../root-debug/shx.c`）：**把 shell 的 exec + pty 放到 daemon 侧**，客户端（`su_ns`）只做 socket 转发；
  → `adb shell(uid=2000, caps=0)` 得 uid=0 root shell，不需客户端 caps、不依赖 Superuser、名字不是 su。
- 两者都"把命令发给 daemon"，差别是：**旧版 su 的 setuid/exec 在客户端侧做（要 caps）；shx 的 shell/pty 在 daemon 侧做（daemon 的 caps 就够了）**。
