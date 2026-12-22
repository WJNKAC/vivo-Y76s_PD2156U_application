# 4.14-GhostLock-Root

在基于 Linux **4.14** 的厂商 Android 内核上取得临时 root，并把 **KernelSU** 跑起来。
不解锁 bootloader，不刷分区，不留持久化修改。

**这是什么**：一套内核侧提权方法与配套脚本，用于在厂商锁死的 4.14 内核上建立可信的 root
上下文，并以此加载 KernelSU。

**这是什么人用的**：需要在一台无法解锁的中低端 Android 设备（2019–2021 年，内核 4.14）上做
内核研究，或需要为 KernelSU 准备 root 环境的人。

**这不是什么**：不是一键 root 工具。没有 App、没有一键脚本。它要求你按自己的机型重新测量
偏移量与 KASLR slide，然后按本文档的流程走。

**实测平台**：vivo Y7s（MT6768 / Android 11 / `4.14.186-g42c8c426e-dirty`）。
真机验证到真 root（`/proc/self/status` → `Uid: 0 0 0 0`）与 KernelSU 正常载入。

**不包含**：Zygisk / LSPosed 的生效实现，见下方范围说明。

[English](#english) · [中文](#中文)

---

## English

Temporary root and KernelSU bring-up on vendor Android kernels based on Linux **4.14**.
No bootloader unlock, no partition flashing, no persistent modification.

**What it is** — a kernel-side privilege-escalation method plus the supporting scripts, used to
establish a trustworthy root context on a locked vendor 4.14 kernel and to load KernelSU on top
of it.

**Who it is for** — people doing kernel research on devices that cannot be unlocked
(mid-range Android, 2019–2021, kernel 4.14), or people who need a root context for KernelSU.

**What it is not** — not a one-click root tool. No app, no installer. You re-measure the offsets
and the KASLR slide for your own device, then follow the procedure in these docs.

**Verified on** — vivo Y7s (MT6768 / Android 11 / `4.14.186-g42c8c426e-dirty`). Confirmed on
hardware up to real root (`/proc/self/status` → `Uid: 0 0 0 0`) with KernelSU loaded.

**Not included** — a working Zygisk / LSPosed implementation. See the scope note below.

### Capability matrix

| Capability | Status | Verification |
|---|---|---|
| Temporary root via a kernel memory primitive | supported | `id` → `uid=0`; `task->cred` resolves to a root cred |
| KernelSU as a loadable kernel module | supported | `cat /sys/module/kernelsu/parameters/dbg_rb` → `0` |
| KernelSU manager reports jailbreak mode | supported | manager status line `工作中 [越狱模式]` |
| Real root shell (`real_cred`, not only `cred`) | supported | `/proc/self/status` → `Uid: 0 0 0 0` |
| SELinux → permissive without reboot | supported | `getenforce` → `Permissive` |
| Zygisk / LSPosed modules executing | out of scope | zygote maps contain no zygisk segment |

The last row is out of scope. This repository documents the layer underneath it: obtaining a
consistent root context on a hardened vendor kernel. Zygisk and LSPosed depend on that layer
being correct, so treat the first five rows as prerequisites.

### Two credential pointers

On Linux 4.14 a task references two credential structures. Modifying only the first produces a
process that reports `uid=0` and still fails every privileged check.

| Field | Offset (reference target) | Consumers | After a naive crown |
|---|---|---|---|
| `task->cred` | `task + 0x640` | `getuid()`, `id` | `0` |
| `task->real_cred` | `task + 0x800` | `/proc/<pid>/status`, ptrace permission checks, `process_vm_writev` | unchanged |

`__ptrace_may_access()` with `PTRACE_MODE_*_REALCREDS` resolves the caller through
`current->real_cred`. A process holding a modified `cred` therefore cannot attach to another
process, and injectors that report success leave no trace in the target's address space.

Consequences:

- Use `commit_creds(prepare_kernel_cred(NULL))`. `commit_creds()` writes both pointers and
  maintains reference counts.
- Direct pointer assignment is not safe on this kernel. Three variants were evaluated; all
  three terminated the device.
- After changing credentials, avoid file operations. Record the pre-state first and read the
  result from outside via `/proc/<pid>/status`.
- `prepare_kernel_cred()` may sleep. Do not call it from a kprobe handler or any atomic context.
  `prepare_creds()` plus field edits plus `abort_creds()` is the interrupt-safe pattern.

### Pipeline

```
 0  Recon           getprop, partition table, kernel config
 1  KASLR slide     leak one kernel pointer, derive the slide for this boot
 2  R/W primitive   ghost chain: a keeper process drives a write pointer
 3  Credential set  commit_creds(prepare_kernel_cred(NULL))
 4  LKM delivery    four patch steps, then loop mount and insmod
 5  Command channel kernel-module daemon (cat/ls/insmod/loopmount/push/kill/chmod)
 6  Real root shell KSU module install → customize.sh → request/response bridge
 7  SELinux         single write to /sys/fs/selinux/enforce
```

Steps 1–3 are device specific and must be re-measured. Steps 4–7 are mechanical and carry over
unchanged.

### Loading a kernel module on a vendor 4.14 build

Four independent blockers. Each has a dedicated fix; skipping one yields `ENOEXEC` or a silent
reset rather than a diagnostic.

| Blocker | Symptom | Fix |
|---|---|---|
| `CONFIG_MODVERSIONS=y`, CRC table mismatch | `ENOEXEC` | `tools/modpatch.py --junk` — rename version entries so lookups miss and the kernel only warns |
| `struct module.init` relocated on the vendor tree | load fails without a message | `tools/modpatch.py --shift <in> <out> 0x150 0x160` |
| Unexported symbols; `kallsyms` masked by `kptr_restrict` even for root | unresolved symbol at load | `tools/und_abs.py --slide <delta>` — bake absolute addresses using this boot's slide |
| SELinux label on the module file | `avc: denied` during `insmod` | `tools/mk_ext2_xattr.py` — package the `.ko` into an ext2 image carrying `u:object_r:vendor_file:s0` |

Delivery detail: mount the image through `/data/media/0/<name>.img`. The `/sdcard/<name>.img`
path returns `rc=0` and an empty directory.

A slide is valid for a single boot. Confirm with `/proc/uptime` that the device has not restarted
between measurement and load; otherwise the module executes at incorrect addresses.

### Obtaining a real root shell

KernelSU executes `/data/adb/ksud` from init at four points during boot, and a KSU module's
`customize.sh` runs with full credentials when the manager installs it. This provides root
execution without re-running the memory primitive.

1. Build a module archive containing `module.prop` and `customize.sh`.
2. In `customize.sh`, start a poller and return normally. Do not call `exit`: it short-circuits
   the installer and produces a spurious failure report.
3. The poller watches `/data/local/tmp/<request>.sh`, which is writable from an unprivileged
   `adb shell`, executes it, and appends output to a log file.
4. Execute each request in a background subshell. A request that blocks otherwise occupies the
   single-threaded poller permanently, and it cannot be cancelled from the shell side.

`customize.sh` runs with `Uid: 0 0 0 0`. `scripts/rb.sh` is the host-side client for this channel.

`KSUD_PATH` resolves to `/data/adb/ksud` (`runtime/ksud.h`). Invoking it from `adb shell` does
not elevate: it runs as uid 2000 and terminates with `EACCES` when writing `/data/adb/ksu/bin`.
The manager path is the one that produces root.

### SELinux and environment details

- Disable SELinux without rebooting by writing `0` to `/sys/fs/selinux/enforce` through the
  kernel-module daemon.
- The daemon's `chmod <path> <mode>` parses `mode` as **decimal**. `chmod /data/adb 711` yields
  `0o1307` plus the sticky bit; `0o711` must be passed as `457`.
- `/data/adb` is `0700 root`, so `adb shell` cannot traverse it. `chmod /data/adb 457` resolves it.
- `call_usermodehelper()` invoked from a kernel module spawns in the kernel SELinux domain.
  Writes to `/dev/kmsg` and reads of `/data/local/tmp` are denied, and the helper returns exit
  status 1 (`rc=256`). This is a policy restriction, not a code defect.
- A KernelSU LKM does not persist across reboot; the bootstrap sequence runs per boot.
  `/data/adb/service.d` only becomes usable after KernelSU is loaded.
- `escape_with_root_profile()` begins with `if (cred->euid.val == 0) { "Already root, don't escape!" }`.
  A process that already holds a modified `cred` will not have `real_cred` corrected by KernelSU.

See [`docs/reference/pitfalls.md`](docs/reference/pitfalls.md) for the full catalogue.

### Where to start

The documentation is organised as a nine-stage walkthrough. Each stage produces the input for
the next one, so read them in order:

**[docs/README.md](docs/README.md)** — the documentation map: what to read, in what order,
and which parts are reference material.

```
01 environment → 02 recon → 03 bootstrap → 04 module build → 05 module load
   → 06 root shell → 07 KernelSU → 08 SELinux → 09 verification
```

Read [`SAFETY.md`](SAFETY.md) before the first device session.

### Repository layout

```
docs/      guide/     nine-stage walkthrough, read in order
           reference/ lookup material: offsets, scripts, artifacts, pitfalls
           appendix/  agent playbook, original long-form guide
src/       kernel-space sources: R/W primitive, credential handling, measurement
tools/     static analysis and kernel-module patch toolkit
scripts/   host-side recipes: chain driver, module build, bridge client
           archive/   superseded iterations, kept for reference only
device/    firmware fingerprints
kernel/    kernel configuration used for measurement
build/     build environment definitions and source patches
```

### Scope

Research tooling for hardware you own and control. The technique terminates the device under
some conditions; recovery may require physical power cycling. No step writes a partition or
unlocks a bootloader.

---

## 中文

在基于 Linux **4.14** 的厂商 Android 内核上取得临时 root，并把 **KernelSU** 跑起来。
不解锁 bootloader，不刷分区，不留持久化修改。

**这是什么**：一套内核侧提权方法与配套脚本，用于在厂商锁死的 4.14 内核上建立可信的 root
上下文，并以此加载 KernelSU。

**这是什么人用的**：需要在一台无法解锁的中低端 Android 设备（2019–2021 年，内核 4.14）上做
内核研究，或需要为 KernelSU 准备 root 环境的人。

**这不是什么**：不是一键 root 工具。没有 App、没有一键脚本。它要求按自己的机型重新测量
偏移量与 KASLR slide，然后按文档流程执行。

**实测平台**：vivo Y7s（MT6768 / Android 11 / `4.14.186-g42c8c426e-dirty`）。
真机验证到真 root（`/proc/self/status` → `Uid: 0 0 0 0`）与 KernelSU 正常载入。

**不包含**：Zygisk / LSPosed 的生效实现，见下方范围说明。

### 能力矩阵

| 能力 | 状态 | 判据 |
|---|---|---|
| 通过内核内存原语获取临时 root | 支持 | `id` → `uid=0`；`task->cred` 指向 root cred |
| KernelSU 以可加载内核模块运行 | 支持 | `cat /sys/module/kernelsu/parameters/dbg_rb` → `0` |
| KernelSU 管理器识别越狱模式 | 支持 | 管理器状态行 `工作中 [越狱模式]` |
| 真 root shell（`real_cred`，不只是 `cred`） | 支持 | `/proc/self/status` → `Uid: 0 0 0 0` |
| SELinux 转宽容，免重启 | 支持 | `getenforce` → `Permissive` |
| Zygisk / LSPosed 模块实际执行 | 不在范围内 | zygote 的 maps 中没有 zygisk 段 |

最后一项明确不在范围内。本仓记录的是它下面那一层：在加固的厂商内核上取得一致的 root
上下文。Zygisk 与 LSPosed 依赖这一层正确，因此前五项应当视为前置条件。

### 两个凭据指针

Linux 4.14 的一个 task 引用两个凭据结构。只修改第一个，会得到一个 `uid=0` 但所有特权检查
都不通过的进程。

| 字段 | 偏移（参考机型） | 使用方 | 粗糙加冕之后 |
|---|---|---|---|
| `task->cred` | `task + 0x640` | `getuid()`、`id` | `0` |
| `task->real_cred` | `task + 0x800` | `/proc/<pid>/status`、ptrace 权限检查、`process_vm_writev` | 保持原值 |

带 `PTRACE_MODE_*_REALCREDS` 的 `__ptrace_may_access()` 通过 `current->real_cred` 解析调用方。
因此仅修改了 `cred` 的进程无法 attach 其他进程，而报 success 的注入器在目标地址空间中
不会留下任何痕迹。

由此得到以下约束：

- 使用 `commit_creds(prepare_kernel_cred(NULL))`。`commit_creds()` 同时写入两个指针并维护引用计数。
- 在该内核上直接赋值指针不安全。已评估三种变体，三者均导致设备终止。
- 修改凭据之后避免文件操作。先记录前态，再从外部通过 `/proc/<pid>/status` 读取结果。
- `prepare_kernel_cred()` 可能睡眠，不可在 kprobe 处理器或任何原子上下文调用。
  中断安全的形式是 `prepare_creds()` + 字段编辑 + `abort_creds()`。

### 流水线

```
 0  侦察        getprop、分区表、内核 config
 1  KASLR 偏移  泄漏一个内核指针，推导本次开机的 slide
 2  读写原语    ghost chain：由 keeper 进程驱动写指针
 3  凭据设置    commit_creds(prepare_kernel_cred(NULL))
 4  模块落地    四道补丁，随后 loop mount 与 insmod
 5  命令通道    内核模块 side 的 daemon（cat/ls/insmod/loopmount/push/kill/chmod）
 6  真 root     KSU 模块安装 → customize.sh → 请求/响应桥
 7  SELinux     向 /sys/fs/selinux/enforce 写入一次
```

第 1–3 步因设备而异，必须重新测量；第 4–7 步为机械流程，可沿用。

### 在厂商 4.14 上加载内核模块

四个互相独立的阻塞点，每个都有对应修法。缺少任意一个，得到的是 `ENOEXEC` 或静默复位，
而不是诊断信息。

| 阻塞点 | 现象 | 修法 |
|---|---|---|
| `CONFIG_MODVERSIONS=y`，CRC 表不匹配 | `ENOEXEC` | `tools/modpatch.py --junk` —— 改名使查表落空，内核仅告警 |
| 厂商树中 `struct module.init` 位置变更 | 装载失败且无提示 | `tools/modpatch.py --shift <in> <out> 0x150 0x160` |
| 符号未导出；`kptr_restrict` 使 `kallsyms` 对 root 也掩码 | 装载时符号未解析 | `tools/und_abs.py --slide <delta>` —— 用本次开机的 slide 烘焙绝对地址 |
| 模块文件的 SELinux 标签 | `insmod` 时 `avc: denied` | `tools/mk_ext2_xattr.py` —— 把 `.ko` 打进携带 `u:object_r:vendor_file:s0` 的 ext2 镜像 |

投递细节：镜像通过 `/data/media/0/<name>.img` 挂载。`/sdcard/<name>.img` 会返回 `rc=0`
并给出一个空目录。

slide 仅在单次开机内有效。装载前用 `/proc/uptime` 确认设备未在测量与装载之间重启，
否则模块会在错误的地址上执行。

### 获取真 root shell

KernelSU 在开机过程中由 init 执行 `/data/adb/ksud`，共四处；KSU 模块的 `customize.sh`
在管理器安装时以完整凭据运行。这条路径提供 root 执行能力，无需重复触发内存原语。

1. 构造包含 `module.prop` 与 `customize.sh` 的模块归档。
2. 在 `customize.sh` 中启动轮询器，然后正常返回。不要调用 `exit`：它会短接安装器，
   产生虚假的失败报告。
3. 轮询器监视 `/data/local/tmp/<request>.sh`（未提权的 `adb shell` 即可写入），
   执行该脚本并把输出追加到日志文件。
4. 每个请求放在后台子 shell 中执行。阻塞的请求会长期占用单线程轮询器，
   且在 shell 侧无法取消。

`customize.sh` 的凭据为 `Uid: 0 0 0 0`。`scripts/rb.sh` 是该通道的 host 侧客户端。

`KSUD_PATH` 为 `/data/adb/ksud`（`runtime/ksud.h`）。从 `adb shell` 直接调用不会提权：
它以 uid 2000 运行，写 `/data/adb/ksu/bin` 时以 `EACCES` 终止。管理器路径才是产生 root 的路径。

### SELinux 与环境细节

- 免重启关闭 SELinux：通过内核模块 daemon 向 `/sys/fs/selinux/enforce` 写入 `0`。
- daemon 的 `chmod <path> <mode>` 按**十进制**解析 `mode`。`chmod /data/adb 711` 得到
  `0o1307` 加 sticky 位；`0o711` 必须传 `457`。
- `/data/adb` 为 `0700 root`，`adb shell` 无法穿越。`chmod /data/adb 457` 可解决。
- 在内核模块中调用 `call_usermodehelper()`，子进程落在 kernel 的 SELinux 域。
  写 `/dev/kmsg`、读 `/data/local/tmp` 均被拒绝，helper 返回退出码 1（`rc=256`）。
  这是策略限制，不是代码缺陷。
- KernelSU 的内核模块不跨重启保留，引导序列每次开机执行一次。
  `/data/adb/service.d` 只在 KernelSU 已加载之后可用。
- `escape_with_root_profile()` 开头为
  `if (cred->euid.val == 0) { "Already root, don't escape!" }`。
  已持有修改后 `cred` 的进程，KernelSU 不会为其修正 `real_cred`。

完整清单见 [`docs/reference/pitfalls.md`](docs/reference/pitfalls.md)。

### 从哪开始

文档按九个阶段组织成一条链，每一阶段的产出就是下一阶段的输入，请按顺序读：

**[docs/README.md](docs/README.md)** —— 文档地图：读什么、按什么顺序、哪些是参考资料。

```
01 环境 → 02 静态侦察 → 03 引导链 → 04 LKM 构建 → 05 模块装载
   → 06 真 root → 07 KernelSU → 08 SELinux → 09 验收
```

第一次上机前先读 [`SAFETY.md`](SAFETY.md)。

### 目录结构

```
docs/      guide/     九个阶段的主线教程，按顺序读
           reference/ 查阅型资料：偏移量、脚本清单、产物复用、坑位
           appendix/  委派手册、原始长文
src/       内核态源码：读写原语、凭据处理、量测
tools/     静态分析与内核模块修补工具集
scripts/   host 侧配方：链驱动、模块构建、桥客户端
           archive/   历史迭代版本，仅供查阅
device/    固件指纹
kernel/    测量所用内核配置
build/     构建环境定义与源码补丁
```

### 范围

面向自有、可支配硬件的研究工具。该技术在某些条件下会终止设备，恢复可能需要物理断电重启。
本仓任何步骤都不写分区，也不解 bootloader。
