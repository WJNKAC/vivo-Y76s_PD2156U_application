# listtest — Y76s 4.14 静态 LIST_HEAD / mutex 自引用回归

目的：验证并记录 Y76s（PD2156 4.14.186+）的 `struct mutex` 布局坑。

## 背景
- Y76s 开启 `CONFIG_RSC_LOCK_BOOST=y`，内核 `struct mutex` 被扩为 48 字节：
  `mutex_lock()` 额外 `strh w8,[x0,#42]`、`mutex_unlock()` 清 `[x0,#42]`，`__mutex_lock()` 还操作 `+40/+42` 的 u16 字段；
  `owner/wait_lock/osq/wait_list` 仍在 0..31。
- 用 Y19 头（`struct mutex` = 32B）`DEFINE_MUTEX` 的模块，多出的写会越界砸到 .data 相邻数据。
  这正是内核版 `kernelpatch.ko` 在 `kp_bypass_kcfi → hook_mem_zalloc → __list_add_valid` 崩溃、
  以及 usbserial/ch341 的 list head 崩溃的根因。

## 测试
- `listtest.c` 用包装对象把 mutex 扩到 48B（`struct { struct mutex m; unsigned long pad[2]; }`），
  init 时打印 `&head/next/prev`、`mutex_lock` 前后、`list_add/list_del` 前后。
- 未 padding（32B）时：`head` 在 `mtx+0x20`，`mutex_lock` 的 `+0x2a` 写正好落在 `head->prev`，`list_add_tail` 在
  `__list_add_valid` oops（pstore 可见）。
- padding 后：`head` 保持自引用，mutex/list 操作正常，模块加载成功（同 `kmload` 配方：CFI 桩 + vermagic/versions 补丁）。

## 构建
```
make -C <Y19 4.14 树> M=$PWD modules ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
  CC=aarch64-linux-gnu-gcc KCFLAGS="-Wno-error -DCONFIG_CFI_CLANG=1 -DCONFIG_CFI_CLANG_SHADOW=1"
# 再经 root-apatch/work/scripts/patch_vermagic2.py + patch_versions_drop.py
```
（仅测试/记录用；未内置进 kernelpatch LKM。LKM 的 `kp_hook_lock` 已按同样方式 padding。）
