/* testko_cfi — 在最小模块里放一个全局 __cfi_check 桩
 *
 * 目的：验证 loader 会按名字找模块符号 __cfi_check 并写入 mod+0xE8；
 *       __cfi_slowpath 调用它返回后，继续执行真正的 init_module。
 * 注意：空函数 = 对该模块的 CFI 检查全部放行（fops/ioctl/exit 等），仅实验用。
 */
#include <linux/module.h>

__attribute__((__used__, __aligned__(4096)))
void __cfi_check(unsigned long id, void *ptr, void *diag)
{
}

static int __init testko_init(void)
{
	return 0;
}

static void __exit testko_exit(void)
{
}

module_init(testko_init);
module_exit(testko_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("minimal module with __cfi_check stub probe");
MODULE_VERSION("0.1");
