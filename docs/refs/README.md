# refs 参考仓库文档镜像

`refs/` 下的外部参考项目（含各自 `.git` 与大文件）**不进 git**（见根目录 `.gitignore`）。
为了 README 提到的说明在仓库内可查，这里镜像了它们的 README / 说明文档；原件仍在 `refs/`（本地）。

| 本目录文件 | 来源 |
|---|---|
| `refs_说明.txt` | `refs/说明.txt`（原 GhostLock 移植文章/项目背景说明） |
| `Superuser_README.md`、`Superuser_SELinux_Policy.md` | `refs/Superuser/`（phhusson/Superuser） |
| `GhostLock-4.14_README.md` | `refs/GhostLock-4.14/README.md` |
| `4.14-GhostLock-Root_README.md`、`*_SAFETY.md`、`*_docs_README.md`、`*_kernel_README.md` | `refs/4.14-GhostLock-Root/` |
| `GhostLock-OPPO-PCKM00_README.md`、`GhostLock-OPPO-PCKM00_report.md` | `refs/GhostLock-OPPO-PCKM00/` |
| `ghostlock-aresin_README.md`、`*_OFFSETS.md`、`*_PROGRESS.md`、`*_EXTRACTED_OFFSETS.md` | `refs/ghostlock-aresin/` |

注：
- `refs/vmlinux-to-elf/` 只有工具产物（镜像/反汇编 txt）与内核镜像，无 README；说明见该目录 `说明.txt` 与上文。
- 镜像文件是拷贝（非原始路径）；更新参考仓库后需重新拷贝。
