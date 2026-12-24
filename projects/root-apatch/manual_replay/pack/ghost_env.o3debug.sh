# ghost_env.final.sh —— O2+O3+O4 最终候选（ghostlock v5.80）
# - mlsave0：去掉坏掉的 early misc-head save/restore
# - KS_FASTHEAD：BRIDGE0 open 后按原始链恢复 head.next，跳过 WALKORIG/REBUILD2/heal
# - KS_STABLE_T：把伪造 fops T 复制到稳定内核数据区并把 bridge file->f_op 指过去
# - KS_FASTOPEN：去掉 open 前 50ms sleep/预读探针；并关闭 SNAP/FDS 预读诊断（只影响取证，不影响功能）
unset KS_MLSAVE KS_MLRESTORE_EARLY KS_SNAP KS_FDS
GHOST_BIN=ghostlock_v5.80
KS_FASTHEAD=1
KS_STABLE_T=1
KS_FASTOPEN=1
KS_NO_PREOPEN_SNAP=1

GHOST_BIN=ghostlock_v5.81d
KS_O3_DEBUG=1
