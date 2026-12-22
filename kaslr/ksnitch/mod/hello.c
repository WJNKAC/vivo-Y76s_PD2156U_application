#include <linux/module.h>
#include <linux/kernel.h>
static int __init h_init(void){ pr_info("hello_mod: loaded\n"); return 0; }
static void __exit h_exit(void){ pr_info("hello_mod: unloaded\n"); }
module_init(h_init); module_exit(h_exit);
MODULE_LICENSE("GPL");
