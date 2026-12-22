# usbttl —— 最小 USB-TTL (CH340) 串口驱动模块

## 目的

验证 vivo Y76s (Linux 4.14.186+) 上的**内核模块可编译、可加载**。

这是整条模块测试链的第一步：先证明「能编出一个 vermagic 与 CRC 都匹配的模块并 insmod 成功」，
然后再逐步靠近 A5 的实验，最后测 APatch LKM。

## 文件

| 文件 | 说明 |
|---|---|
| `usbttl.c` | 驱动源码（标准 usb-serial 简单驱动，注册后插入 CH340 会出现 /dev/ttyUSB0）|
| `Makefile` | 构建脚本（`KDIR` 必须指向**目标内核**的构建目录）|

## 关键前提：必须用目标内核的头文件

```
目标 vermagic = 4.14.186+ SMP preempt mod_unload modversions aarch64
```

因为 `CONFIG_MODVERSIONS=y`，模块导入的每个符号（`usb_serial_register_drivers` 等）
都必须有与内核一致的 CRC。CRC 来自目标内核的 `Module.symvers`。

**用错内核树必然失败** —— 实测用 `linux-4.9.82` 编 4.14 模块时：
- 先是 `asm/cputime.h` 缺失（arch 头文件没生成）
- `make prepare` 后变成 `struct tty_port` incomplete type（4.9 的头文件与配置差异）

⇒ 结论：**必须拿到 4.14.186 的 kheaders**。

## 拿到目标头文件的唯一途径（需要 root）

设备上 `kheaders` 模块已加载，它把完整头文件 + Module.symvers 打包在：

```
/sys/kernel/kheaders.tar.xz     ← 需要 root 才能读
```

步骤：

```bash
# 1. 用 root 导出
adb shell "cat /sys/kernel/kheaders.tar.xz" > kheaders.tar.xz

# 2. 解包
mkdir -p kdir && tar -xJf kheaders.tar.xz -C kdir

# 3. 构建（KDIR 指向解包后的目录）
make KDIR=$PWD/kdir ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-

# 4. 加载
adb push usbttl.ko /data/local/tmp/
adb shell "insmod /data/local/tmp/usbttl.ko"
adb shell "dmesg | tail -20"
adb shell "ls /dev/ttyUSB*"
```

## 验证方法

**不接真实 USB-TTL 设备也能验证加载成功：**

```bash
adb shell "insmod /data/local/tmp/usbttl.ko; echo rc=$?"
adb shell "lsmod | grep usbttl"          # 应出现 usbttl
adb shell "dmesg | tail -5"              # 应有 usb_serial 注册日志
adb shell "rmmod usbttl; echo rc=$?"     # 能卸载说明加载完整成功
```

**若接上 CH340 设备**，应看到 `/dev/ttyUSB0` 出现，且 `dmesg` 有：
```
ch341-uart converter now attached to ttyUSB0
```

## 当前状态

```
✅ 驱动源码已写好（usbttl.c）
✅ 构建脚本已写好（Makefile）
✅ 构建路径已探明（必须用目标内核 kheaders）
❌ 尚未编译成功 —— 缺 4.14.186 的头文件（需要 root 导出）
❌ 尚未加载验证 —— 需要 root 才能 insmod
```
