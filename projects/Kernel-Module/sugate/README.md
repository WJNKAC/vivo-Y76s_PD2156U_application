# sugate — 解除 vivo 对名为 `su` 的可执行文件的执行拦截（PD2156 / 4.14.186+）

## 现象（用户态实测，2026-12-23，链 Permissive/root）
- 设备：`3538956564001EV`，Y76s，4.14.186+（SDK 5.22.30），`_stext` 链接 `0xffffff8008081000`。
- 规则：**执行路径 basename 恰好为 `su` 就被拒（EPERM）**，与 setuid 无关、非 root 任一 uid 都拦、**在路径查找前判定**
  （`/nonexistent/su` 也返回 EPERM；`su_x/asu/xsu/SU/su.txt` 等正常）。
- root(uid0) 不拦；uid 2000/1000/10123 都拦。
- 记录来源：`docs/GHOSTLOCK_交接文档_2026-12-05.md` §103.979、“改名记录” `su_ns`/`shx`/`mwysc`；
  `refs/4.14-GhostLock-Root/build/ksu-src/feature/sucompat.c` P58 注释（“vendor anti-root execve hook denies ANY path ending in `/su` BEFORE lookup”）。

## 内核机制（反汇编 Y76s 镜像得出）
1. `sys_call_table` 里 18 个 syscall（setxattr 系、mount、fchmod 系、openat、init_module、ptrace、set*uid、clone、execve、finit_module、execveat 等）
   先走 `0x8084d34..` 的 stub（`mov x20,#N; b 0x8084d00`），common 先调 `0x8216cb8(current)`（cred 预检，非 root 直接放行），
   再经第二张表（literal `0x8084cf8`）跳到实际 handler；
2. `sys_call_table[221]` → cfi_jt `0x9569570` → `0x8472b04`（隐藏的 sys_execve）；
   `sys_call_table[281]` → cfi_jt `0x9567b3c` → `0x8472b54`（隐藏的 sys_execveat）；
   二者 → `0x8472198`（隐藏的 do_execveat_common）；
3. exec 路径里有两处 **basename=="su"** 检查（都调用同一谓词 `0x8662a28`）：
   - **查找前**：`0x84721fc` 调 `0x8664dc0` → `0x8664e64`（`strrchr('/')` 取 basename，比较 `'s','u',0`，谓词非 0 则 `csetm w0, ne` 成 -1）；
   - **打开后**：`0x84723cc` 调 `0x8664ec4`（dentry name len==2 且 `"su"`，同样 `csetm w0, ne`）；
   - 前置检查仅在 cred 的 uid/gid/suid/sgid/euid/egid **全非 0** 时生效；root 直接放行。
4. kallsyms 不完整（`sys_execve/do_execve/do_execveat_common/set_memory_x/__set_fixmap/aarch64_insn_patch_text` 都查不到），
   且 Y76s 关闭 KPROBES/FUNCTION_TRACER、无 `set_memory_rw` 导出，因此定位靠 `sys_call_table` 读表 + 反汇编，改文本靠页表。

## 解除方式（`sugate.ko`）
- 把两处 `csetm w0, ne`（`0x5a9f03e0`）改成 `mov w0, wzr`（`0x2a1f03e0`）：
  - A = 链接 `0xffffff8008664ebc`（`0x8664e64` 内）
  - B = 链接 `0xffffff8008664f38`（`0x8664ec4` 内）
- 只读页写原语（模块内，无需 kprobes）：读 `TTBR1_EL1` → 39-bit/4K/3 级页表遍历（该地址是 **2MB block** 映射）→
  清 AP[2](bit7) → TLB 刷新 → 写两条指令 → 恢复描述符 → 刷新 TLB/I-cache（`flush_icache_range` + `ic ialluis`）。
- 安全校验：写前读回指令必须为 `0x5a9f03e0`，且 leaf 物理地址与 `va - kimage_voffset` 吻合；已改过（`0x2a1f03e0`）则幂等返回。

## 构建
源码：`gprobe.c`（读表/确认隐藏符号）、`sugate.c`（打补丁）。共用 `Makefile`（`obj-m := gprobe.o sugate.o`）。
```sh
ln -sfn <本目录> /tmp/sugate
Y=/data/用户/项目/Kernel/Android-noGKI/vivo_y19_source/src/vivo_y19
make -C "$Y" M=/tmp/sugate modules ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
  CC=aarch64-linux-gnu-gcc KCFLAGS="-Wno-error -DCONFIG_CFI_CLANG=1 -DCONFIG_CFI_CLANG_SHADOW=1" \
  # 产物 sugate.ko / gprobe.ko（含 __cfi_check 4K 对齐桩；struct module init=0x168 无需 shift）
cd <本目录>
python3 patch_vermagic2.py <ko> /tmp/raw.ko          # 4.14.186+ SMP preempt mod_unload modversions aarch64
python3 ../patch_versions_drop.py /tmp/raw.ko out.ko    # Y19 CRC 与目标不符 → drop __versions
```

## 装载与验证（链已起，root）
```sh
adb push out.ko /data/local/tmp/sugate.ko
adb shell '/product/bin/su_ns -c "/data/local/tmp/kmload /data/local/tmp/sugate.ko"'
```
- 修前（uid 2000）：`/data/local/tmp/sutest/su` → exit 1(EPERM)；`.../none/su` → 1；`su_x` → 0。
- 修后（uid 2000、1000、10123）：`/data/local/tmp/sutest/su -c id` → uid=0、rc=0；`/nonexistent/su` → 2(ENOENT)；`su_x` 正常。
- `/product/bin/su`（旧 Superuser setuid su，已废弃）：**execve 已成功**（不再是 EPERM），但其自身仍因 setuid 不生效而 exit 1（本任务范围外）。
- 卸载 `rmmod sugate` 后补丁仍在（文本已改）；重新装载会打印 `already patched`；**重启复位**，需重跑链后重新装载。

## 备注 / 隐患
- 该补丁去掉的是 vivo“名为 su 的 exec”拦截（两处），不改变其它安全策略。
- **Y76s 的 `struct task_struct` 布局与 Y19 头不同**：Y76s `cred` 在 `current+1592 (0x638)`，
  Y19 头是 `0x798`；`prepare_creds` 用 `[current,#1592]`。⇒ 用 Y19 头编译的 KernelPatch LKM 的
  task_struct 相关偏移不可信（如 cred 相关），需按 Y76s 反汇编修正（`root-apatch` 适配时注意）。
- 目标工程自带 `sugate`/`gprobe` 的 `.ko` 可按上面命令重建；`work/build/sugate/` 是本次产物。
