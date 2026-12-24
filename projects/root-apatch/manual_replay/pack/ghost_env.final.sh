# ghost_env.final.sh —— 当前 root-APatch 基线（ghostlock v5.82）
# 修复 boot_id ctl_table.data 指针恢复；该版本是当前完整 APatch 链的基线。
# 调试变体（v5.73–v5.81d、v5.83 及对应 env）在 work/tools/ 下，不进入 pack。
unset KS_MLSAVE KS_MLRESTORE_EARLY KS_SNAP KS_FDS
GHOST_BIN=ghostlock_v5.82
KS_FASTHEAD=1
KS_STABLE_T=1
KS_FASTOPEN=1
KS_NO_PREOPEN_SNAP=1
