# APP 域（Termux）运行限制 —— 不支持

> 本重放**只支持 ADB 方式**：主机 `adb` + `clean_push.sh` 推送，链在设备 `adb shell` 域执行。
> Termux/APP 域（`u:r:untrusted_app_27`）实测无法跑通；此处记录原因，不提供 Termux 支持。

2026-12-24 实测结论（完整日志见 `../work/results/termux_app_domain/`）：

- 失败点：`pslide3` 在 APP 域调用 `perf_event_open` 被 seccomp 直接 SIGSYS（`Bad system call`），
  链输出 `CHAIN-RESULT=FAIL(no-slide)`。
- seccomp（`Seccomp:2`，`NoNewPrivs:0`）实测拒绝：`perf_event_open`、`sched_setattr`、
  `setresuid`、`setresgid`、`setgroups`、`capset`、`mount`、`unshare`、`init_module`、`finit_module`。
  这些是 pslide3/ghostlock/APatch late 的核心依赖；**euid0 不会自动解除 per-thread seccomp**。
- SELinux/DAC：`/dev/uhid`、`/dev/ion`、`/proc/misc`、`/proc/uptime`、`/proc/kallsyms`、`/proc/modules`、
  `/proc/sys/kernel/modprobe`、`/data/local/tmp` 均拒绝；允许 `/dev/ashmem`、SD 卡、home、`boot_id`。
- APP 域要运行现链至少还缺：
  1. 非 APP 域的 shell/ADB/Shizuku 执行器（shell 域可跑通；但这不是 APP 域）；
  2. 允许的 misc 设备路径（`/dev/ashmem`，minor 107）而非 `/dev/uhid`；
  3. `/data/local/tmp` 路径解耦（运行目录、`su_ns`、override、`lateprobe.log`、ghostlock 内部及测试模块）；
  4. `/proc/misc` 等 SELinux 受限项的替代来源；
  5. 对 `mount`/`init_module` 等受限 syscall 的替代（或重写利用）。
- 结论：**ADB-only**。不要把 `pack/` 复制到 Termux/SD 后直接运行；Termux 相关结果仅作失败证据保留在
  `work/results/termux_app_domain/` 和 `work/results/termux_survival/`。
