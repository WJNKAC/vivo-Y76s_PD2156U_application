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

- 来源：`refs/Superuser`（phhusson/Superuser）的 `jni/su`。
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
