# root-apatch/manual_replay —— APD 官方 late-load 自动重放

从空 `/data/adb` 出发，用 **官方 APD**（从设备已安装的 APatch 管理器 APK 提取）执行
`apd late-load --module kernelpatch.ko`，自动验证 **LKM 载入 → su → APatch 模块 → APD 启动**。
重放目录只属于 root-apatch；链上需要的源码在 `../src/`（模块脚本 `src/late_load/module/`、`src/late_load/sctool.c`、
以及 LKM `src/kernelpatch/`）。

## 用法（一次自动重放，失败重启重试）
```sh
cd projects/root-apatch/manual_replay
SERIAL=3538956564001EV ATTEMPTS=3 sh run.sh
```
`run.sh` 每轮：`adb reboot` → 等 boot → `clean_push.sh` → 设备内 `run_chain.sh`（`< /dev/null`）→ 解析结果。
`clean_push.sh` 前置需要：
- 设备已安装 APatch 管理器 `me.bmax.apatch`（APD/busybox 从它的 APK 现场提取，不入库）；
- `../work/build/kernelpatch.ko` 已按 work/README 构建（4.14 + `CONFIG_KP_414_COMPAT=y`，含 Y76s 补丁，见下）；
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
├── run.sh                  # 主机：重启 → clean_push → 链 → 解析/重试
├── clean_push.sh           # 主机：清理 + push pack + 现场取 APD/busybox/ko/测试模块/sctool
├── stats.sh                # 主机：N 次新 boot 单次尝试统计成功率；失败时抓 pstore/AEE/last_kmsg/selc 等
├── ab.sh                   # 主机：A/B 驱动（OVERRIDE variant + MISC_CHECK），汇总 O1/O2/O3
├── ab/*.env                # ghostlock env 变体（v0 baseline、v2_mlsave0、v5_... 等）
├── AB_RESULTS.md           # A/B 结果、根因定位与剩余问题
├── O1_RESULTS.md           # O1：T 生命周期/CFI 精确目标取证（v5.74/v5.78）
├── O2_RESULTS.md           # O2：快速恢复 misc head（v5.75）
├── O3_RESULTS.md           # O3：稳定 fops T（v5.79）
├── O4_RESULTS.md           # O4：open 前窗口/harness 闸门与 v5.80 组合验收
├── README.md / RESULTS_late_load.md / RESULTS_stats.md / RESULTS_diag.md / BASELINE.md
├── results/stats-20261223/ # 首批 16 次统计的逐次 host 日志 + 失败诊断
├── results/stats-diag1|2/  # 增强诊断重跑（各 6 次）的失败全量现场（parse/failure/pstore/AEE 元数据/…）
└── pack/
    ├── pslide3 ghostlock_v5.73 rd_daemon2.sh shx su_ns   # 根链 payload（不再自建/挂载 su）
    ├── run_chain.sh        # 设备链：root 链 → apatch_start.sh → 自动校验 → 启动管理器
    ├── persist_chain.sh    # 不清理 /data/adb 的跨重启持久化测试（root 链 → apatch_start --keep → 校验）
    ├── apatch_start.sh     # 提权后 APatch 侧**单入口**：clean/--keep、APD、官方 late-load、su 路径、busybox
    ├── ghost_env.base.sh   # ghostlock_v5.73 基线 env（静态 flag）
    ├── ghost_env.final.sh  # 最终候选 env：mlsave0 + KS_FASTHEAD + KS_STABLE_T + KS_FASTOPEN（ghostlock_v5.80）
    ├── ghostlock_v5.74..v5.80  # O1 诊断 / O2 fasthead / O3 stable-T / O4 fastopen / 备选 TREPAIR 二进制
    ├── misc_check.sh       # O1：misc 41 项/ sysfs / golden 校验 + open 探针 + soak
    └── sctool              # supercall helper 二进制（源码 ../src/late_load/sctool.c）
```
运行期设备侧 `pack/late/`（clean_push 生成）：`apd`、`busybox`、`kernelpatch.ko`、`apatchprobe.zip`、`sctool`。
测试模块 zip 由 `../src/late_load/module/` 现场打包为 `apatchprobe.zip`；**不提交 APD/busybox/ko/zip**。

> 自挂 su 已取消：pack 里不再有 `su`/`busybox`，ghostlock 也不再带 `KS_PROD`，不创建 `/product/bin` 覆盖层；
> root 命令桥只用 `/data/local/tmp/su_ns`（shx 客户端）。`su` 完全由 APatch（LKM sucompat + `/data/adb/apd`）提供，
> APD 的 busybox 来自管理器 APK（装到 `/data/adb/ap/bin/busybox`）。

## 链上步骤
1. **root 链**：`pslide3` 取 slide → `ghostlock_v5.73` 起 root daemon → 经 `rd.req` 起 `shx srv` → `shx cli` /
   `/data/local/tmp/su_ns` 验 root。不挂载/复制任何自建 su。
2. **APatch 单入口 `apatch_start.sh`**（经 `/data/local/tmp/su_ns -c`，root；默认 clean，`--keep` 不删 `/data/adb`）：
   - 断言 `/sys/module/kernelpatch` 不存在（否则需新 boot；`run.sh` 会重启重试）；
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

## 依赖的 LKM 4.14 补丁（在 `../src/kernelpatch`）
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
- ghostlock 偶发内核重启（exploit 侧）；`run.sh` 重启重试覆盖。

## 成功率统计（多次运行）

```
SERIAL=3538956564001EV TRIES=6 TAG=diag3 sh stats.sh
sh stats.sh --selftest        # 只验证失败采集/解析路径（不跑链）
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
  1 次 APatch 阶段 no-result（AEE `misc_open`，后归因 ghostlock 残留 misc 损坏）。详见 [RESULTS_stats.md](RESULTS_stats.md) 与 `results/stats-20261223/`。
- 增强诊断重跑 12 次（diag1/diag2）：整链 8/12，4 次 ROOT-FAIL 全部抓齐现场；无 APatch 阶段失败。累计 28 次：整链 20/28、
  根链成功 21/28、根链成功下 APatch 侧 20/21、明确 `FAIL(late-*)` 0；所有失败均有内核异常证据（ghostlock CFI 失败或
  任意进程 `misc_open` 崩溃）。详见 [RESULTS_diag.md](RESULTS_diag.md) 与 `results/stats-diag{1,2}/`。

## A/B：ghostlock flag 与 O1/O2/O3

- `pack/ghost_env.base.sh` 保存基线 env；`run_chain.sh` 在 base 后 source 可选
  `/data/local/tmp/replay/ghost_env.override`（`KEY=VAL` 或 `unset KEY`）。无 override 时与基线等价。
- `clean_push.sh` 支持 `ENV_FILE=<env>`（push 为 override）；`pack/ghost_env.final.sh` 为最终候选（ghostlock v5.80）：
  `unset KS_MLSAVE KS_MLRESTORE_EARLY KS_SNAP KS_FDS; GHOST_BIN=ghostlock_v5.80; KS_FASTHEAD=1; KS_STABLE_T=1;
  KS_FASTOPEN=1; KS_NO_PREOPEN_SNAP=1`（O2 快速恢复 head + O3 稳定 fops T + O4 缩短 open 前窗口；详见 O2/O3/O4_RESULTS.md）。
- `pack/misc_check.sh` 校验 `/proc/misc` 41 项与 `/sys/class/misc`/golden 一致、开 `/dev/{ashmem,ion,uhid,alarm}`、
  可选 soak；`stats.sh` 的 `OVERRIDE=`/`MISC_CHECK=1`/`SOAK=` 会在 root 后（M1）与 late 后（M2/soak）跑校验。
- 用法：
  ```
  # 单个 variant，3 次全新 boot，soak 60s
  SERIAL=... TRIES=3 SOAK=60 sh ab.sh v2_mlsave0
  # 普通 run 使用候选 env
  ENV_FILE=pack/ghost_env.final.sh sh run.sh
  ```
- 结果/结论见 [AB_RESULTS.md](AB_RESULTS.md)、[O1_RESULTS.md](O1_RESULTS.md)、[O2_RESULTS.md](O2_RESULTS.md)、
  [O3_RESULTS.md](O3_RESULTS.md)：`v2_mlsave0` 18 次 17 OK（1 次 forge-window misc_open、0 CFI）；
  O1 将 CFI 精确目标定位为伪造 `T.read`=`configfs_read_file.cfi_jt` 运行地址高 32 位被清零；
  O2 仅 fasthead 11/12（1 次 open 前 misc_open）；O2+O3 v5.79 18/18；O2+O3+O4 v5.80 **21/21**
  （0 CFI/0 misc，含 3 次 soak60/复现；O4_RESULTS）。

## 跨重启授权持久化验证（不删除 `/data/adb`）

标准 `run.sh` 每次都会清理 `/data/adb`（测试 clean 环境）；验证「授权跨重启保存」要用 `--keep`：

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
