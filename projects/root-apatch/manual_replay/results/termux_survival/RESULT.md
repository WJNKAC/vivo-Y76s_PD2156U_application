# Termux 前台/后台任务存活测试（2026-12-24 15:08-15:10）

- 测试前：全新 boot → 解锁（`wm dismiss-keyguard` + swipe，`isKeyguardShowing=false/KeyguardShowing=false`）→ 启动 Termux（`com.termux/.app.TermuxActivity`）→ 在 Termux 内运行后台循环
  `sh /sdcard/Download/termux_alive.sh &`（PID 9276，每 2s 写 `/sdcard/Download/termux_alive.log`）；另起 adb-shell 后台循环
  （PID 9404，写 `/data/local/tmp/bg_alive.log`）。截图 `before_termux.png` 确认 Termux 前台且命令运行。
- 未 reboot；先 `ENV_FILE=pack/ghost_env.final.sh sh clean_push.sh`（Termux 仍前台、marker 继续），然后直接
  `run_chain.sh`（ghostlock v5.80，链结果 `CHAIN-RESULT=OK`，late `LATE-LOAD=OK/SU=OK/MODULE=OK/APD=OK`）。
- 链后结果：
  - **Termux 进程未重启/未死**：PID 始终保持 8036；Termux 内循环 PID 9276、adb-shell 循环 PID 9404 始终存在
    （测试后 `etime` 分别约 1:49、1:31，PID 未变）；`termux_alive.log` 54 行、相邻时间戳无 >3s 间隔（每 2s 连续），
    `bg_alive.log` 持续增长。Termux 内截图 `after_termux_resumed.png` 仍显示 `[1] 9276` 与 shell prompt。
  - **链后前台变成 APatch manager**：late-load 输出 `manager start pid=10198`，`dumpsys activity` 显示
    `mResumedActivity=me.bmax.apatch/.ui.MainActivity`；截图 `after_apatch_manager.png`。Termux 被切到后台但仍在运行；
    再次 `am start -n com.termux/.app.TermuxActivity` 可立即切回（截图 `after_termux_resumed.png`）。
  - 未发生 reboot（链 start uptime=83s，end uptime=124s，boot_id 仅被 ghostlock 改值；Termux PID 连续）。
- 结论：**跑链（v5.80 final）没有杀死 Termux 或其后台循环，也没有杀死 adb-shell 后台循环；但 APatch late-load 会
  重启 APatch manager 并将其 UI 切到前台**（manager 进程本身按 late-load 逻辑被重启，不属于 Termux/通用后台任务被杀）。
