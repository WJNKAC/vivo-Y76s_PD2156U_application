# Kernel-Module —— CFI 校验行为分析 / 关闭或绕过模块加载

目标：分析本机（vivo Y76s, 4.14.186+, CONFIG_CFI=y）对可加载模块的 **CFI 校验**行为，寻找**关闭或绕过**加载/初始化的路径。
背景与既有结论见 `final/kmod/README_完整方案.md`（编译链已打通、`finit_module` 曾被 SELinux/域限制挡；CFI 是另一道）。

## 已知符号（backup 镜像 `backup/y76s_5.22.30_vmlinux.elf`）

| 符号 | 地址 |
|---|---|
| `do_one_initcall` | `0xffffff80081f8764` |
| `__cfi_check` | `0xffffff8008190000` |
| `__cfi_check_fail` | `0xffffff80083b61dc` |
| `load_module` | `0xffffff800832ff20` |
| `module_finalize` | `0xffffff80082124dc` |
| `module_frob_arch_sections` | `0xffffff8008212678` |

## CFI 校验（do_one_initcall，反汇编）

调用 `mod->init`（x19）前：
```
ffffff80081f8870: adrp x8, 0xffffff8009588000
ffffff80081f8874: add  x8, x8, #0x260            ; base = 0xffffff8009588260
ffffff80081f8878: sub  x8, x19, x8
ffffff80081f887c: ror  x8, x8, #2
ffffff80081f8880: cmp  x8, #0x572
ffffff80081f8884: mov  x22, x0
ffffff80081f8888: b.cs 0xffffff80081f8a3c       ; → __cfi_check_fail/slowpath
ffffff80081f888c: blr  x19
```
⇒ **通过条件是**：`x19 ∈ [0xffffff8009588260, 0xffffff8009588260 + 0x572*4)`（且低 2 位为 0 才对 `ror 2` 友好）——即目标必须是 `.text` 里 `cfi_jt` 的那段窗口（对应 `int (*)(void)` 这一类型）；
模块的 init 在 **vmalloc 模块区**，必在窗口外 ⇒ `__cfi_check_fail`。

## 候选方向（待验证）

1. **改 `do_one_initcall` 的检查**：NOP/改 `b.cs` 或把 base/limit 改大——需要写 `.text`（STRICT_KERNEL_RWX；桥写的 HARDENED_USERCOPY 曾报 "linear kernel text"）。
2. **改 `cfi_jt` 窗口内的某个 entry**（4 字节跳转）到我们的代码——同样需要写 `.text`。
3. **让 `mod->init` 落在窗口内**：把模块 init 指针指向窗口内的一个合法函数（该函数不做事/或作为跳板）；真正代码如何执行待想。
4. **改模块加载路径**：`module_finalize`/`module_frob_arch_sections` 是否对 CFI 段有要求（无 CFI 段的模块能否过？）、能否让 `mod->init = NULL`（跳过 do_one_initcall）后另找入口调用模块代码。
5. **模块编译侧**：用与内核相同的 clang + `-fsanitize=cfi*` 编译模块，看 CFI 校验是否认可（typehash/`__cfi_check` 机制见下步分析）。
6. **数据侧绕过**：把 `__cfi_check_fail` 的行为改成返回（=APATCH 的 t=11 曾试过），或用已有写原语改 CFI 配置/全局变量。

## 待做

- 解析 `__cfi_check`/`__cfi_check_fail`、`module_finalize`/`module_frob_arch_sections`，确认模块 CFI 段要求与失败路径。
- 实测：当前链（permissive+root）下 `finit_module` 装 `final/kmod/testko_final.ko`，取 dmesg/logcat 看是 CFI 还是别的失败（记录到 `notes/`）。
- 评估上述方向的可行性（需要哪些写原语/是否要 un-RO 代码页）。

（本目录只放分析与实验记录；二进制/ko 在 `final/kmod/`。）

---

## 实测 2026-12-22（链：permissive + root/全 caps，shell 域）

- 步骤：`finit_module` 加载 `final/kmod/testko_final.ko`（GCC/无 CFI 构建；`/data/local/tmp/kmload`）。
- logcat（permissive=1，**不是** SELinux 阻）：
  ```
  kmload: avc: denied { sys_module } capability=16 scontext=u:r:shell:s0 ... permissive=1
  kmload: avc: denied { module_load } path="/data/local/tmp/testko.ko" ... permissive=1
  ```
- 现象：`kmload` 进程 **R 状态挂住**；随后 `cat /proc/modules` 也卡住（module_mutex 被占）；设备随后掉线（uptime 6778→12，**看门狗复位**）。
- 静态对应（backup 镜像）：
  - `do_one_initcall` 调 `mod->init` 前做 **cfi_jt 窗口检查**：`base=0xffffff8009588260, cmp ror2 < 0x572`；不在窗口 → `0x81f8a3c: mov x0,#typehash(0x2b3a43e29242445); mov x1,x19; bl __cfi_slowpath`（返回后仍 `blr x19`）。
  - `__cfi_slowpath`（`0xffffff80083b604c`）：先查一个**全局区间表**（`*(0xffffff800a422700)` 指向的结构：start/end/pages 位图；`0x83b6114` 起的 `lsr #12`/`cmp #0xfef`/`ldrh` 逐页位图校验）；不在该区间 → `bl __module_address(target)`；若命中模块则取 **`mod+0xE8`（`cfi_check`）**；为 0 → 走 `0x83b60e4` 打印 `CFI failure (target: [<%llx>] %pF)` 并跳 `__cfi_check_fail`。
  - `__cfi_check_fail`（`0xffffff80083b61dc`）：`printk(...)` → `brk #0x800` → `b .` 死循环 ⇒ **挂住 + 等看门狗复位**（与现象一致）。
- 结论：**无 CFI 的模块（`mod->cfi_check==0`）在 `mod->init` 调用处必进 CFI 失败死循环**；SELinux permissive 下能走到这一步。

## 由此细化的候选（下一步）

1. **模块侧 CFI**：用与内核相同/兼容的 clang + CFI 标志（`-fsanitize=cfi*`、LTO 等）编模块，使编译产物带 `__cfi_check` / typehash（`int (*)(void)` 要为 `0x2b3a43e29242445`）且 loader 填充 `mod->cfi_check` → `__cfi_slowpath` 调模块自带的 check 通过。
2. **让 loader 填 `cfi_check`**：确认 `mod+0xE8` 由谁写（loader 找模块里的 `__cfi_check` 符号？`module_finalize`/`module_frob_arch_sections`？）——若是按符号名，可尝试在无 CFI 模块里伪造该符号（值为一个直接 `ret` 的函数），使 slowpath 调用它后继续 `blr x19`。
3. **改 code/data 关 CFI**：
   - 改 `do_one_initcall` 的窗口/分支 或 `__cfi_check_fail`（→`ret`）——`.text` 写（STRICT_KERNEL_RWX；桥写被 HARDENED_USERCOPY「linear kernel text」拦，需另找写 text 路径）。
   - 改 `__cfi_slowpath` 的区间表/分支，或把 `mod->cfi_check` 在加载瞬间改非 0（需要写模块内存/竞态）。
4. **绕开 `do_one_initcall`**：模块 `init` 为 NULL 时跳过；后续如何执行模块代码另找入口（如模块的其它被调用的入口/hook）。

## 备注

- `finit_module` 的设备侧工具：`/data/local/tmp/kmload`（源码 `kmload.c`）；testko 在 `final/kmod/testko_final.ko`。
- 本次实验设备已被看门狗重启（当前 Enforcing、链失效），继续前需按 `projects/root-debug` 重跑链。
---

## 加载验证结果（2026-12-23）

### 结论：**成功加载**

```
su_ns -c "/data/local/tmp/kmload /data/local/tmp/testko_cfi.ko"
finit_module r=0 errno=0(Success)  KM_RC=0
# /proc/modules:  testko_cfi 20480 0 [permanent], Live 0x0 (O)
# /sys/module/testko_cfi 存在
```

模块能加载需要**三个补丁/条件**（缺一不可，逐项经实测）：
1. **`__cfi_check`**：全局、已定义、**4KB 对齐** 的桩函数（见 `testko_cfi.c`）。
2. **vermagic**：donor 4.9 树编出来的是 `4.9.82-perf+` → 改为 `4.14.186+`（`patch_vermagic.py`）。
3. **`struct module` 偏移**：内核 4.14-CFI 的 `init` 在 **0x168**（`do_init_module`: `ldr x0,[mod,#360]`），而 donor 4.9 的 `.gnu.linkonce.this_module` 重定位在 **0x158**；必须把 init/exit 重定位 **+0x10**（`patch_shift.py`: init 0x158→0x168，exit 0x2B8→0x2C8）。否则 0x158 被内核当成 `num_gpl_future_syms`（= init 指针的片段）→ 加载途中崩。

### 实测过程中的关键证据

- **未对齐的 `__cfi_check`**（stub 在 .text+0x0 未对齐）：`__cfi_slowpath`→`cfi_module_add`→`update_shadow`→`add_module_to_shadow+0x94` 触发 `BUG`（`tst x10,#0xfff` 检查 cfi_check 页对齐；x10 正是我们的 stub 地址）→ kmload 挂住 / 看门狗复位（pstore: `add_module_to_shadow+0x94`；x10=`…a020`）。
- **对齐后、但未 shift**：`load_module+0x2698` NULL 解引用（地址 0x8）。原因 = donor 的 init 指针位于 0x158，被内核按 4.14 读成 `num_gpl_future_syms`（= 0x8799e01）而 `gpl_future_syms`=NULL → 循环解引用 NULL。
- **无 stub 的 baseline**（testko_final.ko）：加载后静默挂住（无 oops 输出）→ 看门狗复位；并非此前记录的"do_one_initcall CFI failure"（见下"勘误"）。
- **三补丁齐备**：`finit_module` 返回 0、模块 Live、sysfs 存在 → **CFI slowpath 走了我们对齐的 `__cfi_check` 并返回，随后 `mod->init` 被调用**（若 CFI 仍失败会走 `__cfi_check_fail` 的 brk/死循环）。
- **卸载**：`rmmod testko_cfi` → `Device or resource busy`；`/proc/modules` 标 `[permanent]`（内核读 `mod->exit`=NULL）→ exit 偏移需再核对（+0x10 的猜测对 exit 不准），本次只完成"加载"验证。

### 勘误（此前结论）

- `final/kmod/README_完整方案.md` 曾写"insmod 被 CFI 阻断（do_one_initcall 对 mod->init 的 cfi_jt 范围检查）"。本次实测表明：**4.9 donor 模块在到达 do_one_initcall 之前就因 struct module 偏移不一致而崩/挂**；CFI 校验本身不是"禁止模块"，而是按 `mod->cfi_check` 放行（存在即可）。当前正确处理 = 上面的三补丁。
- 由 `__cfi_slowpath` 反汇编：`mod+0xE8` 为 `cfi_check`；`__cfi_check_fail` = printk + `brk #0x800` + 死循环。
- `add_module_to_shadow` 对 `cfi_check` 做 4K 对齐检查（`tst #0xfff` → BUG）；真实 clang CFI 模块的 `__cfi_check` 也是页对齐的。

### 文件

- `testko_cfi.c` / `Makefile` / `testko_cfi.ko`（已打 vermagic+shift）
- `patch_vermagic.py`、`patch_shift.py`
- `kmload.c`
---

## 复杂模块（CH341）装载验证（2026-12-23）

### 结论
- **usbserial 核心：加载成功**（`finit_module r=0`，`/proc/modules: usbserial … Live`，`/sys/module/usbserial`）。
- **ch341：未完成**——版本检查通过、模块进入 Loading 并开始注册（`/sys/bus/usb/drivers/ch341` 已出现），但随后在
  `usb_serial_register_drivers+0x144`（`usbserial`）的 list_add 写 `usb_serial_driver_list`（`.data+0x30`）时 **页错误**（`*pgd=0`，地址未映射）→ Oops → mrdump → 看门狗复位。

### 前置发现
- **Y76s 无 usb-serial**：`/proc/config.gz` 里 `CONFIG_USB_SERIAL` 未设置；vendor modules 无 usbserial；内核镜像无 `usb_serial_*`。
  ⇒ CH341 依赖的 `usb_serial_register_drivers` 等必须由我们自己带的 `usbserial.ko` 提供（4.9 donor 源码：`usb-serial.c`+`generic.c`+`bus.c`）。
- 参考 OPPO A5 记录：`SUMMARY_2026-11-04.md`（`ch341_rc=0` + `usbcore: registered new interface driver ch341`；`init@0x158` 与其 4.9 内核一致）、`SUKISU_PORT_4.9_STATUS_2026-11-01.md`（ch341.ko 7 条 __versions、this_module 0x300）。A5 是 4.9 内核，Y76s 4.14 需要 +0x10 的 init/exit 重定位（本工程已做）。

### 本轮实际步骤与结果
1. 构建（donor 4.9.82；加 `-include idr14.h` 把 `struct idr` 切到 **4.14 kheaders** 的布局；idr 4.9/4.14 完全不同）：
   - `usbserial.ko`、`ch341.ko`（CFI stub 见 `cfi_stub.c` / ch341.c 末尾；4K 对齐）
   - `patch_vermagic.py`（→4.14.186+）、`patch_shift.py`（init/exit 重定位 0x158/0x2B8 → 0x168/0x2C8）
2. `usbserial.ko`：直接加载 **r=0 / Live** ✔
3. `ch341.ko` 第一次：EINVAL；dmesg：`disagrees about version of symbol usb_serial_*` ×7。
   - 原因：ch341 的 `__versions` 有 7 条（来自 usbserial 构建的 Module.symvers，CRC 非零）；但在**外部模块**构建里，usbserial 导出的 `__kcrctab`/`__kcrctab_gpl` 是 0（重定位前为 0，加载后为真实 CRC 的 ABS64），消费者版本条目要求**同名同 CRC**，不匹配即拒绝。
   - 规则：**查不到名字只警告，查得到但 CRC 不符才拒绝**。⇒ 删/清空 `__versions`（`patch_versions_drop.py`，节大小置 0）→ 警告放行。
4. `ch341.ko`（`__versions` 置 0 后）：进入加载（`/proc/modules: ch341 … Loading`，usbserial refcount=1），随后 Oops：
   ```
   usb_serial_register_drivers+0x144/0x3a4 [usbserial]   list_add(&sd->driver_list,&usb_serial_driver_list)
   Unable to handle kernel paging request at ffffff992b00d030  (*pgd=0)
   ```
   ⇒ 待查：`usb_serial_driver_list` 的 .data 地址（应为 `usb_serial_driver_list@.data+0x28`，其 next/prev 有自引用 .rela.data 重定位）为什么会落到未映射页——疑似 4.9 usb-serial 核心与 4.14 内核的 **section/relocation 布局** 或 `module_enable_ro` 区域划分差异（下一步：加载后读 `/sys/module/usbserial/sections/` 与实际数据页；或用 4.14 头文件重建 usb-serial 核心）。
5. 其他 ABI 预检：`struct usb_driver` 4.9/4.14 相同；`tty_driver` 字段相同；`tty_operations` 4.14 多 `show_fdinfo`（在末尾、load 不受影响）；`struct idr` 4.9/4.14 完全不同（已用 idr14.h 解决）。


### 复验（2026-12-23 09:58，恢复后**只装 usbserial**）——复杂模块装载实验完成 ✔
- 先恢复链：`clean_push` + `run_chain` → `CHAIN-RESULT=OK`（Permissive，`su_ns` root，`CapEff=3fffffffff`，`modules_disabled=0`，无残留 usbserial/ch341/testko）。
- 只推/只装 `usbserial.f.ko`（md5 `39cc6000d02469f1a20ec800fac33da6`），**不装 ch341 / testko**：
```
finit_module r=0 errno=0(Success)   RC=0
/proc/modules: usbserial 45056 0 [permanent], Live 0x0000000000000000 (O)
/sys/module/usbserial /sys/bus/usb/drivers/usbserial /sys/bus/usb-serial  (存在)
/proc/tty/drivers: usbserial   /dev/ttyUSB   188 0-511 serial
dmesg: usbcore: registered new interface driver usbserial
```
- 稳定性：20s 后 uptime 1687→1713 连续、模块仍 Live（无 Oops/重启）；不插 USB、无 probe、无 /dev/ttyUSB* 设备。
- 结论：**复杂模块（4.9-donor 的 usb-serial 核心：110 个未定义符号导入、bus_register + tty_register_driver + usb_register 注册路径）在 Y76s 4.14-CFI 内核上单独装载成功**；ch341 的注册崩溃（见上）是后续待查项，不影响"核心可装载"的结论。

### 产物
- `ch341/usbserial.f.ko`、`ch341/ch341.f.ko`（已打 vermagic+shift；ch341 已 drop __versions）
- `ch341/idr14.h`、`ch341/cfi_stub.c`、`ch341/{usb-serial,generic,bus,ch341}.c`、`ch341/Makefile`
- 脚本：`patch_vermagic.py`、`patch_shift.py`、`patch_versions_drop.py`（+ `patch_versions_zero.py` 仅记录踩坑）
