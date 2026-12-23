// SPDX-License-Identifier: GPL-2.0-or-later
/* PD2156 / 4.14 compat helpers (linked into kernelpatch.ko). */
#include <linux/version.h>
#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 17, 0)
#include <linux/sched.h>
#include <linux/compiler.h>

/* Y76s kernel has CONFIG_RSC_RCU_LOCK_INLINE=y: rcu_read_lock() is inlined and
 * __rcu_read_lock is NOT present/exported. Provide the equivalent body so the
 * module has a local definition instead of an unresolved UND symbol. */
void __rcu_read_lock(void)
{
	current->rcu_read_lock_nesting++;
	barrier();
}
#endif
