# ghostlock 源码（manual_replay/source/ghostlock）

与 `../../pack/ghostlock_v5.73..v5.80` 对应：

| 源码 | 对应二进制 | 说明 |
|---|---|---|
| `ghostlock_y76s.c` | `ghostlock_v5.73` | 基线 |
| `ghostlock_y76s_v5.74.c` / `v5.78.c` | `v5.74` / `v5.78` | O1 诊断（TDIAG / TPROBE） |
| `ghostlock_y76s_v5.75.c` | `v5.75` | O2 fasthead |
| `ghostlock_y76s_v5.76.c` / `v5.77.c` | `v5.76` / `v5.77` | O3 中间版本 / TREPAIR |
| `ghostlock_y76s_v5.79.c` | `v5.79` | O3 stable T（modprobe_path 稳定副本） |
| `ghostlock_y76s_v5.80.c` | `v5.80` | 最终候选（O2+O3+O4；`pack/ghost_env.final.sh`） |

构建命令（单文件 + kernelsnitch 头文件）：

```sh
aarch64-linux-gnu-gcc -static -O2 -w -D__ARM -DMMSZ=0x380 -I. -I kernelsnitch \
  -o ghostlock_v5.80 ghostlock_y76s_v5.80.c -pthread
```

构建完成后把产物放到 `pack/`（当前最终候选 md5 `c304f1594a998b3865faae9e83e83722`）。
原始来源与更早的迭代记录保留在 `../../../../final/`；本目录仅放重放所需源码副本。
