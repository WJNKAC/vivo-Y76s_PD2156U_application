# src/late_load —— 链上需要的源码

这些是 root-apatch 重放链在设备上需要、但不属于重放编排本身的源码；重放脚本/资产在 `../../manual_replay/`。

## sctool.c
KernelPatch supercall 小工具（freestanding、无 libc；`_start` 取 sp 传入）。
- 无参数：`SUPERCALL_HELLO(0x1000)` → 打印 magic（校验 `0x11581158`）
- `reset <path>`：`SUPERCALL_SU_RESET_PATH(0x1111)`（`apd replay` 用它把 LKM su 路径设为 `/system/bin/su`）
- `ver` / `kver`：KERNELPATCH_VER(0x1008) / KERNEL_VER(0x1009)
- 实现要点：`syscall(45, key, cmd, arg...)`；syscall 45 被 LKM 的 supercall hook 接管。

构建（把产物放到 `manual_replay/pack/sctool`，已提交的二进制即由本源码构建）：
```
NDK=<android-ndk>/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang
"$NDK" -nostdlib -static -fno-stack-protector -fno-builtin -Wl,-e,_start -O2 \
  -o ../../manual_replay/pack/sctool sctool.c
```

## module/
APatch 用户态测试模块源码（`module.prop` + `post-fs-data.sh` / `post-mount.sh` / `service.sh` / `boot-completed.sh`）。
每个阶段脚本向 `/data/local/tmp/replay/lateprobe.log` 追加一行（阶段、`APATCH_LATE_LOAD`、`AP_MODULE`、uid、SELinux 域）。
`manual_replay/clean_push.sh` 在主机上把这些文件现场打包为 `apatchprobe.zip`（不入库）。

模块 id 必须匹配 `^[a-zA-Z][a-zA-Z0-9._-]+$`；`apd module install` 在 zygote 存活时（BOOTMODE）装入
`/data/adb/modules_update`，随后 `apd post-fs-data` 迁到 `/data/adb/modules` 并执行阶段脚本。
