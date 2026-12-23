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
