# root-apatch/manual_replay —— APD 官方 late-load 自动重放

> **当前目录约定（2026-12-24）**：`pack/` 只保留当前完整 root-APatch 基线（ghostlock v5.82 + `ghost_env.final.sh`）；
> 调试用 ghostlock 变体与 env 已移到 `work/tools/`；最小探测 App 在 `work/ashmem_path/minimal_app/`；
> 本目录 `docs/` 放链基线、回归和酷安根因文档，原始日志/证据仍在 `work/results/`。
> 带 v5.73–v5.80 记录的历史文档是当时状态，不代表当前 pack 布局。

从空 `/data/adb` 出发，用 **官方 APD**（从设备已安装的 APatch 管理器 APK 提取）执行
`apd late-load --module kernelpatch.ko`，自动验证 **LKM 载入 → su → APatch 模块 → APD 启动**。
重放目录只属于 root-apatch；链上需要的源码在 `../../src/`（模块脚本 `src/late_load/module/`、`src/late_load/sctool.c`、
以及 LKM `src/kernelpatch/`）。

> **运行方式仅限 ADB**：本目录只由主机 `adb` + `clean_push.sh` 推送驱动，链在设备 `adb shell` 域执行。
> **不支持 Termux/APP 域**：APP seccomp/SELinux 拒绝 `perf_event_open`、`sched_setattr`、`mount`、
> `finit_module` 等关键 syscall；测试记录见 [APP_DOMAIN.md](APP_DOMAIN.md) 与
> `work/results/termux_app_domain/`。不要把包复制到 Termux 或 SD 卡后直接运行。


> **2026-12-24 16:43 app 回归**：链后 app 打开 `/dev/ashmem` 被拒（CursorWindow `error -13`），
> 酷安/图库/输入法等崩溃；干净 boot 正常。**policy 对比显示 APatch 注入没有改 app 规则**
> （纯追加 +1029，含 Magisk 1025 与 kernel 4）。进一步对照（间歇）：root-only 17:46/17:52 崩，17:58 连续 5 次新进程正常；
> 不能把 root-only 单次结果当作稳定复现。
> 见 [COOLAPK_ASHMEM.md](COOLAPK_ASHMEM.md)、[SELINUX_POLICY_DIFF.md](SELINUX_POLICY_DIFF.md)、
> `work/results/coolapk_crash/`、`work/results/selinux_policy/`；链后需增加 app smoke test。

> **2026-12-24 16:13 长稳回归**：v5.80 链后约 30min 空闲发生 kernel panic（`unmap_page_range`/页表损坏），
> 见 [REBOOT_1613.md](REBOOT_1613.md) 与 `work/results/reboot_1613/`。此前 21/21 只覆盖 20/60s soak，
> **当前实验版本不能视为长稳通过**；长稳需另做 30–60min idle soak。

> **2026-12-24 18:03 新回归**：完整 v5.80 链在 root 阶段失败于 O3 `FINM STABLET ok` 之后的
> `configfs_read_file`：`file->private_data`/fake configfs_buffer 为空（NULL+0x58）→ stack-protector panic；
> 未到 APatch。O3 仅稳定 T，未稳定 B/private_data。见 `work/results/chain_1803/RESULT.md`。

> **2026-12-24 18:10 资产回归**：完整链在 late-apatch-start 失败（`no-lkm`）；设备侧
> `pack/late/kernelpatch.ko` md5=`efefff...`，host=`ca332f...`；17:55 clean_push 曾校验 ca332。
> 需要检查设备侧 KO 被谁改写/恢复并复测；详见 `work/results/chain_1810/RESULT.md`。

> **2026-12-24 18:19**：重新 clean_push 后 KO 恢复 `ca332...`，完整链 `CHAIN-RESULT=OK`（O3 本次通过）；
> 但酷安在完整链后仍稳定崩溃（ashmem AVC）；杀掉 manager/APD 后仍崩；进一步 rmmod LKM、删除 /system/bin/su 后仍崩，排除这些单点，剩 APatch policy 持久状态/残留。18:03 O3/STABLET 与 18:10 KO 资产不一致是独立问题。

> **2026-12-24 18:31**：尝试 rmmod LKM 后从 magisk-domain root reload stock policy，
> 触发 kernel panic（AEE `KE at 0x34ff4a90257f6`）；随后 root-only pstore 又 `misc_open` panic。
> stock/post policy 隔离仍未完成，详见 `work/results/chain_1831/RESULT.md`。

## 用法（一次自动重放，失败重启重试）
```sh
cd projects/root-apatch/manual_replay
SERIAL=3538956564001EV ATTEMPTS=3 sh work/run.sh          # 默认 keep，保留 /data/adb 授权
sh work/run.sh --fresh                                 # 显式全新重放，清理 /data/adb
```
`work/run.sh` 每轮：`adb reboot` → 等 boot → `clean_push.sh` → 设备内 `run_chain.sh`（`< /dev/null`）→ 解析结果。
`clean_push.sh` 前置需要：
- 设备已安装 APatch 管理器 `me.bmax.apatch`（APD/busybox 从它的 APK 现场提取，不入库）；
- `../../work/build/kernelpatch.ko` 已按 `../../work/README` 构建（4.14 + `CONFIG_KP_414_COMPAT=y`，含 Y76s 补丁，见下）；
- 主机 `adb` / `unzip` / `python3`。

成功输出：
```
LATE-LOAD=OK / SU=OK / MODULE=OK / APD=OK
CHAIN-RESULT=OK daemon=<pid> shx=<pid> su_ns=ok late_load=ok su=ok module=ok apd=ok log=<log>
LATE-LOAD-RESULT=OK attempt=<n> log=/tmp/root_apatch_late_attempt<n>.log
```
手动跑（先 `sh clean_push.sh`，并确保设备为新 boot、/data/adb 干净）：
```
adb -s 3538956564001EV shell "sh /data/local/tmp/replay/pack/run_chain.sh < /dev/null"
```
> stdin 必须 `< /dev/null`：`apd boot-completed` 起的 `uid-listener` 会继承调用者的 stdin socket，
> 否则链跑完后 adb shell 不返回（链内部事件命令也已重定向）。

## 结构
```
manual_replay/
├── clean_push.sh          # 唯一推送脚本（主机）：清理 + 只推 pack/ 到设备，补 late/ 资产
├── pack/                  # 当前基线运行包：pslide3、ghostlock v5.82、run_chain.sh、apatch_start.sh、env 等
│   ├── pslide3 ghostlock_v5.82 rd_daemon2.sh shx su_ns
│   ├── run_chain.sh       # 设备链：root 链 → rd.req 直接投递 root_payload → APatch late-load → 校验/管理器
│   ├── root_payload.sh    # root 获取后直接执行的脚本（调用 apatch_start.sh；无 shx/su_ns）
│   ├── persist_chain.sh   # 不清理 /data/adb 的跨重启持久化测试
│   ├── apatch_start.sh    # 提权后 APatch 侧单入口：clean/--keep、APD、官方 late-load、su/busybox
│   ├── ghost_env.base.sh  # ghostlock_v5.73 基线 env
│   ├── ghost_env.final.sh # 当前基线 env（ghostlock_v5.82；run_chain 默认加载）
│   ├── misc_check.sh      # O1 misc 校验
│   └── sctool
├── docs/                  # 文档（仅 ADB 方式）：README/APP_DOMAIN/O1-O4/AB_RESULTS/BASELINE/RESULTS_*
├── source/                # ghostlock 源码（v5.73–v5.83 + kernelsnitch）和构建说明
│   └── ghostlock/
└── work/                  # 工作目录：A/B 工具、变体、结果
    ├── run.sh             # 主机：重启 → clean_push → 链 → 解析/重试
    ├── stats.sh           # 主机：N 次新 boot 统计；失败抓现场
    ├── ab.sh              # 主机：A/B 驱动（OVERRIDE + MISC_CHECK）
    ├── ab/*.env           # ghostlock env 变体
    ├── tools/ghostlock/   # 历史/调试 ghostlock 变体（v5.73–v5.81d、v5.83）
    ├── tools/env/         # 调试 env（o3debug/v582/v583）
    ├── ashmem_path/minimal_app/ # 最小 ashmem/CursorWindow 探测 App
    ├── README.md          # 工作目录说明
    └── results/           # 全部结果（ab/、stats-*、termux_* 证据）
```
`pack/` 是唯一被推送进设备运行的目录：`clean_push.sh` 将 `pack/` 推到
`/data/local/tmp/replay/pack`，并将 APD/busybox/kernelpatch.ko/测试模块/sctool 放入设备侧
`pack/late/`；测试 env 以 `pack/ghost_env.override` 形式推送（仅 A/B/调试时）。
另外 `clean_push.sh` 会把从 APatch APK 提取的 busybox 同时放到设备侧 `pack/busybox`：
ghostlock 的 `rd_daemon` 由 `$BASE/busybox` 启动，缺少它会在 `daemon spawn` 后出现 `FAIL(no-shx)`。
当前完整链**不启用 shx daemon/socket**：`rd.req` 直接执行 `pack/root_payload.sh`，由 root 调用
`apatch_start.sh` 完成官方 APD late-load；随后统一使用 `/system/bin/su`。
测试后用 `work/tools/cleanup_tmp.sh` 清理 root 产生的 `del_me`/`prod-*`/`rd-upper`/`rd-work` 等临时项，
并把 replay 日志权限设为可读写；`apatch_start.log`、`shx_*.log`、`rd.log` 为 0666。
运行期设备侧 `pack/late/`（clean_push 生成）：`apd`、`busybox`、`kernelpatch.ko`、`apatchprobe.zip`、`sctool`。
测试模块 zip 由 `../../src/late_load/module/` 现场打包为 `apatchprobe.zip`；**不提交 APD/busybox/ko/zip**。

> 自挂 su 已取消：pack 里不再有 `su`/`busybox`，ghostlock 也不再带 `KS_PROD`，不创建 `/product/bin` 覆盖层；
> root 命令桥只用 `/data/local/tmp/su_ns`（shx 客户端）。`su` 完全由 APatch（LKM sucompat + `/data/adb/apd`）提供，
> APD 的 busybox 来自管理器 APK（装到 `/data/adb/ap/bin/busybox`）。

## 链上步骤
1. **root 链**：`pslide3` 取 slide → `ghostlock_v5.73` 起 root daemon → 经 `rd.req` 起 `shx srv` → `shx cli` /
   `/data/local/tmp/su_ns` 验 root。不挂载/复制任何自建 su。
2. **APatch 单入口 `apatch_start.sh`**（经 `/data/local/tmp/su_ns -c`，root；默认 clean，`--keep` 不删 `/data/adb`）：
   - 断言 `/sys/module/kernelpatch` 不存在（否则需新 boot；`work/run.sh` 会重启重试）；
   - clean：清理旧 APD 进程与 `/data/adb/{ap,apd,modules,modules_update}` 并断言干净；keep：不删除 `/data/adb` 下任何文件；
   - 安装官方 `/data/adb/apd`（APK `libapd.so`；clean 或缺失时），不预建 `su_path`/`package_config`/`jailbreak`/`modules`；
   - 官方 `apd late-load --module .../kernelpatch.ko --package-name apd-no-manager`（daemonize → 轮询）；
   - LKM 一出现就立刻用官方 supercall `SUPERCALL_SU_RESET_PATH(0x1111)` 把 su 路径设为 `/system/bin/su`
     （与 manager `nativeResetSuPath` 相同；重试到 `RC 0`；不写 /data/adb 文件、不挂载 su）；
   - 等 `getenforce`→Enforcing；失败 dump `logcat APatchD`/dmesg；
   - 确保官方 busybox（`su -c` 在 magisk 域安装 `/data/adb/ap/bin/busybox` + apd/magiskpolicy/resetprop 链接；
     enforcing 下 shell 域不能写 `/data/adb`）；
   - 返回 `APATCH-START=OK mode=clean|keep`。
   - **不启动管理器**：管理器由 driver 在 busybox + 模块阶段完成后启动（原因见下）。
3. **管理器启动时序（授权页修复）**：`apd late-load` 默认会在末尾重启管理器，但那一刻 su 路径/环境还没就绪，
   其 libsu root service 起不来，之后超级用户页报 `Unable to connect to the root service`（手动重启 app 才恢复）。
   因此 `apd late-load` 用占位 `--package-name` 不做提前启动；`run_chain.sh`（uid2000）在所有检查/模块阶段完成后
   `am force-stop` + `am start` 启动**一次**管理器（实测首次打开超级用户页即可加载；apatch_start 用 root shell 提前启动不行）。
   `/data/adb/ap/jailbreak` 仍由官方 late-load 创建并校验（主页「越狱模式」来自它）。
4. **`run_chain.sh` 检查**（uid2000 shell；特权经 `su`）：
   - `command -v su` → `/system/bin/su`（LKM `getname_flags` 探针把缺失的 su 呈现为 sh）；
   - `su -c 'id; cat /proc/self/attr/current'` → `uid=0(root)`、`u:r:magisk:s0`；dmesg `KernelPatch LKM ready`；
   - `su -c sctool` → HELLO `0x11581158`；`su -c 'test -f /data/adb/ap/jailbreak'`、Enforcing、`apd --version`；
   - busybox 存在性（由 apatch_start 安装）；
   - `apd module install` 测试模块 → `apd module list` 含 `apatchprobe`；
     `apd post-fs-data` → `apd services` → `apd boot-completed`（不跑 `soft-reboot`）；
   - `/data/local/tmp/replay/lateprobe.log` 四阶段标记（`late=1 mod=apatchprobe uid=0 ctx=u:r:magisk:s0`）；
   - `/proc/*/cmdline` 出现 `uid-listener`；`/data/adb/ap/log` 存在；
   - 末尾 `am force-stop/am start` 启动管理器并校验进程。
5. 汇总 `LATE-LOAD=OK / SU=OK / MODULE=OK / APD=OK` → `CHAIN-RESULT=OK ...`；失败 `FAIL(late-<stage>)` 且 exit 1。

## 依赖的 LKM 4.14 补丁（在 `../../src/kernelpatch`）
- `lkm/core/init.c`：Y76s 的 `security_load_policy()` vendor 守卫（link `0xffffff800954f258`，唯一调用者）返回非 0 → `-EPERM`，
  在线重载 SELinux policy 被拒。LKM init 把其入口改成 `mov w0,wzr; ret`（先校验首指令 `0xd10143ff`；`_stext` slide 换算）。
  之后 apd 内嵌 magiskpolicy `--live` 成功、`enforce=1`、jailbreak 正常写入。
- `lkm/supercall/accctl.c`：保持 `prepare_kernel_cred(NULL)` 基，改为**尽力 translabel** 到 `u:r:magisk:s0`
  （policy 注入后成功；否则软失败保持 kernel 域）→ enforcing 下 su/APD/模块脚本在 magisk 域运行。
- `lkm/supercall/{dispatch,kstorage}.c`：补上 `SUPERCALL_KSTORAGE_ALLOC_GROUP/WRITE/READ/LIST_IDS/REMOVE`
  （0x1040-0x1044）——管理器的授权页开关（`nativeGrantSu`/`nativeSetUidExclude`/`nativeRevokeSu`）依赖它们
  维护 su allowlist 与 `KSTORAGE_EXCLUDE_LIST_GROUP(1)`；并把 `kp_kstorage_remove` 改为幂等（不存在返回 0，
  与上游 `remove_kstorage` 一致），否则 toggleSu 会因 remove 返回 -ENOENT 判定失败。

## 注意
- 不做 `apd soft-reboot`（不重启 framework）；不测 Magica（ro.debuggable=0 不适用）。
- 不手工建立 `/data/adb/ap`、`su_path`、`package_config`、`jailbreak`、`modules`；全部由 APD/事件命令创建。
- 不自建/挂载 su，也不修改 `/product/bin`；`/system/bin/su` 与 `/system/bin/kp` 都是 LKM 探针/路径映射的虚拟呈现（`su_path` 决定）。
- ghostlock 偶发内核重启（exploit 侧）；`work/run.sh` 重启重试覆盖。

## 成功率统计（多次运行）

```
SERIAL=3538956564001EV TRIES=6 TAG=diag3 sh work/stats.sh
sh work/stats.sh --selftest        # 只验证失败采集/解析路径（不跑链）
```
每次 = 全新 boot 单次尝试（`adb reboot` → `clean_push.sh` → `run_chain.sh`）；分类 OK / ROOT-FAIL（根链/ghostlock 阶段）/
APATCH-FAIL（`FAIL(late-*)` 或根链通过后 APatch 阶段无结果）。失败时在下一轮 `clean_push` **之前**立即抓取：
- host 输出、`/data/local/tmp/replay` 全量顶层文件（selc/trace/apatch_start.log/apd_logs/last_kmsg/late*）；
- `/sys/fs/pstore/console-ramoops`（shell 可读，≈`/proc/last_kmsg`；`/proc/last_kmsg` shell EACCES，root 时另存）与 pmsg；
- AEE：`/data/vendor/aee_exp/db_history` 新增行、对应 `db.fatal.*.KE/{ZZ_INTERNAL,BUILD_INFO}`、dbg（gzip 无压缩收益 → 放
  未入库的 `work/aee/<TAG>/`，结果里留 `dbg_pointer.txt`）；
- 设备状态/dmesg/logcat APatchD/管理日志/`/data/adb/ap/log` 尾部；
- `parse.txt`：slide（host=selc=pstore Kernel Offset）、最后 FINM 阶段、最后 w/stamp、对象状态（UHID/STAGE0/CVERIFY/UNLINKF/…）、AEE 异常点、是否重启。
- **boot_id 会被 ghostlock 中途改值**（本机实测），重启判定用 uptime + bootreason + adb 失联。

2026-12-23 结果：
- 基线首批 16 次：整链 12/16，根链成功 13/16，根链成功下 APatch 侧 12/13；3 次 ROOT-FAIL（AEE `__cfi_check_fail`/`misc_open`），
  1 次 APatch 阶段 no-result（AEE `misc_open`，后归因 ghostlock 残留 misc 损坏）。详见 [RESULTS_stats.md](RESULTS_stats.md) 与 `work/results/stats-20261223/`。
- 增强诊断重跑 12 次（diag1/diag2）：整链 8/12，4 次 ROOT-FAIL 全部抓齐现场；无 APatch 阶段失败。累计 28 次：整链 20/28、
  根链成功 21/28、根链成功下 APatch 侧 20/21、明确 `FAIL(late-*)` 0；所有失败均有内核异常证据（ghostlock CFI 失败或
  任意进程 `misc_open` 崩溃）。详见 [RESULTS_diag.md](RESULTS_diag.md) 与 `work/results/stats-diag{1,2}/`。

## A/B：ghostlock flag 与 O1/O2/O3

- `pack/ghost_env.base.sh` 保存基础 env；`run_chain.sh` 在 base 后自动加载
  `ghost_env.final.sh`（当前基线），再 source 可选 `/data/local/tmp/replay/pack/ghost_env.override`
  （`KEY=VAL` 或 `unset KEY`）。无 override 时就是当前 v5.82 基线。
- `clean_push.sh` 支持 `ENV_FILE=<env>`（push 为 override）；`pack/ghost_env.final.sh` 为当前基线（ghostlock v5.82）：
  `unset KS_MLSAVE KS_MLRESTORE_EARLY KS_SNAP KS_FDS; GHOST_BIN=ghostlock_v5.82; KS_FASTHEAD=1; KS_STABLE_T=1;
  KS_FASTOPEN=1; KS_NO_PREOPEN_SNAP=1`（O2 快速恢复 head + O3 稳定 fops T + O4 缩短 open 前窗口；详见 O2/O3/O4_RESULTS.md）。
  历史调试版本见 `work/tools/ghostlock/`；使用旧 env 时需先 clean_push，再把对应 ghostlock 二进制复制到设备侧 pack，
  见 `work/tools/README.md`。
- `pack/misc_check.sh` 校验 `/proc/misc` 41 项与 `/sys/class/misc`/golden 一致、开 `/dev/{ashmem,ion,uhid,alarm}`、
  可选 soak；`work/stats.sh` 的 `OVERRIDE=`/`MISC_CHECK=1`/`SOAK=` 会在 root 后（M1）与 late 后（M2/soak）跑校验。
- 用法：
  ```
  # 单个 variant，3 次全新 boot，soak 60s
  SERIAL=... TRIES=3 SOAK=60 sh work/ab.sh v2_mlsave0
  # 普通 run 使用候选 env
  sh work/run.sh   # 默认即当前 v5.82 基线
  ```
- 结果/结论见 [AB_RESULTS.md](AB_RESULTS.md)、[O1_RESULTS.md](O1_RESULTS.md)、[O2_RESULTS.md](O2_RESULTS.md)、
  [O3_RESULTS.md](O3_RESULTS.md)：`v2_mlsave0` 18 次 17 OK（1 次 forge-window misc_open、0 CFI）；
  O1 将 CFI 精确目标定位为伪造 `T.read`=`configfs_read_file.cfi_jt` 运行地址高 32 位被清零；
  O2 仅 fasthead 11/12（1 次 open 前 misc_open）；O2+O3 v5.79 18/18；O2+O3+O4 v5.80 **21/21**
  （0 CFI/0 misc，含 3 次 soak60/复现；O4_RESULTS）。

## 跨重启授权持久化验证（不删除 `/data/adb`）

当前默认 `work/run.sh` 不清理 `/data/adb`（keep，保留授权/APD/模块）；只有 `work/run.sh --fresh`
才做全新重放。验证「授权跨重启保存」直接使用默认 `work/run.sh` 或 `persist_chain.sh`：

1. 当前 boot 的「超级用户」页给某个非默认应用打开授权（如 DeepSeek），管理器会写
   `/data/adb/ap/package_config`（`pkg,exclude,allow,uid,to_uid,sctx`）；Shell 的授权来自 LKM 默认 allowlist（uid 2000/0），
   不算持久化证据。
2. 重启（不要清 `/data/adb`）：`adb -s 3538956564001EV reboot`。
3. boot 后（`clean_push.sh` 只动 `/data/local/tmp/replay`，可照常跑）：
   ```
   cd manual_replay && sh clean_push.sh
   adb -s 3538956564001EV shell "sh /data/local/tmp/replay/pack/persist_chain.sh < /dev/null"
   ```
   `persist_chain.sh` = 根链 + `apatch_start.sh --keep`（**不**清理/不删除 `/data/adb` 任何文件）+ 校验 + 末尾启动管理器。
4. 结果判据：
   - dmesg 出现 `loading package_config, size: N`、`allow uid <uid> -> 0 (sctx u:r:magisk:s0) rc=0`、
     `package_config loaded: K entries, skipped: 0`（LKM init 的 `kp_su_load_config()` 自动加载）；
   - 「超级用户」页对应应用仍为开启，并显示 `UID <uid> → 0`、`u:r:magisk:s0`。
   - 机制：insmod 触发 LKM init → `kp_su_load_config()` 读 `package_config` 写入 kstorage allowlist；无需管理器重启后重放授权。

实测（2026-12-23）：重启前授权 DeepSeek（uid 10237），`/data/adb/ap/package_config` = `com.deepseek.chat,0,1,10237,0,u:r:magisk:s0`；
重启不清理后跑 `persist_chain.sh`：dmesg `loading package_config, size: 78` / `allow uid 10237 -> 0 … rc=0` /
`package_config loaded: 1 entries, skipped: 0`；管理器超级用户页 DeepSeek 仍为开启（UID 10237→0，magisk 域）。
`/data/adb/ap/{package_config,jailbreak,log,bin}`、`/data/adb/apd` 等均原样保留。

> **2026-12-24 20:37**：酷安 ashmem 崩溃根因已确认：GhostLock `br_kread_bid()` 改写 boot_id ctl_table.data 后未正确恢复原指针，K1 后 boot_id 读出垃圾，framework 无法构造 `/dev/ashmem<boot_id>` 而回退 `/dev/ashmem`，被 stock policy 拒。v5.82 保存/恢复原指针后 Coolapk 正常、最小 App CursorWindow PASS。详见 `work/results/ashmem_path/r01_RESULT.md`。
