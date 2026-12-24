# 2026-12-24 18:30-18:32：试图卸载 LKM 后 reload stock policy，kernel panic

- 18:30 完整 v5.80 链：`CHAIN-RESULT=OK`，LKM 已加载。
- 为在 LKM 卸载后仍保有 magisk-domain root：先用 `su -c` 启动 background脚本
  `load_stock.sh`（等待 `/data/local/tmp/go` 后 `cat stock.policy > /sys/fs/selinux/load`，
  记录 rc 到 `/data/local/tmp/stock_load_rc`）。
- 随后该 root shell 内 kill APD/manager、`rmmod kernelpatch`、`touch go`。
- 命令无输出，设备 reboot；AEE 记录
  `KE at 0x34ff4a90257f6`（18:31:15），`stock_load_rc` 不存在。
- 后续 root-only pstore 尝试又发生 `misc_open+0x48/0x190` panic（18:32:27），
  仍未能取回 18:31 的 pstore。
- 因此：
  - stock policy reload（LKM 卸载后）路径本身在当前环境会 panic，未得到可用 rc；
  - 仍无法完成 stock vs post policy 的隔离；
  - 该 panic 与酷安 ashmem 问题需分开看，不能当作 app 根因证据。
