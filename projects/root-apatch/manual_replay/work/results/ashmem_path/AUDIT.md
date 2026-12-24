# 同类 global pointer / proc 读原语审计（v5.82 源码）

审计范围：所有 `br_kread*`、所有对 `/proc/sys` 的访问、以及用临时改全局指针/全局 buffer 读取内核的路径。

## 1. `br_kread*` 分类

| 函数 | 机制 | 是否改全局/proc指针 | 审计结果 |
|---|---|---|---|
| `br_kread()` | configfs bridge `pread`；依赖全局 bridge fd/target/rf | 否（bridge 运行状态） | 非 proc 原语；没有“保存原始 kernel 指针”问题 |
| `br_kread_bid()` | 改写 `g_bootid_data`（boot_id ctl_table.data）后用 `/proc/sys/kernel/random/boot_id` 读 | **是** | 唯一真正的 proc 指针原语；v5.82 已修 |
| `br_bid8()` / `br_bid_k()` / `br_bid_ptr()` / `br_bid_comm()` | 调 `br_kread_bid()` | 间接 | 无独立保存/恢复逻辑；依赖 `br_kread_bid` |

## 2. `br_kread_bid` 的 v5.82 行为

- 第一次调用、kwrite 之前通过 `br_kread(g_bootid_data, &ob, 8)` 保存 `g_bootid_orig`；之后不再重存，幂等；
- 每次读完在正常路径恢复 `g_bootid_orig`；
- 失败路径已覆盖：
  - 保存原值失败：不写目标、直接返回；
  - `br_kwrite(g_bootid_data, &t)` 失败：恢复后返回；
  - `open("/proc/sys/kernel/random/boot_id")` 失败：恢复后返回；
  - `pread` <=0：恢复后返回；
  - 解析 `ni < 16`：恢复后返回。
- 结论：**正常路径与已知失败路径都会恢复；重复调用不会二次污染**。

## 3. 仍存在的同类风险

1. **恢复返回值未检查**：所有恢复用的 `br_kwrite(g_bootid_data, &ob, 8)` 未判断是否写满 8 字节；若此时 bridge 失效，boot_id 仍可能停在被破坏状态。建议后续加统一 `bootid_restore()` 并在失败时重试/记录。
2. **FIN 的 `orig_bid` 保存点**：`line 2933` 的 `orig_bid = br_kread(g_bootid_data)` 仍在多次 `br_bid*` 之后；v5.82 因每次调用恢复，暂时拿到的是原值；但它仍依赖恢复成功。更稳妥是直接使用 `g_bootid_orig`，不再从 `g_bootid_data` 读。
3. **可选 `KS_READ2`/`KS_MISC` 直接改写路径**：源码 1671/1703/1717 等把 `g_bootid_data` 塞进 chain 请求，走的是直接链式写，不经过 `br_kread_bid`；`KS_READ2` 分支（4177-4198）直接读 boot_id 后也没有恢复。这些路径不在当前 final env，但一旦启用仍会破坏 boot_id，属于同类问题。
4. **`KS_BOOTID_DATA` 环境变量**（2492）会直接改 `g_bootid_data` 指向，不在 final env；若使用也需审计。
5. **`/proc/sys/kernel/modprobe`** 属于 O3/modprobe_path 全局 buffer 的保存/恢复，不是 proc 指针读原语；O3 已冻结，本轮未改。`fop_null`/O3 的 `g_modprobe_orig`、`g_stable_T` 仍需单独审计，不能算本次 boot_id 同类已修。
6. **`br_kread()` 使用全局 `g_br_fd/g_br_target/g_br_rf`** 是用户态 bridge 状态，不是 kernel global 指针；不存在“原值未保存”问题，但并发调用/中断路径需另行审计。

## 结论

- 在 final 环境实际使用的 proc-global-pointer 读原语只有 `br_kread_bid`；
- v5.82 的“首次写前保存 + 每次读后恢复”已覆盖正常与已知失败路径，且幂等；
- 仍需补强：恢复结果检查、FIN 改用 `g_bootid_orig`、对可选 `KS_READ2`/`KS_BOOTID_DATA` 路径做同样的保存/恢复或禁用；
- 没有发现第二个在 final 路径中使用的同类 proc 指针原语。


## v5.83 尝试记录（未采用）
- 曾尝试在 v5.83 加 direct-read 验证/pointer trace；两次 root-only 测试均导致设备重启/掉线，未取得可用的 pointer 日志；已回退到 v5.82，v5.83 不作为稳定版本。
- 因此“直接指针证据”和“br_kread(g_bootid_orig) 可用性”仍未验证；v5.82 只消除了链后残留，写入窗口仍在。
- APatch LKM 最终验收尝试中，root-only 后 `apatch_start.sh --keep` 在 `cp /data/adb/apd` 处返回 Permission denied，LKM 未加载；未取得 APatch LKM 最终结果。


## 补充（21:43）：完整 root-APatch 链已通过
- 完整 `run_chain.sh` 中 APatch late-load/LKM/su/APD/module/manager 均 OK；不是单独 root-only。
- LKM 已加载时 boot_id=57ee...，与 UUID 节点一致；酷安正常启动、无 crash/ashmem AVC；最小 App CursorWindow/SQLite PASS。
- 因此上一节“APatch LKM 最终验收被 /data/adb 权限阻塞”只适用于单独 root-only 后直跑 apatch_start 的路径，不适用于完整链。
