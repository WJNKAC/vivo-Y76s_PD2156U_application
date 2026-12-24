# vivo Y76s labs

GhostLock（CVE-2026-43499，futex-PI UAF）在 vivo Y76s（PD2156U / MT6833 / Android 11 / 内核 4.14.186+）上的移植与后续工作区。

> **本文件仅作索引汇总**；各项目的具体说明、方法、结果、限制都在对应项目目录内（见下表"入口"）。

## 项目 / 目录索引

### 主线 exploit
| 目录 | 内容 | 入口 |
|---|---|---|
| `final/` | GhostLock 移植主线：`ghostlock_y76s_v5.82.c`（当前 **v5.82**，含 boot_id ctl_table.data 指针恢复修复）、内核限制清单、CHANGELOG、手动测试链、`kmod/` 试验模块 | [final/README.md](final/README.md) · [Y76s_限制清单.md](final/Y76s_限制清单.md) · [CHANGELOG.md](final/CHANGELOG.md) |

### root / 权限维持 / 重放验证
| 目录 | 内容 | 入口 |
|---|---|---|
| `projects/root-debug/` | root 链与常驻能力：busybox root daemon、`shx`/`su_ns`（类 SSH root shell 通道）、Superuser `su`、`artifical_replay_verify/`（重启后全新重放 + 稳定矩阵） | [projects/root-debug/README.md](projects/root-debug/README.md) · [replay README](projects/root-debug/artifical_replay_verify/README.md) · [RESULTS_matrix.md](projects/root-debug/artifical_replay_verify/RESULTS_matrix.md) |
| `projects/root-apatch/` | 当前主线：完整 root-APatch 官方 late-load 重放（ghostlock v5.82 → rd_daemon → root_payload.sh → `apatch_start.sh` → APatch LKM/su/APD/module/manager）；**不启用 shx daemon/socket**；默认保留 `/data/adb`，`--fresh` 显式全新重放 | [manual_replay/README.md](projects/root-apatch/manual_replay/docs/README.md) · [BASELINE.md](projects/root-apatch/manual_replay/docs/BASELINE.md) · [COOLAPK_ASHMEM.md](projects/root-apatch/manual_replay/docs/COOLAPK_ASHMEM.md) |
| `projects/selinux-pre/` | 从 exploit 抽取的 SELinux **permissive 置位方法**与稳定性验证 | [projects/selinux-pre/README.md](projects/selinux-pre/README.md) |

### 文档 / 分析 / 辅助
| 目录 | 内容 |
|---|---|
| `docs/` | 交接文档与历史记录：`GHOSTLOCK_交接文档_2026-12-05.md`（详细开发日志）、`交接_简明版_2026-12-07.md`、`_历史过程/`、`_环境问题说明_2026-12-05.md`；`docs/refs/` 为外部参考仓库的 README/说明镜像（见其 README） |
| `sepolicy/` | 设备 SELinux 策略（CIL）导出，用于策略分析 |
| `kaslr/` | KASLR/slide 泄漏与测试程序；`kaslr/ksnitch/` 为 kernelsnitch 参考（`_history/` 已忽略） |
| `port/` | 移植辅助：aresin/gl 参考与 `slide_scan` 等 |
| `tools/` | 辅助脚本（如 AEE 探测） |
| `refs/` | 外部参考资料（Superuser、4.14-GhostLock-Root、GhostLock-4.14、ghostlock-aresin、VMLinux-to-ELF…，含各自 `.git`；**仓库本体不进 git**；其说明/README 已保留：`refs/说明.txt`（原路径）+ 镜像在 `docs/refs/`） |
| `backup/` | 固件 / 镜像 / vmlinux 备份（本地保留，**不进 git**） |
| `work/` | 大体积解包 / 内核 / 临时数据（**不进 git**） |

## 当前状态速览（详见各项目文档）

- **当前完整链**：`pslide3` 取 KASLR slide → `ghostlock_v5.82` 取得 root →
  rd_daemon → `pack/root_payload.sh` → `apatch_start.sh` → APatch 官方 late-load/LKM → `/system/bin/su`
  → APD/module/manager。**不启动 shx daemon/socket、不使用 su_ns**。
- **完整链验收**：no-shx 方案 5/5 轮 `CHAIN-RESULT=OK ... payload=ok late_load=ok su=ok module=ok apd=ok`；
  APatch LKM 已加载，酷安正常启动，无 crash、无 ashmem AVC。
- **默认模式**：`apatch_start.sh` / `run_chain.sh` 默认 **keep**，不清空 `/data/adb`，保留授权/APD/模块；
  `work/run.sh --fresh`、`run_chain.sh --fresh` 才显式全新重放。默认 keep 在 `/data/adb` 不存在时也能创建并启动。
- **酷安 ashmem 根因**：已确认是 ghostlock `br_kread_bid()` 改 `boot_id` ctl_table.data 指针时
  未在第一次写前保存/恢复原值，链后 boot_id 读到垃圾，framework 无法构造 `/dev/ashmem<boot_id>`；
  v5.82 已修复，完整 root-APatch 链后酷安恢复正常。详见 [COOLAPK_ASHMEM.md](projects/root-apatch/manual_replay/docs/COOLAPK_ASHMEM.md)。
- **稳定矩阵/旧 root-only**：`projects/root-debug/` 的历史结果仍保留；当前 APatch 完整链以 `projects/root-apatch/` 为准。

## git 约定

- 大文件（镜像/内核/固件）与旧版迭代二进制 **不进 git**，规则见根目录 `.gitignore`。
- 当前 root-APatch 基线在 `projects/root-apatch/manual_replay/pack/`：
  `ghostlock_v5.82`、`root_payload.sh`、`apatch_start.sh`、`run_chain.sh`、`ghost_env.final.sh`、`pslide3`、`sctool` 等；
  调试变体在 `manual_replay/work/tools/`，不随 baseline pack 推送。
- 旧版 root-only 链/二进制归档在 `projects/root-debug/`（历史入口）。
- 仓库提交历史：`git log --oneline`。
