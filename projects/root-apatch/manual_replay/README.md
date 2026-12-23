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
- `../work/build/kernelpatch.ko` 已按 work/README 构建（4.14 + `CONFIG_KP_414_COMPAT=y`，含 Y76s 两个补丁，见下）；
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
├── README.md / RESULTS_late_load.md
└── pack/
    ├── pslide3 ghostlock_v5.73 rd_daemon2.sh shx su_ns su busybox   # 根链 payload
    ├── run_chain.sh        # 设备链：root 链（ghostlock）→ late_prepare → 自动校验
    ├── late_prepare.sh     # root 阶段：clean /data/adb、装 APD、官方 late-load、su 路径
    └── sctool              # supercall helper 二进制（源码 ../src/late_load/sctool.c）
```
运行期设备侧 `pack/late/`（clean_push 生成）：`apd`、`busybox`、`kernelpatch.ko`、`apatchprobe.zip`、`sctool`。
测试模块 zip 由 `../src/late_load/module/` 现场打包为 `apatchprobe.zip`；**不提交 APD/busybox/ko/zip**。

## 链上步骤（run_chain.sh）
1. 根链：`pslide3` 取 slide → `ghostlock_v5.73` 起 root daemon → 经 `rd.req` 起 `shx srv` → `shx cli` / `su_ns` 验 root。
2. `late_prepare.sh`（经 `/product/bin/su_ns -c`，root）：
   - 断言 `/sys/module/kernelpatch` 不存在（否则需新 boot；run.sh 会重启重试）；
   - **移除链自挂的 `/product/bin/su`**（保留 `su_ns` root 桥）；清理旧 APD 进程与 `/data/adb/{ap,apd,modules,modules_update}` 并断言干净；
   - **只**安装官方 `/data/adb/apd`（APK `libapd.so`），不预建 `su_path`/`package_config`/`jailbreak`/`modules`；
   - 官方 `apd late-load --module .../kernelpatch.ko --package-name me.bmax.apatch`（daemonize → 轮询 `/sys/module/kernelpatch`、`getenforce`→Enforcing）；
   - su 路径：若 manager 未设，则用官方 supercall `SUPERCALL_SU_RESET_PATH(0x1111)` 设为 `/system/bin/su`
     （与 manager `nativeResetSuPath` 相同；不写 /data/adb 文件、不挂载 su）。
3. 管理器启动时序（**超级用户/授权页面加载失败修复**）：
   - `apd late-load` 官方行为会在末尾重启管理器，但此时链还没把 LKM su 路径设为 `/system/bin/su`（默认 `/system/bin/kp`）。
     管理器首实例的 libsu root service / shell 会在 `su` 未就绪时启动失败，之后打开「超级用户」页报
     `SuperUserVM: fetchAppList failed: Unable to connect to the root service`；手动重启 app 后才恢复。
   - 链的做法：`late_prepare.sh` 在 LKM 刚出现时就用官方 supercall 把 su 路径设成 `/system/bin/su`；
     同时给 `apd late-load` 传**占位 `--package-name`**（不让它在 su 路径就绪前启动管理器），
     等 busybox、模块阶段全部完成后，`run_chain.sh` 末尾再由链 `am force-stop/am start` 启动**一次**管理器。
     此后首次打开「超级用户」页即可加载（列表可见 Shell UID 2000→0、`u:r:magisk:s0`）。
   - `/data/adb/ap/jailbreak` 仍由官方 `apd late-load` 创建并校验；主页显示「越狱模式」即来自该文件。
4. `run_chain.sh` 检查（uid2000 shell；特权经 `su`）：
   - `command -v su` → `/system/bin/su`（LKM `getname_flags` 探针把缺失的 su 呈现为 sh）；
   - `su -c 'id; cat /proc/self/attr/current'` → `uid=0(root)`、`u:r:magisk:s0`；dmesg `KernelPatch LKM ready`；
   - `su -c sctool` → HELLO `0x11581158`；`su -c 'test -f /data/adb/ap/jailbreak'`、Enforcing、`apd --version`；
   - 从 APK 取官方 busybox 装到 `/data/adb/ap/bin/busybox`（+ `apd/magiskpolicy/resetprop` 链接；仅 late-load 之后）；
   - `apd module install` 测试模块 → `apd module list` 含 `apatchprobe`；
     `apd post-fs-data` → `apd services` → `apd boot-completed`（不跑 `soft-reboot`）；
   - `/data/local/tmp/replay/lateprobe.log` 四阶段标记（`late=1 mod=apatchprobe uid=0 ctx=u:r:magisk:s0`）；
   - `/proc/*/cmdline` 出现 `uid-listener`；`/data/adb/ap/log` 存在。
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
- 不删除/覆盖厂商文件；`/system/bin/su` 与 `/system/bin/kp` 都是 LKM 探针/路径映射的虚拟呈现（`su_path` 决定）。
- ghostlock 偶发内核重启（exploit 侧）；`run.sh` 重启重试覆盖。
