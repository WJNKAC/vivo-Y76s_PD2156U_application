# 事件驱动等待（替换固定 25s）

boot_completed 后启动 exploit，然后**轮询事件**（~1s 间隔）：
- `sel*.log` 出现 `perm ok` / `perm enforce` / `PARKED` / `daemon spawn` → 事件：拿到结果
- `ps` 里 ghostlock 计数 = 0 → 事件：进程退出
- adb 返回 `not found` / `error:` → 事件：设备掉线/重启

（本轮：started → EVENT=device_gone）
