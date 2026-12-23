// SPDX-License-Identifier: GPL-2.0
/* listtest.c — verify whether a module's static LIST_HEAD/DEFINE_MUTEX
 * self-referential .data relocations work on Y76s (4.14.186+, CFI). */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/init.h>
#include <linux/vermagic.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/version.h>

__attribute__((__used__, __aligned__(4096)))
void __cfi_check(uint64_t id, void *ptr, void *diag)
{
}

static LIST_HEAD(lt_head);
/* Y76s struct mutex is 48 bytes (RSC lock-boost writes u16 at +40/+42). */
struct lt_mutex_storage {
	struct mutex m;
	unsigned long pad[2];
};
static struct lt_mutex_storage lt_mtx_storage = {
	.m = __MUTEX_INITIALIZER(lt_mtx_storage.m),
};
#define lt_mtx (lt_mtx_storage.m)
/* keep the old inspection prints on the real padded object */
#define lt_mtx_size sizeof(lt_mtx_storage)

struct lt_node {
	struct list_head list;
	int v;
};

static int __init lt_init(void)
{
	struct lt_node *n;

	pr_info("listtest: loaded (vermagic %s)\n", VERMAGIC_STRING);
	pr_info("listtest: head=%px next=%px prev=%px mtx=%px storage_size=%zu real_mutex_size=%zu\n",
		&lt_head, lt_head.next, lt_head.prev, &lt_mtx, lt_mtx_size, sizeof(struct mutex));
	pr_info("listtest: list_empty=%d\n", list_empty(&lt_head));
	mutex_lock(&lt_mtx);
	pr_info("listtest: after mutex_lock head.next=%px prev=%px\n",
		lt_head.next, lt_head.prev);
	mutex_unlock(&lt_mtx);
	pr_info("listtest: after mutex_unlock head.next=%px prev=%px\n",
		lt_head.next, lt_head.prev);

	n = kzalloc(sizeof(*n), GFP_KERNEL);
	if (!n)
		return -ENOMEM;
	pr_info("listtest: node=%px before list_add head.prev=%px\n", n, lt_head.prev);
	list_add_tail(&n->list, &lt_head);
	pr_info("listtest: after list_add head.next=%px head.prev=%px n.next=%px n.prev=%px\n",
		lt_head.next, lt_head.prev, n->list.next, n->list.prev);
	list_del(&n->list);
	pr_info("listtest: after list_del head.next=%px head.prev=%px\n",
		lt_head.next, lt_head.prev);
	kfree(n);
	pr_info("listtest: done\n");
	return 0;
}

static void __exit lt_exit(void)
{
}

module_init(lt_init);
module_exit(lt_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("labs");
MODULE_DESCRIPTION("listtest: static LIST_HEAD/mutex self-reference test (Y76s 4.14)");
