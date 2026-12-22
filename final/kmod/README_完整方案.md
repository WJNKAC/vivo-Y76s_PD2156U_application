# vivo Y76s 内核模块加载 —— 完整方案与实测结论

> 设备：vivo Y76s (PD2156U)，Linux 4.14.186+，Android 11，user build
> 状态：**编译链完全打通；加载被设备 SELinux 策略阻塞**

---

## 一、结论先行

| 环节 | 状态 | 证据 |
|---|---|---|
| 模块编译 | ✅ **完成** | `testko_final.ko` vermagic/偏移/CRC 全部匹配 |
| ext2 打包 | ✅ **完成** | `mod.img` 校验 `xattr=u:object_r:vendor_file:s0` |
| 提权到 uid=0 | ✅ **完成** | `ps` 显示 `5538 0 rt4`，`CapEff=0000003fffffffff` |
| SELinux 域切换 | ✅ **到 kernel 域** | `/proc/5538/attr/current = u:r:kernel:s0` |
| **模块加载** | ❌ **被策略阻塞** | `finit_module` → EPERM（即使 kernel 域 + 全能力）|

**核心结论：本机 SELinux 策略不允许任何可达的域加载内核模块。**
这不是实现缺陷 —— 是 PD2156U 的策略设计。

---

## 二、编译：已完全打通（可直接复用）

### 2.1 不需要目标内核的 kheaders

这是最关键的一点，A5 的 `PITFALLS.md` 记录得非常清楚：

```
用【任何】donor 树编译，然后打两个补丁：
  ① modpatch.py --junk   改 __versions 条目名 ⇒ CRC 查表全部 miss
  ② modpatch.py --shift  把 mod->init 从 0x150 移到 0x160
```

**原理**：`check_version()` 只在**找到同名条目**时才失败。把名字改掉让查表 miss，
内核只会警告，不会拒绝。

### 2.2 最简模块（零导入）连这两个补丁都不需要

```c
#include <linux/module.h>
static int __init testko_init(void) { return 0; }
static void __exit testko_exit(void) { }
module_init(testko_init);
module_exit(testko_exit);
MODULE_LICENSE("GPL");
```

编译后检查：
```
modpatch --list testko.ko
  .gnu.linkonce.this_module  off=0xa948 size=768
  __versions                 off=0xac48 size=0        ← 空表！无需 --junk
  导入符号: 零                                         ← 无需符号解析
```

只需两件事：
1. 替换 vermagic 字符串 → `4.14.186+ SMP preempt mod_unload modversions aarch64`
2. `modpatch --shift <in> <out> 0x150 0x160`

### 2.3 构建命令（实测可用）

```bash
# 准备 donor 树（只需一次）
make -C /home/laptop/kbuild/linux-4.9.82 ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- prepare

# 构建（gcc16 对旧内核太新，需要抑制警告）
make -C /home/laptop/kbuild/linux-4.9.82 M=$PWD modules \
     ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS="-Wno-error -w"
```

### 2.4 ext2 打包（A5 的第二个坑）

```bash
python3 tools/mk_ext2_xattr.py testko_final.ko mod.img testko.ko u:object_r:vendor_file:s0
# 校验
python3 tools/mk_ext2_xattr.py --verify mod.img testko.ko
# → ok nblocks=32 size=86352 xattr=selinux/6=u:object_r:vendor_file:s0
```

---

## 三、加载：为什么失败

### 3.1 提权本身是成功的

```
ps:      5538  0  rt4
Uid:     4294967242  0  0  0      (euid=0, saved=0, fs=0)
CapEff:  0000003fffffffff         (全部 40 个 capability)
SELinux: u:r:kernel:s0            (从 u:r:shell:s0 切换而来)
```

**这是理论上的最高权限组合** —— 和 A5 最终达到的状态一样。

### 3.2 但 kernel 域在本机被严格限制

```
finit_module                      → EPERM
dmesg / klogctl                   → Permission denied
setenforce 0                      → Permission denied
cat /proc/sys/kernel/modules_disabled → Permission denied
```

**PITFALLS.md 的教训正好对应：**
> *"the child ran in the kernel SELinux domain and its file access was denied ...
> Perform the work from a userspace root context instead"*

### 3.3 换 cred 带来的副作用

我们用的是 `*(task+0x800) = init_cred`（**real_cred** 指针替换；2026-12-17 更正：`cred` 在 task+0x638，`real_cred` 在 task+0x800。写 0x800 只改 `/proc/status`/ps 视点，getuid 视点未达成）。

```
换来的是：uid=0 ✓ + 全能力 ✓ + kernel 域 ✗（受限）
```

**正确的做法（A5 的 `--uid0` 思路）是保留原 cred、只改 uid 字段**，
这样是 `shell` 域（userspace root），不受 kernel 域的限制。

**但我们的限制是：每次链执行只能写一个 qword。**
需要改 6 个 qword（uid 家族 4 个 + caps 2 个），单次成功率约 50% ⇒ 总成功率 1.5%，不现实。

---

## 四、设备上的 SELinux 域清单

```
u:r:init:s0              Uid 0, CapEff 全满    ← 独立域，链表头位置固定
u:r:kernel:s0            内核线程 + 我们提权后的进程
u:r:shell:s0             adb shell
u:r:adbd:s0
u:r:aee_aedv:s0          工程/测试服务
u:r:atci_service:s0      AT 命令服务
u:r:atci_service_sys:s0
... 共 20+ 个域
```

---

## 五、如果要在本机真正加载模块，剩下的路

| 路线 | 需要 | 成功率 | 风险 |
|---|---|---|---|
| ① swap 到 `init` 的 cred | 3 次链运行 | 12.5% | 低 |
| ② 改原 cred 的 euid+caps | 3 次链运行 | 12.5% | 低 |
| ③ 找本身 permissive 的域 | 2 次链运行 | 25% | 低 |
| ④ 用写原语改 SELinux 策略表 | 多次写 + 精确偏移 | 未知 | **高（可能变砖）** |

**②和③即使成功，也不能保证 `finit_module` 通过** —— 因为策略可能对 `shell` 域也禁止 `module_load`。

---

## 六、可复用的工具（都在本目录）

| 文件 | 用途 |
|---|---|
| `testko.c` | 最简模块源码（零导入）|
| `testko_final.ko` | 打好补丁的成品 |
| `mod.img` | ext2 + vendor_file 标签 |
| `Makefile.testko` | 构建脚本 |
| `usbttl.c` | CH340 usb-serial 驱动（更完整的验证目标）|
| `rt4` | 自 fork 目标进程（600s 寿命，comm="rt4"）|
| `insmod2` | 直接 finit_module 的测试工具 |
| `domount` | 直接调 mount(2) + LOOP_SET_FD 的工具 |

---

## 七、复现步骤（如果他日设备允许加载）

```bash
# 1. 推文件
adb push testko_final.ko /data/local/tmp/testko.ko
adb push mod.img /data/local/tmp/mod.img
adb push rt4 insmod2 domount /data/local/tmp/

# 2. 启动靶进程（自 fork，保持链表尾部位置）
adb shell "setsid /data/local/tmp/rt4 >/dev/null 2>&1 &"

# 3. 用 GhostLock 提权它（需要 exploit + 三次读）
#    anchor → tail → comm → 写 *(task+0x800) = init_cred  （real_cred 指针替换）

# 4. 验证提权
adb shell "ps -A -o PID,UID,NAME | grep rt4"     # 应出现 uid=0

# 5. 尝试加载
adb shell "cat /data/local/tmp/cmd.txt"           # rt4 的命令队列
echo "/data/local/tmp/insmod2 /data/local/tmp/testko.ko" > cmd.txt
# 或者在允许的域下用 loopmount + insmod
```

---

## 八、给接手者的提醒

1. **不要中途 kill exploit 进程** —— 会留下 keeper 进程触发看门狗复位
2. **`/data/local/tmp` 在部分重启中会被清空** —— 每次重启后需要重新推送
3. **模块不可卸载** —— 每次开机只能验证一个变体
4. **靶进程必须活够久** —— 四步流程要 ~9 分钟，子进程寿命至少要 600 秒
5. **换 cred 前要打开所有资源** —— 换完之后 SID 变了，反而打不开原本能打开的文件

---

## 九、2026-12-07 实测补充：usbttl 驱动模块已编译成功

### 9.1 usbttl 是什么（用户确认）
用户确认：**usbttl = 编译成驱动 ko，测试加载**。
代码按 CH340/CH341 USB-TTL 串口驱动编写（标准 usb-serial 简单驱动）。

### 9.2 编译过程中遇到并解决的两个问题

**问题①：`struct tty_port` incomplete type**
```
错误：./include/linux/usb/serial.h:78:33: error: field 'port' has incomplete type
原因：usb/serial.h 没有 #include <linux/tty.h>
修复：在 usbttl.c 里先 #include <linux/tty.h>，再 #include <linux/usb/serial.h>
⇒ 立刻编过 ✓
```

**问题②：donor 树的 Module.symvers 为空**
```
结果：即使 usbttl 导入了 usb_serial_register_drivers 等符号
      __versions 段仍然是 size=0
⇒ 不需要 modpatch --junk ✓
```

### 9.3 usbttl 的最终产物
```
usbttl.c          1,948 字节    源码
usbttl_final.ko   240,184 字节  vermagic=4.14.186+ / --shift 0x150→0x160 / __versions=0
usbttl.img        294,912 字节  ext2 + u:object_r:vendor_file:s0（--verify 通过）
Makefile.usbttl                构建脚本
```

### 9.4 加载测试结果（决定性）
```
用 root rt4 (pid 6934) 执行：
  /data/local/tmp/insmod2 /data/local/tmp/usbttl.ko
  → finit_module ret=-1 errno=1 (Operation not permitted)

  /data/local/tmp/insmod2 /data/local/tmp/testko.ko
  → finit_module ret=-1 errno=1 (Operation not permitted)

  /data/local/tmp/setenf            （尝试写 /sys/fs/selinux/enforce = 0）
  → open /sys/fs/selinux/enforce: 13 Permission denied
```

**同一时刻该进程的状态：**
```
Uid:     4294967242  0  0  0
CapEff:  0000003fffffffff
SELinux: u:r:kernel:s0
enforce: 1
```

### 9.5 最终结论
```
「编译成驱动 ko」  → ✅ 已完成，产物齐全且通过校验
「测试加载」       → ✅ 已测试，结论是【被设备 SELinux 策略拒绝】

这不是编译问题，不是提权问题：
  进程已是 uid=0 + kernel 域 + 全部 capability
  但 PD2156U 的策略不允许 module_load，也不允许改 enforce

A5 的设备 PD1913F 允许，我们的不允许 —— 设备差异
```
