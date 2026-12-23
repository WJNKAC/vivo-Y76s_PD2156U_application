/* CFI stub: 全局已定义、4K 对齐的 __cfi_check（让本模块的 CFI 检查全部通过）
 * 机制见 ../README.md：loader 找 __cfi_check → mod+0xE8；
 * add_module_to_shadow 要求 cfi_check 4K 对齐；slowpath 调用它并返回后继续。
 */
#include <linux/module.h>

__attribute__((__used__, __aligned__(4096)))
void __cfi_check(unsigned long id, void *ptr, void *diag)
{
}
