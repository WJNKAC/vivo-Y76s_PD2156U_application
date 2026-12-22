# su-daemon —— 复现 shx 之前（su / su_daemon / su_ns 改名阶段）的 caps / 域限制

> 结论先行：**旧版 su_ns（= su_daemon 改名）和后来的 shx 都是"客户端把请求交给 root daemon 执行"**；
> 区别不在"是否经过 daemon"，而在于 **在哪一侧、以什么 caps 做身份切换/执行 shell**。
> 旧版走 Superuser `su` 的 `set_identity()`（`seteuid(0)`→`setresgid/setresuid(0)`）——
> 在 Y76s 上 `/product/bin/su` 的 setuid 位执行时没有生效，所以这一步需要**执行进程自身当下仍持有 CAP_SETUID**（即 caps 与 daemon shell 对齐/未丢）；
> 仅 daemon 持有全 caps 帮不了 adb shell（uid 2000, caps 0）的调用方。

## 旧版形态（shx socket 转发之前）

- `su_ns` 只是把 `su_daemon` 改名对齐（同一套"客户端把命令交给 root daemon 执行"的旧通道）。
- 实际用的 su = `refs/Superuser` 构建的 `../root-debug/su`（1.7MB；已打 `dballow = ALLOW`、`su_main → su_main_nodaemon` 补丁，源码在 `../root-debug/su-src/`）。
- 当时观察（按原话记录）：
  - **全 CAPS 的 daemon 在 adb shell（测试所用域 `u:r:shell:s0`）里无法提权**；
  - 若在 **daemon 中切换 shell**（能力没有变化）→ 可以提权；
  - **caps 与 shell 保持一致**时也能提权。

## 本工程的复现

| 文件 | 作用 |
|---|---|
| `capchild.c` | 由 root 运行：把 real uid/gid 设为 `<uid>`（默认测 2000），effective/saved 保持 0 → 造出 `Uid: 2000 0 0 0`, `CapEff: 3fffffffff` 的客户端上下文（= ghostlock 阶段 **EUIDONLY + caps** 形态；再加了 capset+ambient，验证 exec 后 caps 是否保留） |
| `capinfo.c` | 打印 `uid/euid`、`capget` 的 CapEff；并测 `readlink /proc/1/exe`、`/proc/self/exe`（hidepid=2 可见性） |

**条件**：当前链已跑（`/product/bin/su_ns` 可用，= root 通道）；设备里临时重建了 Superuser 应用目录 `/data/data/me.phh.superuser`（`root:root`，`uid==gid`，满足 su 的 `stat(base_path)` 检查）——**测完已删**（App 已卸载）。

```
# A：adb shell（uid 2000, caps=0）
$ adb shell 'grep CapEff /proc/self/status; /product/bin/su -c id'
CapEff: 0000000000000000
/system/bin/sh: /product/bin/su: Operation not permitted        (rc=1)
# 早前一轮（目录还在、su 能跑起来时）logcat 里是：
#   D su: su invoked.
#   D su: Allowing shell.
#   E su: seteuid (root) failed with 1: Operation not permitted

# C：从 daemon 的 shell 里（= 在 daemon 中切换 shell，能力不变）
$ adb shell '/product/bin/su_ns -c "grep CapEff /proc/self/status; /product/bin/su -c id"'
CapEff: 0000003fffffffff
uid=0(root) gid=0(root) groups=0(root),...  

# B：uid 2000 + caps（capchild 造 EUIDONLY+caps 上下文）→ 再 exec su
$ adb shell '/product/bin/su_ns -c "/data/local/tmp/capchild 2000 /product/bin/su -c id"'
capchild: ruid=2000 euid=0 -> exec /product/bin/su
Permission denied
# capinfo 复核：
#   capchild: ambient raised=38 last_errno=22
#   uid=2000 euid=0 capget=0 eff=0000000000000000      ← exec 后 caps 没保住
#   readlink(/proc/1/exe) r=-1 errno=13; readlink(/proc/self/exe)=ok
# 另：PR_SET_KEEPCAPS 在本机返回 EPERM（不能用它把 caps 带过 setresuid）
# 另：hidepid=2（gid=3009）下，ruid=2000 的进程 readlink /proc/1/exe → EACCES
```

## 结论：为什么实现 shx

- daemon 自身 full caps ≠ 调用方（adb shell, caps=0）能提权：旧版 su 的身份切换/exec 发生在**调用链的客户端侧**，需要那里有 CAP_SETUID（或 setuid 位生效/保存 uid=0）；daemon 的 caps 不会"传"给调用方。
- 只有在 **caps 与 shell 保持一致（未丢）** 的上下文里（daemon 内切 shell / 带 caps 的 EUIDONLY 态）才能提权——这就是当时的限制。
- 所以做了 `shx`（`../root-debug/shx.c`）：**把 shell 的 exec + pty 放到 daemon 侧**，客户端（`su_ns`）只做 socket 转发；→ `adb shell (uid=2000, caps=0)` 得 uid=0 root shell，不需客户端 caps、不依赖 Superuser、名字不是 su。
- 两者都"把命令发给 daemon"，差别是：**旧版 su 的 setuid/exec 在客户端侧做（要 caps）；shx 的 shell/pty 在 daemon 侧做（daemon 的 caps 就够了）**。
