# stock policy reload attempts

- 18:38 `cat stock_live.policy > /sys/fs/selinux/load`（LKM 存在）：`xwrite: Invalid argument`，`load_rc=1`
- 18:40 `load_policy /data/local/tmp/stock.policy`（LKM 存在）：无输出；随后 `/sys/fs/selinux/policy` 仍为
  979398 字节（post policy），没有生效。
- 之前 LKM 卸载后从 magisk-domain root reload stock 时触发 kernel panic（AEE 0x34ff...）；
  因此 stock/post 隔离仍未完成。
- `setprop sys.use_memfd true` 后仍读出 false（属性未能改动），无法用 memfd 路径做对照。
