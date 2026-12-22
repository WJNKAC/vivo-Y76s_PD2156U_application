# 稳定性验证记录

## 方法
`ghostlock50`（final/ghostlock_y76s.c 构建）+ 最小环境：
```
KS_LIVE=1 KS_PARK=1 KS_RPT=1 KS_NOMO=1 KS_SLIDE=<slide> KS_CREDSTAMP=1 KS_CRED=1
KS_COMM=ghostloc KS_MISC1=1 KS_FIN_MIN=1 KS_PERM=1 KS_LOG=/data/local/tmp/selN.log
```
每轮先 push；等 `sys.boot_completed=1`；跑后看 `selN.log` 的 `FINM perm*` 行 + `getenforce`。

## 第 1 次（round 27+，3 轮 a1–a3）
| 轮 | S | 结果 |
|---|---|---|
| a1 | 0xe8fa00000 | 无输出（未到 perm） |
| a2 | 0x37b400000 | `Enforcing`（perm 未生效） |
| a3 | — | 设备 not found |

⇒ 3/3 未拿到 `FINM perm ok`；设备在 run 后掉线/重启。**稳定性尚未验证（需要一次成功的 run 才能判 permissive 是否稳定）。**

## 第 2 次（round 57，ghostlock55 + KS_EARLYBR）：★ 成功样本
```
sel402 (S=0x1e5fe00000):
  61 REQUEUE hit → 65 EARLY-BR → 66 stamp ok → 82 TRIGGER → 83 STAGE-HEAL ok
  → 99 FINM perm enforce now='0' → 100 FINM perm ok → 118 w2(caps)=40
getenforce = Permissive ✓（设备 up=91 未掉线）
```
**结论：permissive 方法这次实测成功（perm ok + getenforce Permissive）。**
关键改动：`rb_leftmost = g_W`（W 就是 waiter 节点）+ `KS_EARLYBR`（ARMED-WAIT 前 open+stamp）+ `STAGE-HEAL`（每次 TRIGGER 后 stamp）。
