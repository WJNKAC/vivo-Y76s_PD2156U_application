# 文档地图

本仓文档分三类。**主线教程按顺序读，参考与附录按需查。**

```
docs/
├── guide/       主线教程，01→09 顺序执行，每章产出一件东西给下一章用
├── reference/   参考手册，查阅型，不按顺序读
└── appendix/    附录，背景与委派说明
```

## 主线教程

九章是一条链。每章的「产出」就是下一章的「前置」，中间缺一环就走不下去。

| # | 章节 | 做什么 | 本章产出 | 预计 |
|---|---|---|---|---|
| 00 | [全流程总览](./guide/00-overview.md) | 看清九个阶段和它们的依赖关系 | 心里有数，知道自己在哪一步 | 10 分钟 |
| 01 | [环境与工具链](./guide/01-environment.md) | 装好构建环境、连上设备、设好安全阀 | 能编译、能上机的环境 | 1 小时 |
| 02 | [静态侦察](./guide/02-recon.md) | 解包 boot、拿到 vmlinux、测出本机偏移 | 一张填好的偏移量表 | 半天 |
| 03 | [引导链](./guide/03-bootstrap.md) | 用内存原语拿到一个内核命令通道 | `daemon` 在位，能读写内核内存 | 1 小时 |
| 04 | [LKM 构建](./guide/04-module-build.md) | 编出 KSU 内核模块并过四道手术 | 一个能 `insmod` 的镜像 | 1 小时 |
| 05 | [模块装载](./guide/05-module-load.md) | 挂镜像、装载、验证模块活着 | `dbg_rb` 可读 | 30 分钟 |
| 06 | [真 root 通道](./guide/06-root-shell.md) | 建立不依赖链的 root 命令服务器 | `Uid: 0 0 0 0` 的命令通道 | 30 分钟 |
| 07 | [KernelSU 集成](./guide/07-kernelsu.md) | 部署 ksud、装管理器、跑通越狱模式 | 管理器显示「工作中」 | 1 小时 |
| 08 | [SELinux](./guide/08-selinux.md) | 关掉 SELinux 或按需放行 | `Permissive` | 10 分钟 |
| 09 | [端到端验收](./guide/09-verification.md) | 按清单逐项验收，区分「装上」和「生效」 | 一份验收记录 | 30 分钟 |

主线之外的两条岔路：

- 想**跳过重测、照抄参考机型**：先读 [参考机型](./reference/device-y7s.md)，再回主线 03。
- 想把**适配工作交给 agent**：先读 [委托手册](./appendix/agent-playbook.md)，再按 00 的阶段划分下任务。

## 参考手册

不按顺序读。卡住了、崩了、要查数了，再翻。

| 文档 | 什么时候查 |
|---|---|
| [偏移量与几何](./reference/offsets.md) | 02 静态侦察时填表；每换机型重测 |
| [产物复用](./reference/artifacts.md) | 想用现成的 APK / ksud，或改了签名要重编 |
| [坑位目录](./reference/pitfalls.md) | 上机前通读一遍；出问题按症状查 |
| [崩溃取证](./reference/errors.md) | 设备崩了、卡 PreLoader、无线重启 |
| [脚本清单](./reference/scripts.md) | 想找「哪条命令对应哪个阶段」 |
| [参考机型](./reference/device-y7s.md) | 对照自己的机型参数 |
| [参考机型 X70](./reference/device-x70.md) | 原语链的原始验证平台，方法与几何常数的出处 |

## 附录

| 文档 | 内容 |
|---|---|
| [委托手册](./appendix/agent-playbook.md) | 把适配交给 agent 的操作规则、已验证结论、prompt 模板 |
| [原始长文](./appendix/original-guide.md) | 上游 ADAPT-KIT-414 的完整适配指引，主线章节的技术出处，含更细的原语链推导 |

## 三条阅读路径

**只想跑通一次（同款机型）**

```
00 → 01 → 03 → 04 → 05 → 06 → 07 → 09
```

02 静态侦察可以跳过：参考机型的偏移量已在 [偏移量表](./reference/offsets.md) 里。

**要移植到别的机型**

```
00 → 01 → 02 → 03 → 04 → 05 → 06 → 07 → 08 → 09
```

02 不可跳。跳过的代价是后面每一章都在猜。

**只想搞清楚原理，不动手**

```
00 → appendix/original-guide.md → reference/offsets.md
```
