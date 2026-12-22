# 安全规范 / Safety rules

本套件直接操作内核内存，异常条件下会使设备终止并需要物理断电恢复。以下规则为使用前提。
The toolkit operates on kernel memory directly. Under some conditions it terminates the device
and recovery requires physical power cycling. The rules below are preconditions for use.

## S1 设备隔离 / Device isolation

- 显式指定唯一目标序列号，并通过封装脚本调用 adb（脚本内含序列号与在线校验）。
- 同一主机上可能有其他设备，任何未校验序列号的命令都可能作用于错误目标。
- 禁止 `adb kill-server`，它会中断其他并行会话。
- Specify exactly one target serial and route every adb call through a wrapper that pins it.
- Do not use `adb kill-server`; it disrupts other sessions on the same host.

## S2 禁止不可逆动作 / No irreversible actions

允许 / Allowed：

- `adb shell` 命令
- 向 `/data/local/tmp` push / pull
- 普通重启 `adb reboot`
- loop 挂载镜像、装载内核模块

禁止 / Prohibited：

- `fastboot`、`mtkclient`、BROM 模式、解锁 bootloader
- 刷写任何分区（`system`、`vendor`、`boot`、`misc`、`vbmeta` 等）
- 卸载内核模块（该配置下不可用，见 `docs/PITFALLS.md`）
- 终止提权链的 keeper 进程

## S3 单实验纪律 / One experiment per boot

1. 记录前态：`uptime`、`getenforce`、`adb get-state`。
2. 每条命令带超时；到点放弃，不重试。
3. 实验后核对 `uptime` 是否连续，确认设备未在过程中重启。
4. 同一次开机内失败的内核实验不重跑——模块无法卸载，状态不可复位。
5. Record pre-state, wrap every command in a timeout, verify `uptime` continuity afterwards,
   and do not repeat a failed kernel experiment within the same boot.

## S4 崩溃取证 / Crash forensics

- 设备异常重启后，第一时间复制 `/sys/fs/pstore/console-ramoops` 到本地。
- 该文件为上一轮开机的记录；设备若为硬件看门狗复位，本次崩溃不会写入。
- 复制完成后再进行下一步操作，避免记录被覆盖。
- Copy `/sys/fs/pstore/console-ramoops` immediately after an unexpected reset. A watchdog reset
  does not produce a record, so the existing file usually describes the previous boot.

## S5 显示与电池 / Display and battery

- `settings put system screen_off_timeout 7000`，避免长时间亮屏。
- UI 测试后立即恢复超时值并主动灭屏。
- 长时间无人值守会因息屏与 Doze 影响时序测量，必要时保持充电并记录电源状态。
- Keep the screen timeout low and sleep the display after UI testing to avoid panel burn-in.

## S6 数据保护 / Data protection

- 操作前备份用户数据。内存写错位可能损坏文件系统。
- 不要在没有备份的设备上执行首次移植验证。
- Back up user data first. A mis-targeted write can corrupt the filesystem.

## S7 停止条件 / Stop conditions

出现以下任一情况，停止操作并回到静态分析：

- 设备进入 PreLoader 或无限重启
- `uptime` 在无预期的情况下归零
- 关键进程（如 `zygote`）反复重启
- 连续两个周期无新增证据

Stop and return to static analysis on: PreLoader state, unexplained `uptime` reset, repeated
restart of a core process, or two consecutive cycles without new evidence.

## S8 适用范围 / Scope

- 仅用于自有、可支配的硬件。
- 不用于绕过他人设备的访问控制。
- 遵守所在地法律。
- For hardware you own and control only. Not for bypassing access controls on devices you do not
  own. Comply with local law.
