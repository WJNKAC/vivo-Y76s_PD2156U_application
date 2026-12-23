# artifical_replay_verify —— 人工重放测试

目标：每次 **重启后全新重放** 同一条链（slide → ghostlock_v5.73 → root daemon → shx socket → root shell），验证稳定性。
结果见 [RESULTS.md](RESULTS.md)（5 轮，最终脚本下连续 3 轮一次通过）。

## 结构
```
artifical_replay_verify/
├── 01_clean_push/clean_push.sh   # ① 主机侧：清理 + push
├── pack/                         # ② 被整体 push 的 payload（含 run_chain.sh）
│   ├── run_chain.sh              #    设备内按链自动执行
│   ├── ghostlock_v5.73
│   ├── shx                       # 服务端(srv)+客户端(cli)
│   ├── su_ns                     # 同 shx 的副本：run_chain 会装到 /product/bin/su_ns + /data/local/tmp/su_ns
│   ├── busybox / su / rd_daemon2.sh / pslide3
├── README.md
└── RESULTS.md                    # 多轮重放结果
```

## 用法（一轮）
```
# 0) 重启设备（保证全新 boot）
adb -s 3538956564001EV reboot

# 1) 清理 + push（会等到 boot_completed=1 且 uptime>=60s）
./01_clean_push/clean_push.sh

# 2) adb shell 里按链执行
adb -s 3538956564001EV shell "sh /data/local/tmp/replay/pack/run_chain.sh"
```
成功时最后一行：`CHAIN-RESULT=OK daemon=<pid> shx=<pid> log=<log>`。
失败时看 `CHAIN-RESULT=`：
- `FAIL(no-slide)`：pslide3 没给结果；
- `RETRY(slide-zero)`：该 boot 的 KASLR slide=0（pslide3 `best=0` 是有效值；ghostlock 对 `sl==0` 会 abort）→ **重启重试**；
- `FAIL(no-daemon)` / `FAIL(no-shx)` / `FAIL(verify)`：查对应日志 tail。

## 链路（run_chain.sh 做的事）
1. `pack/pslide3` 取 `best=0x…` slide。
2. 起 `ghostlock_v5.73`（S0 全量 env：KS_PERM/KS_INSTALL/KS_DAEMON/KS_MNTTEST/KS_PROD/RD_DIR=pack，**不含 KS_NOENFW**）。
   - v5.53 的 KS_PERM 只写 enforcing 字节、保留 initialized（旧 4 字节写法会让 SELinux 未初始化 → system_server/UI 崩）。
   - v5.55 的 KS_REBUILD2 用静态节点重建 misc_list（含 ashmem 0xffffff800a611718；设备匹配镜像 backup）。可用 `KS_REBUILD2_ASHR=<hex>` 覆盖 ashmem 节点。
3. 等日志出现 `FINM install: daemon spawn pid=…`（≤90s）。
4. 经 root daemon 的 `rd.req` 起 `shx srv`（抽象 socket `\0SHX`）。
5. **实际 connect 轮询** `shx cli -c true`（≤60s）确认 socket 就绪。
6. 把改名客户端装进 overlay：`cp pack/su_ns /product/bin/su_ns`（并 `/data/local/tmp/su_ns`），chmod 755。
7. 从当前 adb shell（uid 2000, caps=0）执行 `shx cli -c 'tty; id; echo REPLAY-OK'` → 需得 `uid=0(root)` + `REPLAY-OK`；
   再 `su_ns -c id` 也需 `uid=0(root)`；最后 `CHAIN-RESULT=OK … su_ns=ok`。

## 设备布局
- 平台目录：`/data/local/tmp/replay/`
  - `pack/`：payload（`RD_DIR` 指向它）
  - `selc_<HHMMSS>.log`：本轮 ghostlock 日志（**每轮唯一命名**，避免旧日志假命中）
  - `shx_<HHMMSS>.log`：shx srv 日志
  - `mnt_<HHMMSS>/`：KS_MNTDIR（overlay + rd.req 目录）
- 清理脚本会删掉 `/data/local/tmp/mnt*`、`rd-upper`、`prod-*`、`selc*.log`、旧 `su_ns`/`shx` 等，保留 `/data/local/tmp/pslide3`、`/data/local/tmp/root-debug`。
- **root 拥有的旧文件 shell 可能删不掉**（Permission denied）→ clean_push 会把整个 `replay` 改名 `replay.old.<pid>` 挪开再重建。

## 重启
- post-run 时 `adb reboot` 常报 `reboot: No such file or directory` / `Invalid argument`；可用 socket root 触发 sysrq：
  `adb shell "/data/local/tmp/replay/pack/shx cli -c 'echo b > /proc/sysrq-trigger'"`
- 全新 boot 后 `adb reboot` 通常可用。

## 已知边界
- `KS_PROD=1` 需要 `pack/su` + `pack/busybox`（已含）。
- permissive 不持久；每轮由 run_chain 重做。
- 不传 caps：socket-only 授权（shx），与 Superuser su 无关。
- **slide=0 的 boot** 目前会被识别为 `RETRY(slide-zero)`（ghostlock 的 `sl==0` guard）。
- 启动后 <60s 起链曾不稳定（R1）；clean_push 已等 uptime≥60s。
- **终端 raw mode 已实现**（`shx`/`su_ns` 客户端在 stdin 是 tty 时关闭本地 ECHO/ICANON/ISIG，仅远端 pty 回显——避免 adb shell 里 `su_ns` 的双回显）；用 `tcsetattr(..., TCSANOW)` 不丢已缓冲输入。
- **SIGWINCH 窗口大小同步已实现**：客户端 select 被 SIGWINCH 打断时读 `TIOCGWINSZ` 发到控制 socket，服务端对 pty master 做 `TIOCSWINSZ`。
- 当前二进制：`shx`/`su_ns` = 785592B, md5 `582be33116ceee26ab32e2a7f1ad3f4d`（源 `projects/root-debug/shx.c` md5 `f8c5e3697c23dfd2760976ade7eca716`）。

---

## APD 官方 late-load 通路（2026-12-23 新增，`03_late_load/`）

在原有 root 链之后，用 **APatch 官方 APD** 完成内核模块载入、SELinux policy 注入、`su`、APatch 模块与 APD 启动验证。
**不再使用 `kmload`，也不再使用链自挂的 `su`**（`/product/bin/su` = `pack/su`，旧 Superuser su）。

### 用法（一次自动重放，含重启重试）
```
cd artifical_replay_verify
SERIAL=3538956564001EV ATTEMPTS=3 sh 03_late_load/run.sh
```
它每次：`adb reboot` → 等 boot → `clean_push.sh`（推 pack + 从已安装 APatch APK 取 APD/busybox + 推 ko/测试模块/sctool）
→ `adb shell "sh .../run_chain.sh < /dev/null"` → 解析 `CHAIN-RESULT=OK` 与 `LATE-LOAD/SU/MODULE/APD=OK`；失败自动重启重试。
成功输出：
```
LATE-LOAD=OK
SU=OK
MODULE=OK
APD=OK
CHAIN-RESULT=OK daemon=<pid> shx=<pid> su_ns=ok late_load=ok su=ok module=ok apd=ok log=<log>
LATE-LOAD-RESULT=OK attempt=<n> log=/tmp/late_load_attempt<n>.log
```
> 手动跑链时也要加 stdin 重定向：`adb shell "sh /data/local/tmp/replay/pack/run_chain.sh < /dev/null"`
> ——否则 `apd boot-completed` 起的 `uid-listener` 会继承 adb shell 的 stdin socket，链跑完 adb shell 也不返回。

### 链上新增步骤（run_chain.sh）
1. root 阶段 `late_prepare.sh`（经 `su_ns -c`）：
   - 断言 `/sys/module/kernelpatch` 不存在（否则需重启；主机入口会重启重试）；
   - 移除链自挂的 `/product/bin/su`（保留 `su_ns` root 桥），清理旧 APD 进程与 `/data/adb/{ap,apd,modules,modules_update}` 并断言干净；
   - **只**安装官方 `/data/adb/apd`（来自已安装 APatch APK 的 `libapd.so`），不预建 `su_path`/`package_config`/`jailbreak`/`modules`；
   - 以 root 运行官方 `apd late-load --module .../kernelpatch.ko --package-name me.bmax.apatch`（daemonize → 轮询）；
   - 轮询 `/sys/module/kernelpatch`、`getenforce`→Enforcing；若 manager 未设 su 路径，则用官方 supercall
     `SUPERCALL_SU_RESET_PATH(0x1111)` 设为 `/system/bin/su`（`pack/late/sctool`；与 manager `nativeResetSuPath` 相同，不写 /data/adb 文件）。
2. `run_chain.sh`（uid2000 shell，特权步骤经 `su`）自动检查：
   - `command -v su` → `/system/bin/su`（LKM `getname_flags` 探针钩子把缺失的 su 呈现为 `sh`）；`su -c 'id; cat /proc/self/attr/current'`
     → `uid=0(root)` + `u:r:magisk:s0`；dmesg 有 `KernelPatch LKM ready`；
   - `su -c sctool` → HELLO `0x11581158`；
   - `su -c 'test -f /data/adb/ap/jailbreak'`（APD 创建）、`getenforce`=Enforcing、`apd --version`；
   - 从 APK 取官方 busybox 装到 `/data/adb/ap/bin/busybox`（+ `apd/magiskpolicy/resetprop` 链接；仅 late-load 之后）；
   - `apd module install .../apatchprobe.zip`（测试模块 `pack/late_module`）→ `apd module list` 含 `apatchprobe`；
   - `apd post-fs-data`（把 `modules_update` 迁到 `modules` 并执行 post-fs-data/post-mount 脚本）→ `apd services` → `apd boot-completed`
     （执行 boot-completed 脚本并 spawn `/data/adb/apd uid-listener`）；
   - 轮询 `/data/local/tmp/replay/lateprobe.log`：四阶段标记且含 `late=1 mod=apatchprobe uid=0 ctx=u:r:magisk:s0`；
   - `/proc/*/cmdline` 出现 `uid-listener`；`/data/adb/ap/log` 存在。
3. 汇总 `LATE-LOAD=OK` / `SU=OK` / `MODULE=OK` / `APD=OK` 后输出 `CHAIN-RESULT=OK ...`；任一失败为 `CHAIN-RESULT=FAIL(late-<stage>)` 并退出非 0。

### 设备布局新增
- `pack/late/`（由 clean_push 生成/推送）：`apd`（APK `lib/arm64-v8a/libapd.so`）、`busybox`（APK `libbusybox.so`）、
  `kernelpatch.ko`（来自 `root-apatch/work/build`，sha 记录在 clean_push 输出）、`apatchprobe.zip`（由 `pack/late_module/` 现场打包）、`sctool`。
- `pack/late_prepare.sh`：root 阶段脚本；`pack/sctool(.c)`：supercall helper（无 libc，`_start` 取 sp）；`pack/late_module/`：测试模块源。
- 日志：`/data/local/tmp/replay/late_prepare.log`、`lateprobe.log`、`late_{postfs,services,boot}_<TS>.log`、`trace_<TS>.txt`。

### 结果
`RESULTS_late_load.md`（2026-12-23，attempt 1 一次通过；含 su 域、模块四阶段、uid-listener）。
