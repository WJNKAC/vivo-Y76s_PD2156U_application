# kernel — y7s 原厂 boot 解包与 vmlinux ELF

## 产物

| 文件 | 说明 |
|---|---|
| `vmlinux_y7s_A11.elf` | IDA 直接加载的 ELF（AArch64，ET_EXEC，基址 `0xffffff8008080000`，57519 个 kallsyms 符号，191015 条重定位已应用） |
| `vmlinux_y7s_A11.sym` | 符号表文本（`地址 名字`，按地址升序），供交叉核对/导入其它工具 |

## 来源

- 输入镜像：`G:\Brands\vivo\Y系列\vivoy7s\安卓11原版全分区回读\boot.img`（67108864 B）
- 解包：`magiskboot unpack`（`C:\Users\<USER>\Desktop\busybox\busybox\magiskboot.exe`）

boot 头关键字段：

```
HEADER_VER    [2]      OS_VERSION [11.0.0]   OS_PATCH_LEVEL [2021-11]
KERNEL_SZ     [12196948]  KERNEL_FMT [gzip]
RAMDISK_SZ    [801042]    RAMDISK_FMT [gzip]
DTB_SZ        [96947]
CMDLINE       [bootopt=64S3,32N2,64N2 product.version=PD1913F_EX_A_8.7.25
               fingerprint.abbr=11/RP1A.200720.012 buildvariant=user]
```

- 解压后 Image：33501184 B，sha256 `217309d8f59770367918dbf2d99b6afe80d15462238126f99155593a5e395581`
- 内核版本串：`4.14.186-g42c8c426e-dirty`
- ELF sha256：`20a432eb01fd4ac2f1cbcd7469caa373a0d98d01f6a5c0b2e3ffb7e47cb4b7e0`

## 构建方法（可复现）

```bash
magiskboot unpack boot.img          # 产出 kernel / ramdisk.cpio / dtb
vmlinux-to-elf kernel vmlinux_y7s_A11.elf
```

vmlinux-to-elf 自动定位 kallsyms 与重定位表并还原基址：

```
kallsyms_names   @0x01426e00 (57519 symbols)
relocations      @0x18f2f58 - 0x1d52318 (count=191016)
base            0xffffff8008080000（由重定位偏移区间推得）
```

## 注意

- 符号集为 `CONFIG_KALLSYMS_ALL=n` 的形态：函数符号齐全，数据符号
  （`init_task` / `selinux_state` 等）不在表内，需要靠反编译或运行时定位。
- 该内核与 expdb 里崩溃现场打印的 `4.14.186-g42c8c426e-dirty #1` 同名，
  即崩机现场运行的就是这一棵内核（详见 `notes/EXP_DB-ANALYSIS-20261126.md`）。
- ELF 为重建产物：`.text` 与重定位后的数据段地址可信，`.bss` 仅为占位区间，
  不要以 .bss 内容做静态结论。

- 内核构建时间：`#1 SMP PREEMPT Tue Oct 22 20:25:10 CST 2024`（recovery 内 `uname -a`）——不是 2021 原厂构建，说明这份 boot 内含 2024 年自编译内核。
