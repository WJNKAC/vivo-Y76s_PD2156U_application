/* testko — 最小可加载模块（不导入任何内核符号）
 *
 * 目的：验证「模块能被 insmod 接受」这一件事本身。
 *   · 不调用任何内核函数 ⇒ __versions 为空 ⇒ 无 CRC 检查
 *   · init 只 return 0，exit 空 ⇒ 无符号依赖
 */
#include <linux/module.h>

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
MODULE_DESCRIPTION("minimal loadable module probe");
MODULE_VERSION("0.1");
