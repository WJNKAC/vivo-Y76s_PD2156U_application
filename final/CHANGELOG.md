# ghostlock 版本记录（v1.x）

版本规则：**小修改 → 次版本 +0.1（v1.3 → v1.4）；大修改（结构/流程级）→ 主版本 +1（v1.x → v2.0）**。

| 版本 | 构建 | 改动 | 类型 |
|---|---|---|---|
| v1.0 | ghostlock63 | 对齐参考：Y7s 握手骨架（`requeue_complete` / `waiter_wait_ok` / trigger 的 `FUTEX_WAKE` / victim 在 `requeue_complete` 上 `sched_yield` 自旋） | **大改** |
| v1.1 | ghostlock64 | 对齐参考：geo gate（进入危险窗口前校验 W/uhid/sel 合法性，不合法 abort） | 小改 |
| v1.2 | ghostlock65 | 对齐参考：`owner_armed`（owner 在 waiter_ready 后置 1；trigger 等 `waiter_waiting && owner_armed`） | 小改 |
| v1.3 | ghostlock66 | `g1` 读取 4 次重试 | 小改 |
| v1.4 | ghostlock67 | `br_kread_bid` 三条失败路径细分打印（诊断） | 小改 |
| v1.5 | ghostlock68 | `g1` 改走 `br_kread`（**改错**，v1.7 撤销；原因：假 fops 无 llseek → ESPIPE） | 小改 |
| v1.6 | ghostlock69 | `br_kread` 失败细分打印（诊断） | 小改 |
| v1.7 | ghostlock70 | `br_kwrite` 失败细分打印 + `g1` 改回 `br_bid_k`（boot_id 妙用） | 小改 |
| v1.8 | ghostlock71 | `PERM-REOPEN`（perm 时重开 /dev/uhid，避开 EARLY-BR 的 fd）——**改错**，v1.10 撤销 | 小改 |
| v1.9 | ghostlock72 | `T.llseek` 可配（`KS_LLSEEK_NZ`，测 FMODE_STREAM；假说被否） | 小改 |
| v1.10 | ghostlock73 | 撤销「早 perm 调用」+ `PERM-REOPEN`（perm 回到 `KS_MISC1` 原位置、用 BRIDGE0 的 fd = `sel402` 构造） | 小改 |
| v1.11 | ghostlock74 | 对齐 Y7s `ROUTE_WAIT_SECONDS=2`（waiter 的 `WAIT_REQUEUE_PI` 超时 5s→2s；`KS_WAITSEC` 可覆盖） | 小改 |
| v1.12 | ghostlock75 | 撤销 v1.11：waiter 超时改回 5s（2s 会先超时导致 `requeue_complete=0` → PARKED）；`KS_WAITSEC` 保留可覆盖 | 小改 |
| v1.13 | ghostlock76 | 对齐 Y7s：waiter gate 加 `waiter_wait_ok != 1` 判据（rq/wait_ok/chain_done 三项齐全才放行） | 小改 |
| v1.14 | ghostlock77 | 对齐 Y7s：加 `g_ksp_ok` 栈 probe 握手（perf 栈基址拿到后置 1，打印 `KSP ok=1`） | 小改 |
| v1.15 | ghostlock78 | 对齐 Y7s：加 `g_stamp_done` 握手（br_stamp 成功=1、失败=2） | 小改 |
| v1.16 | ghostlock79 | 对齐 Y7s：main 侧 `g_stamp_done != 1` → 立即 abort（`EARLY-BR` 的 stamp 失败就 return 3，不进危险窗口） | 小改 |
| v1.17 | ghostlock_v1.17 | 对齐 Y7s 时序：`KS_EARLYBR` 下 `REQUEUE done` / `ARMING-OK` 两次 printf 延后（少两次 write syscall，缩短 erase→first-stamp 窗口） | 小改 |
| v1.18 | ghostlock_v1.18 | 加时间戳：EDEADLK 命中 `t=`、`EARLY-BR` 的 `gap=…us`（量化 erase→first-stamp 窗口） | 小改 |
| v1.19 | ghostlock_v1.19 | `br_stamp` 轮询 1ms→50µs（g_cs_cmd/g_br_paused），压缩 erase→first-stamp 窗口（v1.18 实测 4395µs） | 小改 |
| v1.20 | ghostlock_v1.20 | CS 线程计时：g_cs_cmd 5→6 的 `CS rebuild=…us`（定位 4–9ms 窗口花在哪） | 小改 |
| v1.21 | ghostlock_v1.21 | 拆 gap：`OPEN …us`（open 耗时）+ `STAMP t: cmd=…us paused=…us`（br_stamp 两段等待） | 小改 |
| v1.22 | ghostlock_v1.22 | ① 关键路径打印改为 `KS_TTIME` 门控（默认不打）；② `br_stamp` 等待 usleep(50)→`sched_yield()` 忙等（v1.21 实测等待占 ~2ms） | 小改 |
| v1.23 | ghostlock_v1.23 | 分段计时改存内存（open/cmd/paused），在 `EARLY-BR` 的 gap 行一次性打印（v1.22 实测关键路径 printf 会从 2.6ms 放大到 32.8ms） | 小改 |
| v1.24 | ghostlock_v1.24 | `br_stamp` 两段等待 `sched_yield()`→ 纯自旋（指令 yield，去掉系统调用）；v1.23 实测 cmd=5us/paused=2us | 小改 |
| v1.25 | ghostlock_v1.25 | 撤销 v1.24：等待回 `sched_yield()`（纯自旋时 CS 线程被饿死 → cmd=2977µs，v1.23 是 5µs） | 小改 |
| v2.0 | (进行中) | **大改：合并两窗** —— 让 stamp 由 waiter（窗口线程）自己执行（Y7s victim 形状）；桥镜像从 CS 线程栈（g_cs_win）迁到 waiter 栈（g_W 同窗）；用户已批准 | 大改（升主版本） |
| v2.1 | ghostlock_v2.1 | v2.0 第一步：waiter 处加 `KS_WSTAMP` 探路（waiter 自己 setsockopt 桥镜像，测拷贝落点；`C=g_W`） | 小改（v2.0 线内） |
| v2.2 | ghostlock_v2.2 | waiter WSTAMP 的 C 可配（`KS_WCOFF` 相对 g_W 的偏移：试 0 / 0x90 / 0xE0 三个候选落点） | 小改（v2.0 线内） |
| v2.3 | ghostlock_v2.3 | main 在 EARLY-BR 后读回候选 C 的 minor/fops（`CVERIFY`）验证 waiter 拷贝落点 | 小改（v2.0 线内） |
| v2.4 | ghostlock_v2.4 | waiter 自采 perf：`KS_WPROBE` → `perf_setup(self)` + setsockopt + `perf_sp_iprange(do_ipv6)` → `WPROBE doipv6_sp / win=SP+0x30`（不依赖桥的落点测量） | 小改（v2.0 线内） |
| v2.5 | ghostlock_v2.5 | `WPROBE perf_setup=… errno=…` 打印（诊断 doipv6_sp=0：perf_setup 是否失败） | 小改（v2.0 线内） |
| v2.6 | ghostlock_v2.6 | waiter WPROBE 时循环 200 次 setsockopt（让 perf 采到 do_ipv6 样本；v2.5 单次采样为 0） | 小改（v2.0 线内） |
| v2.7 | ghostlock_v2.7 | waiter 承担 br_stamp（KS_WSTAMP 下 waiter 循环处理 g_cs_cmd=5 → 以 C=g_W-0xF0 构建镜像+setsockopt → g_cs_cmd=6；g_br_paused 暂停位）→ 同窗 stamp | 小改（v2.0 线内） |
| v2.8 | ghostlock_v2.8 | KS_WSTAMP 时 CS 线程只在 g_cs_cmd==3（cred）工作，其余 sleep（避免与 waiter 抢 g_cs_cmd=5） | 小改（v2.0 线内） |
| v2.9 | ghostlock_v2.9 | 修 v2.8 回归：CS 只在 `g_cs_cmd==5` 时休眠（1/2/3 仍处理）；v2.8 误跳过 cmd1/2 → main 等 4s → waiter 5s 超时 → PARKED | 小改（v2.0 线内） |
| v2.10 | ghostlock_v2.10 | waiter 的 stamp 并入 pselect_forge：轮询式 pselect（5ms 超时）+ `waiter_stamp_once()` 响应 g_cs_cmd=5（C=g_W-0xF0）→ armed 与 stamp 共存 | 小改（v2.0 线内） |
| v2.11 | ghostlock_v2.11 | pselect 轮询的 break 条件改为只看 `FD_ISSET(NFDS-1, …)`（pipe 就绪），避免 `pr>0` 早退导致 stamp 未响应 | 小改（v2.0 线内） |
| v2.12 | ghostlock_v2.12 | 加计数诊断：`BR-ERR` 时打印 pselect_entered/calls/ret/errno/stamp_calls（判断 waiter 是否进 pselect、是否早退） | 小改（v2.0 线内） |
| v2.13 | ghostlock_v2.13 | `br_stamp` 等待改时间基（6s，覆盖 waiter 的 `WAIT_REQUEUE_PI` 5s 超时返回）；FUTEX_WAKE 对 PI futex EINVAL 无效 | 小改（v2.0 线内） |
| v2.14 | ghostlock_v2.14 | waiter 的 pselect 轮询里置 `g_br_paused=1`（空闲时）→ 解决 v2.13 的 `BR-ERR pause timeout`（waiter 没置 pause 位） | 小改（v2.0 线内） |
| v2.15 | ghostlock_v2.15 | `build_bridge_image` 对齐 Y7s greqs 布局：F@+0x30、T@+0x50、B@+0x80（读模式 B@+0x30）、F.fops=C+0x50；预留 img+0 给 fake_lock（消除与 geometry 的 0xF0 重叠） | 小改（v2.0 线内） |
| v2.16 | ghostlock_v2.16 | `build_bridge_image` 的 memset 只清 0..0xC0（保留 img+0xC0..0x108 = geometry 区）→ 避免 setsockopt 镜像把 geometry 清零（v2.15 实测 rb_erase_cached 仍在） | 小改（v2.0 线内） |
| v2.17 | ghostlock_v2.17 | `build_bridge_image` 写 geometry 到用户 buf 的 img+0xF0..（wait_lock=0 / rb_root=0 / rb_leftmost=g_W）→ 随 setsockopt 进内核栈（v2.16 失败原因：用户 buf 的 geometry 区为 0，setsockopt 把内核 geometry 覆盖） | 小改（v2.0 线内） |
| v2.18 | ghostlock_v2.18 | **geometry 三字改正为 rb_node**：img+0xF0=parent_color(A−8)、img+0xF8=rb_right=R(自引用 C+0x48)、img+0x100=rb_left=0；加断言 delta(0xF0)+0x18<=264（用户判读 264=0xF0+0x18） | 小改（v2.0 线内） |
| v2.19 | ghostlock_v2.19 | 修 v2.15 遗留：MISC1 的 R 从 `g_cs_win+0x18` 改 `+0x48`（F 已平移到 +0x30 → list 在 +0x48） | 小改（v2.0 线内） |
| v2.20 | ghostlock_v2.20 | KS_WSTAMP 下 MISC1 的 R 改指 waiter 窗 F.list = `(g_W-0xF0)+0x48`（CS 窗在 KS_WSTAMP 下不 stamp，R 应指 waiter 窗） | 小改（v2.0 线内） |
| v2.21 | ghostlock_v2.21 | **pause = 零 syscall 自旋**：waiter 的 pselect 轮询改为纯 `yield` 自旋 + `g_br_done` 用户标志（去掉 pselect6 的内核入口，防栈窗复用覆盖 geometry） | 小改（v2.0 线内） |
| v2.22 | ghostlock_v2.22 | 加 `KS_NOGEOM` 对照开关：跳过 image 的 geometry 三字（保持 0）→ 对照看是否回到 `rb_erase_cached`（判 geometry 是否参与当前 -EFAULT/waiter.lock=2） | 小改（v2.0 线内） |
| v2.23 | ghostlock_v2.23 | 对齐 Y7s：f_wait/f_target/f_chain 由 mmap(MAP_SHARED) 改为 static 存储（BSS，私有匿名页）→ 试是否消除 -EFAULT | 小改（v2.0 线内） |
| v2.24 | ghostlock_v2.24 | **对齐 Y7s 的 OP_PRIV**：所有 futex op 加 `FUTEX_PRIVATE_FLAG(128)`（此前漏 private → 走 shared key 路径，key 由 page/inode 决定而非 mm/addr）；可能是 -EFAULT 来源 | 小改（v2.0 线内） |
| v2.25 | ghostlock_v2.25 | 加 `KS_SCHED_SELF`：照 Y7s 在 victim 的 `LOCK_PI(chain)` 之前对 self 设 SCHED_BATCH nice=0（Y7s 的 sched_setattr 位置/参数） | 小改（v2.0 线内） |
| v2.26 | ghostlock_v2.26 | **修 KS_WCOFF 默认值**：`C = g_W - (KS_WCOFF or 0xF0)`（此前默认 0 → C=g_W 错位 0xF0 → stamp 落错位置 → BR-ERR stamp timeout）；v2.6 实测落点 g_W-0xF0 | 小改（v2.0 线内） |
| v2.27 | ghostlock_v2.27 | 加 `KS_DUMP`：触发前用 `br_bid_k` dump C+0x30/img+0xF0/0xF8/lock+0x10/0x18/W+0x30/0x38/0x40（waiter/lock 字段）；并修 CVERIFY 的 KS_WCOFF 默认 0→0xF0 | 小改（v2.0 线内） |
| v2.28 | ghostlock_v2.28 | 加 `KS_SCHED_NORMAL`：照 Y7s 用 `sched_setattr(victim, NORMAL n0)`（policy=0, nice=0）触发 walk consume（此前用 SCHED_BATCH ±5） | 小改（v2.0 线内） |
| v2.29 | ghostlock_v2.29 | 加 `KS_ION`：桥节点改 /dev/ion（F.minor 127），验证 pread 非 ESPIPE（/dev/uhid 无 FMODE_PREAD；ion pread=EINVAL ✓） | 小改（v2.0 线内） |
| v2.30 | ghostlock_v2.30 | **修真 BUG**：T.read/T.write 的 configfs cfi_jt 地址全错（0x9583be0/0x9583e00/0x9580cc8 → 0x957bb64/0x957bd88/0x9578c5c）；此前 4 个地址落在随机 cfi_jt → EINVAL | 小改（v2.0 线内） |
| v2.31 | ghostlock_v2.31 | 加 `KS_SCHED_NORMAL2`：在 NORMAL n0 之前先设 victim `SCHED_BATCH`（stamp 之后才设）—— 模拟 Y7s 的“victim 先 SCHED_BATCH→NORMAL n0 walk” | 小改（v2.0 线内） |
| v2.32 | ghostlock_v2.32 | **对齐 Y7s 的 G4 几何**：img 基址 C 从 g_W-0xF0 改为 g_W-0x90（=Y7s 的 W=0x3C50），waiter@img+0x90=g_W（0x3CE0）✓；KS_WCOFF 默认 0xF0→0x90 | 小改（v2.0 线内） |
| v2.33 | ghostlock_v2.33 | 加 `KS_W13`/`KS_W14` 调试开关：分别覆盖 w13（waiter.lock）/w14（prio）的值；用于确认 oops 的 x24=2 是否来自我们的写入 | 小改（v2.0 线内） |
| v2.34 | ghostlock_v2.34 | 加 `KS_PSELPROBE`：用 perf_sp_iprange 采样 core_sys_select 的 SP，验证 bits=SP+0x50 是否等于 g_W-0x30（0x3CB0） | 小改（v2.0 线内） |
| v2.35 | ghostlock_v2.35 | `KS_PSELPROBE2`：perf_sp_iprange 支持 lo=hi=0（不过滤 IP），采全部样本的 SP（看是否接近 g_W） | 小改（v2.0 线内） |
| v2.36 | ghostlock_v2.36 | 加 `KS_PSELWB`：pselect 返回后读 ex 的 w13 字节（验证位是否被设上/被写回） | 小改（v2.0 线内） |
| v2.37 | ghostlock_v2.37 | `KS_PSELWB` 改带超时：gl_do_pselect_t(100ms)×3 → 每次打印 ex 的 w13 字节 → 再正常 park | 小改（v2.0 线内） |
| v2.38 | ghostlock_v2.38 | 加 `KS_PSELWB3`：在 pselect 之前打印 ex 的 w13 字节（验证 put_gword 是否设上输入位） | 小改（v2.0 线内） |
| v2.39 | ghostlock_v2.39 | STAGE0 的 print 里加 KS_W13/KS_W14 的 getenv 原值（确认 env 传参是否到位） | 小改（v2.0 线内） |
| v2.40 | ghostlock_v2.40 | put_gword 里加 `KS_PGWDEBUG` 打印（w==13 时打 value/set/bit） | 小改（v2.0 线内） |
| v2.41 | ghostlock_v2.41 | **`build_bridge_image` 补 waiter 段（Y7s greqs 的 waiter residue）**：img+0x90 parent_color(A-8)、0x98 R、0xA0 0、0xA8..0xB8 pi_tree、0xC0 task=0、0xC8 lock=C、0xD0 prio=130；`KS_NOWAITER` 可关 | 小改（v2.0 线内） |
| v2.42 | ghostlock_v2.42 | 加 `KS_COFF`（C=g_W-0x90 或指定，试 0xE0→C=0x3C00 per WPROBE）：`gw_c()` 统一 C 计算 | 小改（v2.0 线内） |
| v2.43 | ghostlock_v2.43 | WSTAMP 的 C 也改用 `gw_c()`（原先用 KS_WCOFF，故 KS_COFF 在 WSTAMP 不生效） | 小改（v2.0 线内） |
| v2.44 | ghostlock_v2.44 | 加 `deep_setsockopt`（0x58 栈 pad 使调用链深 ~0x50）+ `KS_DEEPSOCK`；WSTAMP 的 setsockopt 可走它（验证“落点=W”的栈深） | 小改（v2.0 线内） |
| v2.45 | ghostlock_v2.45 | 加 `KS_WPROBE2`：测 IPV6_JOIN_GROUP（20B）的 copy_from_user SP（看是否 0x3C20） | 小改（v2.0 线内） |
| v2.46 | ghostlock_v2.46 | `KS_WPROBE2` 改测 IPV6_MTU（4B，能成功）的 copy_from_user SP | 小改（v2.0 线内） |
| v2.47 | ghostlock_v2.47 | `KS_WPROBE2` 改测 sendmsg(msg_name) 的 copy_from_user SP（看是否 0x3C20） | 小改（v2.0 线内） |
| v2.48 | ghostlock_v2.48 | `KS_WPROBE2` 改测 connect(sockaddr) 的 copy_from_user SP（打印 errno） | 小改（v2.0 线内） |
| v2.49 | ghostlock_v2.49 | `KS_WPROBE2` 的 connect 重复 200 次（让 perf 采到样本） | 小改（v2.0 线内） |
| v2.50 | ghostlock_v2.50 | `KS_WPROBE2` 加 `perf_sp_iprange(0,0)`（不限 IP）→ 看 connect 路径的全部内核 SP | 小改（v2.0 线内） |
| v2.51 | ghostlock_v2.51 | **静态发现 IPv4 `do_ip_setsockopt` 的 264B 栈拷贝落点比 IPv6 高 0x70**（frame 0x30+0x190，dest sp+0x20）；加 `KS_IP4STAMP`（AF_INET+IPPROTO_IP）、`KS_WOFF`（waiter 段偏移，0x70）、fake rt_mutex 写回 img+0（wait_lock/rb_root/rb_leftmost=waiter/owner） | 小改（v2.0 线内） |
| v2.52 | ghostlock_v2.52 | 加 `KS_EMPTYNODE`：把 waiter 的 tree 节点设为 RB_EMPTY_NODE（parent_color=自身）→ 让 `rt_mutex_dequeue` 跳过 `rb_erase_cached`（验证 0x3D18 的 2 是否来自该 erase） | 小改（v2.0 线内） |
| v2.53 | ghostlock_v2.53 | 加 `KS_SKIPCMD5`：跳过 cmd5 的二次 stamp（waiter_stamp_once / s3 块），只保留 b2 的 WSTAMP（测试 victim 自身 syscall 是否会改写 0x3D18） | 小改（v2.0 线内） |
| v2.54 | ghostlock_v2.54 | 加 `KS_NOSLEEP`：victim 的 stamp 后等待循环不再 `usleep`（纯 `yield` 自旋），避免 victim 的 syscall 复用内核栈覆盖 waiter geometry | 小改（v2.0 线内） |
| v2.55 | ghostlock_v2.55 | 加 `KS_DELAYTRIG`（STAGE-HEAL 后、sched_setattr 前 sleep N ms）：判定 waiter->lock=2 是否随时间出现（时间相关=中断/栈复用） | 小改（v2.0 线内） |
| v2.56 | ghostlock_v2.56 | victim 的 `while(armed)` 等待循环里也调用 `waiter_stamp_once()` → heal 的 cmd5 在等待循环中也能被响应 | 小改（v2.0 线内） |
| v2.57 | ghostlock_v2.57 | 加 `KS_NOPRINT`：跳过 STAGE-HEAL 的 printf（把 heal→sched_setattr 间隙压到最小） | 小改（v2.0 线内） |
| v2.58 | ghostlock_v2.58 | 在 BRIDGE0 的 open 之前加 `open-pre` 打印（确认是否卡在 open / misc_list 遍历） | 小改（v2.0 线内） |
| v2.59 | ghostlock_v2.59 | 照 Y7s 加 `KS_YIELD`：victim 每次 stamp（setsockopt）前先 `sched_yield()`，清偿抢占债务 → 防 setsockopt 的 EL0 返回点触发 schedule() 帧覆盖窗口（Y7s 注释：schedule()/__schedule() 帧下潜 0x2A0+ 重写窗口） | 小改（v2.0 线内） |
| v2.60 | ghostlock_v2.60 | 加 `KS_FASTYIELD`：br_stamp 两个等待循环改用 `yield` 指令自旋（Y7s 的 main 是微秒级指令自旋，不是 sched_yield syscall） | 小改（v2.0 线内） |
| v3.0 | ghostlock_v3.0 | **大改**：镜像布局按绝对地址对齐 Y7s（C=0x3C70 窗口基 / waiter=C+0x70 / F=C+0x10 / R=C+0x28 / T=C+0x30 / fake_lock=C+0xC0 / B 字段 0x60/0x68/0x70）；修掉 v2.x 的 F=0x30 让 B 字段落进 waiter 段的错位；加 `KS_V3` + `KS_PRESTAMP`（open 前 stage-2 restage，清零 T.open/T.release） | **大改（v3.0）** |
| v3.1 | ghostlock_v3.1 | v3.0 布局下的 read 模式：桥读改走 Y7s 的文本读路径（`configfs_read_file`：B.count@F+0、B.page@F+0x10），修 CFI 失败 | 小改（v3.x 线内） |
| v3.2 | ghostlock_v3.2 | 加 `KS_NOHEAL1`：跳过 FINM heal1 的 br_kwrite（bin write，疑为 CFI 失败点），用于对照/绕开 | 小改（v3.x 线内） |
| v3.3 | ghostlock_v3.3 | 加 `KS_TEXTREAD`：perm 的 g1 读（3 处）改用 v3.1 文本读（br_kread→configfs_read_file），避开 br_bid_k 的 boot_id 写路径 | 小改（v3.x 线内） |
| v3.4 | ghostlock_v3.4 | fops 改用**真函数地址**（configfs_read_bin_file 0x851dbe0 / write_bin_file 0x851de14 / read_file 0x851d7ac），替换 .cfi_jt 桩地址（疑 CFI 失败原因） | 小改（v3.x 线内） |
| v3.5 | ghostlock_v3.5 | `g_stage2` 改 one-shot（prestamp 的 br_stamp 返回后清零），避免后续 heal1/br_kread 的 stamp 误用 stage-2 镜像 | 小改（v3.x 线内） |
| v3.6 | ghostlock_v3.6 | heal1 的 br_kwrite 前后加诊断打印（g_cs_cmd/stamp_calls/paused/hammer） | 小改（v3.x 线内） |
| v3.7 | ghostlock_v3.7 | 加 `KS_TEXTWRITE`：T.write 改用 configfs_write_file（文本写），尝试绕过 bin write 的 CFI | 小改（v3.x 线内） |
| v3.8 | ghostlock_v3.8 | 加 `KS_WDBG`：br_kwrite 在 br_stamp 成功后打印（区分 stamp 崩 vs pwrite 崩） | 小改（v3.x 线内） |
| v3.9 | ghostlock_v3.9 | fops 回退为 `.cfi_jt` 桩地址：__vfs_write/__vfs_read 的 CFI 是 jump table 范围检查（write 窗 [0x957880c,0x9579064]，read 窗 [0x957bb20,0x957bebc]），真函数地址在窗外必崩 | 小改（v3.x 线内） |
| v3.10 | ghostlock_v3.10 | stage-2 不再清 fake_lock（保留 rb_leftmost=waiter），只清 T 高位槽 0x90..0xB8 —— 修 chain+0x14c（rb_leftmost=0 崩） | 小改（v3.x 线内） |
| v3.11 | ghostlock_v3.11 | v3.0 分支支持 `KS_NOGEOM`（关掉 geometry 三个字）→ 对照 rb_erase 越界写 | 小改（v3.x 线内） |
| v3.12 | ghostlock_v3.12 | 加 `KS_NOPAUSED`：br_stamp 在 cmd6 后跳过等 g_br_paused 的第二次等待（把 STAGE-HEAL→sched_setattr 的间隙压到最小，稳定 trigger） | 小改（v3.x 线内） |
| v3.13 | ghostlock_v3.13 | 修 `KS_NOPAUSED`：跳过等待时同时置 `g_br_paused=1`（否则 pause 检查判 fail） | 小改（v3.x 线内） |
| v3.14 | ghostlock_v3.14 | 加 `KS_STAMPGETPID`：victim 的 stamp 后立刻 `getpid()`（浅 syscall），把 EL0 返回点后移，避免返回点被 CFS 抢占覆盖窗口 | 小改（v3.x 线内） |
| v3.15 | ghostlock_v3.15 | 加 `KS_VICTIMOP`：victim 侧 op（stamp 后立刻 pwrite，数据由 g_vop_* 全局传递；缩窗口） | 小改（v3.x 线内） |
| v3.16 | ghostlock_v3.16 | 修 KS_VICTIMOP 时序（g_vop_flag 在 br_stamp 之前设，victim 才看得到） | 小改（v3.x 线内） |
| v3.17 | ghostlock_v3.17 | 加 `KS_EARLYHEAL`：heal1（F.list.next 修复）提前到 open 后立刻（preload 前），压缩 Binder 线程撞坏列表的窗口 | 小改（v3.x 线内） |
| v3.18 | ghostlock_v3.18 | heal1 的写目标改为 v3.0 布局的 F.list.next = `gw_c()+0x28`（原来 `g_W-0x20` 是旧布局/错位）；含回读也用 ht | 小改（v3.x 线内） |
| v3.19 | ghostlock_v3.19 | 加 `KS_HEALHEAD`：heal1 写值 = `g_sel`（misc_list head）→ 环 = head↔F，其它 misc open 走完不崩 | 小改（v3.x 线内） |
| v3.20 | ghostlock_v3.20 | victimop 的 pwrite 返回存入 `g_vop_ret`（victim 侧不做 libc/printf，避免栈帧覆盖窗口），main 打印 | 小改（v3.x 线内） |
| v3.21 | ghostlock_v3.21 | 加 `KS_QUIET`：sched_setattr 之后不打印 open-pre，缩短 danger window | 小改（v3.x 线内） |
| v3.22 | ghostlock_v3.22 | 修：victimop 超时（done=0）时清 `g_vop_flag`，避免卡住后续 perm 的 br_stamp | 小改（v3.x 线内） |
| v3.23 | ghostlock_v3.23 | 加 `KS_NOVOP_EARLY`：earlyheal 期间临时禁用 victimop（避免 victim 卡在 pwrite 导致后续 stamp 超时） | 小改（v3.x 线内） |
| v3.24 | ghostlock_v3.24 | 加 `KS_DOUBLESTAMP`：br_kwrite 在 pwrite 前再 stamp 一次（重写 T.write 槽） | 小改（v3.x 线内） |
| v3.25 | ghostlock_v3.25 | 加 `KS_QUIET` 对 prestamp 打印的抑制（位于 prestamp→open 窗口内，去掉一次 write syscall，压缩 danger window） | 小改（v3.x 线内） |
| v3.26 | ghostlock_v3.26 | 加 `KS_G1STAMP`：perm 的 g1 读循环每次先 `br_stamp`（重写 T.write 槽，压 timer 帧污染） | 小改（v3.x 线内） |
| v3.27 | ghostlock_v3.27 | `KS_G1STAMP` 后加打印 `G1STAMP rc=%d`（验证 perm 的 g1 读前 stamp 是否真执行） | 小改（v3.x 线内） |
| v3.28 | ghostlock_v3.28 | **fops 四地址改为真 configfs cfi_jt**（read_file 0x9583e00、read_bin 0x9583be0、write_bin 0x9580cc8、write_file 0x9580b00）——按 __vfs_read/__vfs_write 的 CFI 检查范围确认窗内 | 小改（v3.x 线内） |
| v3.29 | ghostlock_v3.29 | w3 之后的 `orig_bid` 还原加 `KS_NORESTORE` 开关（跳过该 br_kwrite，避开 T.write 槽 CFI） | 小改 |
| v3.30 | ghostlock_v3.30 | attr 读加 `KS_NOATTR` 诊断开关（跳过 /proc/self/attr/current，定位 w3 之后 CFI） | 小改 |
| v3.31 | ghostlock_v3.31 | w3 之后 `/proc/self/status` 读加 `KS_NOSTATUS` 诊断开关（二分定位 w3 之后 CFI） | 小改 |
| v3.32 | ghostlock_v3.32 | w3 之后 `FINM writes/getuid` 打印加 `KS_NOWRITES` 诊断开关（二分定位） | 小改 |
| v3.33 | ghostlock_v3.33 | fake fops 的 flush 槽（img+0x98）加 `KS_FLUSH0` 开关（置 0 跳过 filp_close 的 flush 检查） | 小改 |
| v3.34 | ghostlock_v3.34 | 加 `KS_DIAG970` 诊断：w3 后 br_kread 读 0xa6f7000+0x970/+0x978 并打印 | 小改 |
| v3.35 | ghostlock_v3.35 | `KS_RESTORE`：fd 就绪后记录 *(g_uhid_slot) 原值，w3 后写回（还原 uhid fops） | 小改 |
| v3.36 | ghostlock_v3.36 | w3 后加 `KS_EARLYPARK`：直接进保活循环（跳过后续 open/close、不退出） | 小改 |
| v3.37 | ghostlock_v3.37 | 加 `KS_NOOOPSPANIC`：perm 后 br_kwrite 把 panic_on_oops(0xa4d3fe0+slide) 写 0，用于拿完整 Oops 栈 | 小改 |
| v3.38 | ghostlock_v3.38 | 加 `KS_READOOPS`：写入后 br_kread 回读 panic_on_oops 验证 | 小改 |
| v3.39 | ghostlock_v3.39 | 加 `KS_PATCHDIE`：复制 CFIPATCH 的 pgwalk/un-ro/br_kwrite 技术，把 die 的 `0x8202bec`（in_interrupt→panic 分支）patch 成 NOP | 小改 |
| v3.3 | ghostlock_v3.3 | 加 `KS_TEXTREAD`：perm 的 g1 读改用 v3.1 文本读（br_kread→configfs_read_file），避免 br_bid_k 的 boot_id 写路径（bin write） | 小改（v3.x 线内） |

## 已验证结论（静态）
- 假 fops `T`：`+0x00 owner / +0x08 llseek / +0x10 read / +0x18 write` —— 与内核 `struct file_operations` 一致；`T.read/T.write` 填 `configfs_*_bin_file.cfi_jt`（CFI 需要桩）。
- 镜像 `F`（miscdevice）：`+0x00 minor=239 / +0x08 name / +0x10 fops / +0x18 list`；`list.next` 默认 `g_uhid_slot+0x18`（= `&uhid_misc.list`）。
- 失败签名：`misc_open+0x48`(a 别进程) / `rb_erase_cached+0x11c`(我方 requeue，`lr=rt_mutex_adjust_prio_chain+0x170`) / `__cfi_check_fail+0x30`(b 我方 RPC)。
| v5.47 | ghostlock_v5.47 | 加 `KS_UIDZERO`（permissive+caps 后 setresuid(0,0,0) 测试）；`KS_MNTTEST` 支持 `KS_MNTDIR` + chmod；daemon child 传 `RD` | 小改 |
| v5.48 | ghostlock_v5.48 | `KS_INSTALL` 前：`KS_RESTORE` 还原 uhid_fops + `KS_FOPNULL_PREINSTALL` 调 fop_null_surgery（bridge fd f_op→null_fops） | 小改 |
| v5.49 | ghostlock_v5.49 | fop_null_surgery 加 FOPNULLDBG 打印（br_usable/self/…/isT） | 小改 |
| v5.50 | ghostlock_v5.50 | FINM 自找 task 后补 `g_self_task = self_task`（此前 0 ⇒ fopnull 失败） | 小改 |
| v5.51 | ghostlock_v5.51 | fop_null_surgery 去掉手术后 br_kread 回读，按 br_kwrite 返回值判定（修复手术后卡死） | 小改 |
| v5.52 | ghostlock_v5.52 | `KS_PROD` 的 overlay upper/work 改用 `KS_PRODDIR`/`/data/local/tmp/prod-<pid>` 新目录并打印 dir（避免 rd-upper 残留） | 小改 |
| v5.53 | ghostlock_v5.53 | **KS_PERM 只写 enforcing 字节(va+1)，保留 initialized=1**（原来写 4 字节清掉 initialized→SELinux"未load_policy"→SID/binder EINVAL→system_server 崩、UI 全灭）；加 state bytes 回读；md5 11772d84983b592f44b3bab46d965aa4 | 重要修复 |
| v5.55 | ghostlock_v5.55 | **REBUILD2 的 ashmem 节点改对**：`0xffffff800a611740`(work 镜像, minor=0) → `0xffffff800a611718`(backup 镜像, struct 0xffffff800a611700, 运行时 minor 107)；新增 `KS_REBUILD2_ASHR` 覆盖开关；md5 520390044120143caeb3418e498ee52f | 重要修复 |
| v5.56 | ghostlock_v5.56 | REBUILD2 节点 10→**29**（backup 镜像 misc_register 调用点/名称解析补入 alarm、smartpa、aed0/1、filedelete、mcupm、scp、sspm、gbe、cpu_loading、atf_*、gz_kree、vivo_audio_ktv_dev、vivo_sensorhub、mdp_sync、handshake_accessory、misc-sd、usip）；新增 `KS_REBUILD2_BASE` 只用旧 10 节点（回滚）；md5 c68d154a31a214f03c3dae350e1a2385 | 修复扩展 |
| v5.57 | ghostlock_v5.57 | 加 `KS_ADD_ION`：bridge 读静态全局 `0xffffff800b258428+slide`（ion_device 指针）→ 取 node=p+0x18（踩双 slide bug） | 试验 |
| v5.58 | ghostlock_v5.58 | 修 `KS_ADD_ION` 双 slide：`_nodes[]` 存 `p+0x18-g_sel_slide` | 修复 |
| v5.59 | ghostlock_v5.59 | `KS_ADD_ION` 加校验：p+8(name)/p+0x10(fops) 必须是内核指针才加入；md5 035fb43f42fb0d01855223b9af0008f0 | 修复（当前） |
| v5.60 | ghostlock_v5.60 | 开关值解析（KS_ADD_ION/KS_REBUILD2/KS_UNLINKF/KS_REBUILD2_BASE `=0` 关）；UNLINKF 加 fakechk（name/fops=0 才算假节点，否则 SKIP）；REBUILD2 加 LINKCHK（dup/闭合 walk）；新增 KS_WRITETEST（读-原值回写-读校验）；md5 5f763eceac06382f19668c4925a39144 | 审计/开关 |
| v5.61 | ghostlock_v5.61 | 新增 `KS_ADD_PMQOS`：4 个 pm_qos miscdevice 节点（cpu_dma_latency 100 / network_latency 99 / network_throughput 98 / memory_bandwidth 97）= obj+0x20，静态地址 `0xffffff800a4e5ad0/5b30/5b90/5bf0`；md5 281b92fc6e106a5c453010f3b1e3a3fc | 动态节点静态化 |
| v5.62 | ghostlock_v5.62 | 新增 `KS_ADD_MALI`：mali0 的 miscdevice 在 kbase_device+0x28（node=kbdev+0x40）；`kbase_device_list` 头 `0xffffff800a5bed28`(backup)，读 list.next→node=list.next+0x30，校验 minor=120/name/fops；md5 db42d60f88d48306d11c500c22143cb6 | 修复（mali0） |
| v5.63 | ghostlock_v5.63 | 试验 KS_ADD_WLAN：modules 链表头 0xffffff800a530138(backup) → 找 wlan_drv_gen4m → 按 mod+0x1D0 取 base（结果 0，偏移不对） | 试验 |
| v5.64 | ghostlock_v5.64 | KS_ADD_WLAN 改为扫 module 结构 0x100–0x500 找候选指针并**解引用**验证 "wlan"→ 触发重启 | 试验（失败） |
| v5.65 | ghostlock_v5.65 | 把 WLAN 扫描移到 REBUILD2 之后（尾部 4 写挂链）→ 仍崩（扫描解引用）→ 回退到 v5.62；保持 v5.62 为基线 | 回退 |
| v5.66 | ghostlock_v5.66 | 安全 dump `struct module`（0x150–0x270，不解引用）→ 发现 **core_layout.base 在 mod+0x180**（0x1D0 是空） | 诊断 |
| v5.67 | ghostlock_v5.67 | base ← mod+0x180；读 wlan 节点失败（符号 0x13a90 是 .bss 段内偏移，需加装载偏移） | 试验 |
| v5.68 | ghostlock_v5.68 | 候选 bss 偏移探测（无随机解引用）→ **命中 0x1e4a90：minor=94、name-str='wlan'**（.bss 装载偏移 0x1d1000） | 诊断 |
| v5.69 | ghostlock_v5.69 | 定稿偏移 0x1e4a90/node 0x1e4aa8；fops=0 被校验拒 | 试验 |
| v5.70 | ghostlock_v5.70 | wlan 放宽 fops 校验（该 miscdevice fops 本为 NULL）；minor=94+nameptr+字符串 wlan；节点 base+0x1e4aa8 → **/proc/misc=36 含 94 wlan**，两轮可复现、无回归；md5 1409b1baf52029ef1bf042a75d9fcfc2（当前基线） | 修复（wlan） |
| v5.71 | ghostlock_v5.71 | `KS_ADD_MMP`（全局 0xffffff800aa06de0 → mmp 126）与 `KS_ADD_LOGS`（日志链 0xffffff800a4c19a0 → log_common 104/log_drop 105）；md5 3ce152727da2c8c6eae8865d14b65eb6 | 动态节点 |
| v5.72 | ghostlock_v5.72 | `KS_WALKORIG` 诊断：从 ion 沿原始 misc_list prev/next 走 → 枚举 40+ion=41 个真实节点（含 nq-nci 109、usb_accessory 96） | 突破 |
| v5.73 | ghostlock_v5.73 | `KS_WALKORIG` 改收集模式（双向+校验+去重，数组 64）；run_chain 改 `KS_ADD_ION=1 KS_WALKORIG=1`（去掉单独 ADD_*）；**nodes=41 ok=41 closed=1、/proc/misc=41 全恢复**，两轮一致、无回归；md5 b7b220aea338ff4a2e57d12a078c5b26（当时基线） | 修复（全部） |

## 2026-12-24 后续（v5.74–v5.82）

- v5.74–v5.79：O1/O2/O3 诊断与候选（TDIAG/TPROBE、FASTHEAD 等），详见
  `projects/root-apatch/manual_replay/docs/O1_RESULTS.md`、`O2_RESULTS.md`、`O3_RESULTS.md`。
- v5.80：O2+O3+O4 最终候选（FASTHEAD + STABLE_T + FASTOPEN，关闭 SNAP/FDS）。
- v5.81d：O3 `private_data` 调试探针；未改变 `FP/fops` 恢复逻辑。
- **v5.82（当前基线）**：修复 `br_kread_bid()` 改写 `boot_id` ctl_table.data 后恢复原指针错误；
  链后 `/proc/sys/kernel/random/boot_id` 不再读出垃圾，恢复 `/dev/ashmem<boot_id>` 路径；
  完整 root-APatch 链 Coolapk 正常。相关说明见 `manual_replay/docs/COOLAPK_ASHMEM.md`、
  `r01_RESULT.md`、`fix_v582/RESULT.md`。
- v5.83：直接读 `g_bootid_orig` / 指针 trace 实验版；两次 root-only 导致设备重启，未采用；
  指针级直接证据/窗口关闭仍待补。
