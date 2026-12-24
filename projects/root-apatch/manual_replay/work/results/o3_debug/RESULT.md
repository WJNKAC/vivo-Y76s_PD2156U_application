# O3 debug 验证（2026-12-24 19:33-19:39）

## 结果：O3 前后 file->private_data 都是 F，不是 NULL

root-only v5.81d（仅加探针，未改 O3 语义）日志：

```
O3DBG pre  file=... fop=... priv=0x...bc80 expect_priv=0x...bc80 T=0x...bca0
FINM FMOVE ...
FINM STABLET ok ...
O3DBG post file=... fop=0x...dc028 priv=0x...bc80 expect_priv=0x...bc80 T=0x...dc028
```

- `priv` = `F` = `gw_c()+0x10`，O3 前后均有效；
- `fop` 正确从旧 T 切到 stable T；
- O3 post 读取成功，root-only 链完整成功；
- 随后酷安仍因 `/dev/ashmem` AVC 崩溃，说明 app 崩溃不是 O3 private_data 造成。

## 关键结构问题：B 是动态 stamp 数据，不能简单固定

- B/F 在 C+0x10，T=C+0x30=F+0x20；
- 每次 bridge read/write 的 `br_stamp()` 都会让 cred-stamp 线程用
  `build_bridge_image(buf, g_cs_win, target, size)` 重新生成整个 B/T 并落到 C；
- 因此把 B 复制到 modprobe_path 并把 private_data 指向固定 B，会让后续
  `B.page`/`B.bin_buffer` 不再随 target 更新，bridge 读会读旧目标，破坏后续链；
- 所以原计划的“只复制 B/private_data 到稳定区”与现有 stamp 机制冲突，未实施。

## full chain v5.81d

O3 本次也成功后继续运行，但在之后的 `rd_copy/install` 异常重启（AEE 19:39:20 无函数名），
不是 18:03 的 O3 `configfs_read_file` 现场；该次完整链后未得到 O3 失败复现。

## 结论

当前证据不支持“private_data 为空”是 O3 崩溃根因；O3 的 18:03 现场仍可能是 B 的
stamp/waiter 栈竞态或其他竞态。下一步需要先捕获一次带探针的 O3 崩溃现场，或把方案改为
“保持 B 动态 + 固定/钉住 stamp 栈窗口”，而不是简单复制 B/private_data。
