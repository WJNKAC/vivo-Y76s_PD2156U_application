# RESULTS —— 人工重放（重启后全新重放）稳定性

日期：2026-12-22 15:34–15:56（Asia/Shanghai）
设备：vivo Y76s 3538956564001EV

每轮固定流程：**reboot → `01_clean_push/clean_push.sh` → `adb shell sh /data/local/tmp/replay/pack/run_chain.sh` → 30s 稳定性观察**。
成功判据：`CHAIN-RESULT=OK`（并含 `uid=0(root)` + `REPLAY-OK`）、daemon/shx 存活、30s 内不重启（uptime 连续增长）。
关键日志（每轮都有）：`FINM perm enforce now='0'`、`FINM preinstall fopnull r=0`、`FINM prod: mount /product/bin -> 0 errno=17`、`FINM install: daemon spawn pid=…`、`FINM ambient: capset ok raised=38`。

## 总表（最终脚本下连续 3 轮全过）

| 轮 | 首次结果 | 处理 | 重试结果 | slide | daemon / shx | 稳定性(uptime) |
|---|---|---|---|---|---|---|
| R1 | 失败：链停在 `FINM install: mounting...` 后设备重启（~uptime 30s 就起链） | clean_push 增加 settle：uptime≥60s | OK | 0x1a47a00000 | 9149 / 9179 | 95→125 |
| R2 | FAIL(verify)：daemon 9299 起但 shx 没等到（旧日志假命中） | 见下"修复 2" | OK | 0xb6b600000 | 9144 / 9178 | 99→129 |
| R3 | **一次 OK** | — | — | 0x185d400000 | 9131 / 9281 | 101→126 |
| R4 | FAIL(no-slide)：此 boot KASLR slide=0 | 见下"修复 3"；重启重试 | OK | 0x1300000000 | 9167 / 9199 | 100→121 |
| R5 | **一次 OK** | — | — | 0x92b400000 | 9234 / 9263 | 99→129 |
| R6 | 首次 TRIGGER 阶段失败（设备自重启） | 重试 | OK（含 su_ns 安装） | 0x1beb400000 | 9110 / 9185 | 97→122 |
| R7 | v5.53（KS_PERM 1 字节）——一次 OK | — | OK | 0x1d49a00000 | 9257 / 9286 | 100→160（UI 存活） |

⇒ 最终脚本（含全部修复）下：**R3、R4(重试)、R5 连续 3 轮一次通过**；
加入 su_ns 安装后 R6 首次遇间歇性 TRIGGER 失败（已知不稳定点），重试一次通过。

## R6：su_ns 安装（KS_PROD 的 /product/bin overlay 里已有 su/busybox，但没有 su_ns）
- run_chain 在 shx 就绪后追加：`cp pack/su_ns /product/bin/su_ns; chmod 755` 及 `cp pack/su_ns /data/local/tmp/su_ns`（/product/bin 挂载后是 0777 overlay，shell 可写）。
- 验证：`/product/bin/su_ns -c id` → `uid=0(root)`；`/data/local/tmp/su_ns` 同；ls 均为 `-rwxr-xr-x shell shell 784368`。
- 注意：`/data/local/tmp/su_ns` 上一轮的旧文件是 unlabeled，shell `rm` 删不掉（clean_push 已改用改名挪开整个 replay 目录）；新链会 `cp` 覆盖它。

每轮成功时从 adb shell（uid 2000, caps=0）经抽象 socket 得到 `uid=0(root)`；
daemon/busybox 与 shx 在 30s 后仍存活、uptime 正常增长（无重启）。

## 三次修复

### 修复 1：启动早期不稳定（R1）
R1 首次在重启后 ~30s 就起链，日志停在 `FINM install: mounting...`，随后设备掉电重启。
`clean_push.sh` 现在要求 **uptime ≥ 60s** 才清理/push/起链；之后未复现。

### 修复 2：旧文件删不掉 → 旧日志假命中（R2）
- 现象：`clean_push` 的 `rm -rf /data/local/tmp/replay` 报 `Permission denied`（root 拥有文件，shell 删不掉）与 `Directory not empty`；
  `run_chain` 的可变日志 `selc_replay.log` 仍是上一轮内容 → 等待循环**立刻**匹配到旧的 `daemon spawn` → 过早写 `rd.req`，20s 窗口在 shx 起来前就耗尽 → `connect: Connection refused`。
- 修复：
  1. `clean_push.sh`：`rm` 失败则把整个 `replay` **改名挪开**（`replay.old.$$`）再重新 mkdir/push；
  2. `run_chain.sh`：日志与 `KS_MNTDIR` 改为**每轮唯一名**（`selc_<HHMMSS>.log` / `mnt_<HHMMSS>`），不会匹配旧内容；
  3. shx 就绪判定改为**实际 connect 轮询**（`shx cli -c true`，≤60s），不再 grep 日志。

### 修复 3：KASLR slide=0 的 boot（R4）
- 现象：`pslide3` 连续输出 `best=0 hits=…`；采样 IP `0xffffff8008323d00` 落在编译符号 `futex_wake=0xffffff8008323cd4` 内 → **该 boot 的 slide 确实是 0**（不是扫描失败）。
- `ghostlock` 对 `sl==0` 会主动 `KASLR-UNRESOLVED-ABORT`（保护，避免用未解析地址触发链），所以此 boot 无法继续。
- 修复：`run_chain.sh` 识别 `best=0` 并输出 `CHAIN-RESULT=RETRY(slide-zero)`（exit 2）；测试循环里重启重试即可（KASLR 重新随机）。
- 注：要让 slide=0 的 boot 也能跑，需要 undo 那个 guard（例如新增 `KS_SLIDE_ZERO_OK`），本轮未改。

## 设备侧产物（本轮最后一轮 R5）
- `/data/local/tmp/replay/pack/`（7 文件：run_chain.sh + ghostlock_v5.52 + shx + busybox + su + rd_daemon2.sh + pslide3）
- 日志：`/data/local/tmp/replay/selc_155512.log`、`shx_155512.log`；`mnt_155512/rd.log`
- 运行态：ghostlock_v5.52、busybox(daemon 9234)、shx(9263) 存活

## 修复 4（v5.53）：KS_PERM 清零 4 字节导致 Android UI 崩溃
- 观测（R6 boot，16:30:43，链后 ~30s）：`system_server` → `FATAL EXCEPTION IN SYSTEM PROCESS`（BackgroundDexOptService.onStartJob → PackageManagerService 空引用）；随后 systemui/zygote 全灭，只剩 surfaceflinger；`service list` 只剩 1。
- 根因（dmesg）：`SELinux: security_sid_to_context_core: called before initial load_policy on unknown SID …`；`binder: transaction failed 29201/-22`(EINVAL)。原来 `KS_PERM` 一次写 4 字节 0（disabled/enforcing/checkreqprot/**initialized**）→ `initialized=0` → SELinux 变"未 load_policy" → SID→context/binder 校验 EINVAL → system_server 崩 → 整个显示界面崩。
- 修复：只写 `enforcing` 字节（`va+1`，1 字节），保留 `initialized=1`；加 `FINM perm state bytes=… (init byte3=…)"` 回读。
- R7 验证：`FINM perm write enforcing(byte+1)=0 via lin -> 1`；`state bytes=0x1010101000000 (init byte3=1)`；`getenforce=Permissive`；`attr/current=u:r:shell:s0`（不再 EINVAL）；`system_server/zygote64/SystemUI` 存活、`service list=246`，60s 后仍存活；`su_ns -c id` → uid=0。
- 附带发现：旧 boot 的 permissive(initialized=0) 期间新建/改名的文件会被标为 `u:object_r:unlabeled:s0`，之后 enforcing boot 里会持续有 avc 拒绝（如 gmscore）。

## 修复 5（v5.55）：ashmem 节点用错镜像地址 → Termux/vivo.epm 崩
- 背景：v5.54 REBUILD2 的 ashmem 节点用了 work 镜像地址 `0xffffff800a611740`（该处 minor=0/name=NULL），运行时 /proc/misc 显示 `0`、/dev/ashmem ENODEV → Termux 仍崩。
- 定位：**设备匹配镜像 = `backup/y76s_5.22.30_vmlinux.elf`**（exploit 的 configfs cfi_jt 地址只在它出现）；`ashmem_init@0xffffff8009e0fcd4` → `misc_register(0xffffff800a611700)`，struct：+0=255(dynamic)、+8→"ashmem"、+0x10→fops、list@+0x18 ⇒ **节点 `0xffffff800a611718`**（其余 9 节点在 backup 核对正确）。
- 修复：v5.55（md5 520390044120143caeb3418e498ee52f）ashmem 节点改 `0xffffff800a611718`；新增 `KS_REBUILD2_ASHR` 覆盖开关；pack 保留 ghostlock_v5.54 可回退。
- 验证（v5.55 链；3 轮全新 boot 重放）：
  - `/proc/misc`：`239 uhid` / **`107 ashmem`** / 其余 8 项；
  - `ashtest /dev/ashmem`：open、ioctl(SET_NAME/SET_SIZE)、mmap、写字节 = **RESULT=OK**；
  - **Termux 启动 FATAL=0**（此前 InflateException/DeviceConfig NPE）；`com.vivo.epm` 崩溃计数=0；system_server/SystemUI 存活；
  - 3 轮：17:42 daemon=8908 / 17:44 daemon=8968 / 17:46 daemon=8981，均 CHAIN-RESULT=OK + su_ns=ok。
- 备注：`ashtest` 已加入 pack；`/dev/ashmem8169735c-…` 别名节点每次 boot 出现与否不定（同 minor），非必需。
- 仍未定位的 ~29 个 misc 设备（alarm/ion/mali0…）候选地址待补（backup 镜像反汇编 misc_register 调用点法）。

## 修复 6（v5.56）：REBUILD2 节点 10→29（backup 镜像静态补齐）
- 方法：backup 镜像 `misc_register`（真实 + cfi_jt）调用点解码 struct + `.rela.dyn` 解析 name。
- 新增 19：alarm/smartpa/vivo_audio_ktv_dev/vivo_sensorhub/mdp_sync/handshake_accessory/misc-sd/usip/gz_kree/atf_log/atf_raw_buf/aed0/aed1/filedelete/mcupm/scp/sspm/gbe/cpu_loading；`cpu_loading` 由 `init_uload_ind` 的 name 串确认。
- 验证（2 轮全新 boot）：`FINM REBUILD2 nodes=29 ok=29`；`/proc/misc`=**29 项**（minor/name 正确，含 `107 ashmem`）；ashtest OK；Termux FATAL=0；vivo.epm=0；system_server/systemui 存活；service list=246；重放 daemon=8996 / 8964。
- 回滚：pack 保留 v5.54/v5.55；`KS_REBUILD2_BASE=1` 可只用旧 10 节点。
- 仍未定位（动态 struct）：ion、pm_qos 组（cpu_dma_latency/network_latency/network_throughput/memory_bandwidth）、log_common/log_drop、mmprofile；另 mali0/mmp/nq-nci/usb_accessory/wlan 未找到注册调用点。

## 修复 7（v5.57–v5.59）：ion（Termux/Settings）
- 原因：`UNLINKF` 摘掉的 head.prev 实为 ion 节点 → ion 一直缺；Termux 触发 `ion open ENODEV` → NDK MediaCodec_ SIGSEGV；设置 RenderThread SIGABRT（+mali 缺）。
- 方案：`KS_ADD_ION` → bridge 读全局 `0xffffff800b258428+slide`（ion_device 指针）→ 校验 minor=127/name/fops → 节点 p+0x18 加入 REBUILD2（注意 `-g_sel_slide` 防双 slide）。
- 结果（v5.59，fresh boot）：`REBUILD2 nodes=30 ok=30`；`/proc/misc` 30 项含 `127 ion`；Termux FATAL=0、无 ion ENODEV；Settings 已 top-most（am start 提示已在前台）、无 FATAL。
- 待办：mali0（仍未列出）与其它动态/模块 misc 设备。
