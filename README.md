# vivo Y76s labs

GhostLock（CVE-2026-43499，futex-PI UAF）在 vivo Y76s（PD2156U / MT6833 / Android 11 / 内核 4.14.186+）上的移植与后续工作区。

> **本文件仅作索引汇总**；各项目的具体说明、方法、结果、限制都在对应项目目录内（见下表"入口"）。

## 项目 / 目录索引

### 主线 exploit
| 目录 | 内容 | 入口 |
|---|---|---|
| `final/` | GhostLock 移植主线：`ghostlock_y76s.c`（当前 **v5.73**）、内核限制清单、CHANGELOG、手动测试链、`kmod/` 试验模块 | [final/README.md](final/README.md) · [Y76s_限制清单.md](final/Y76s_限制清单.md) · [CHANGELOG.md](final/CHANGELOG.md) |

### root / 权限维持 / 重放验证
| 目录 | 内容 | 入口 |
|---|---|---|
| `projects/root-debug/` | root 链与常驻能力：busybox root daemon、`shx`/`su_ns`（类 SSH root shell 通道）、Superuser `su`、`artifical_replay_verify/`（重启后全新重放 + 稳定矩阵） | [projects/root-debug/README.md](projects/root-debug/README.md) · [replay README](projects/root-debug/artifical_replay_verify/README.md) · [RESULTS_matrix.md](projects/root-debug/artifical_replay_verify/RESULTS_matrix.md) |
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

- **root + permissive**：通过 GhostLock 桥路线达成（重启失效，需重放）；见 `final/` 与 `projects/root-debug/`。
- **重放链**：`pslide3 → ghostlock_v5.73 → busybox root daemon → shx 服务 → su_ns`；
  `/proc/misc` **41 项**全恢复（ashmem / ion / pm_qos×4 / mali0 / wlan / nq-nci / usb_accessory / mmp / log_common / log_drop …）。
- **稳定矩阵**：修正判定后的 A3+B2 全部通过（`RESULTS_matrix.md`）；更长轮次可按需跑。
- **已知修复**：Termux（untrusted_app seccomp）里旧 glibc 版 `su_ns` 会因 `set_robust_list` 被 **SIGSYS** 杀；已用 NDK/bionic 静态重编解决（详见 `projects/root-debug/README.md`）。

## git 约定

- 大文件（镜像/内核/固件）与旧版迭代二进制 **不进 git**，规则见根目录 `.gitignore`。
- 旧版 ghostlock 二进制归档在 `projects/root-debug/work/`（本地、不提交）。
- 当前基线保留在 git：`final/ghostlock_y76s`、`final/ghostlock_v5.73`、`projects/root-debug/artifical_replay_verify/pack/ghostlock_v5.73`。
- 仓库提交历史：`git log --oneline`。
