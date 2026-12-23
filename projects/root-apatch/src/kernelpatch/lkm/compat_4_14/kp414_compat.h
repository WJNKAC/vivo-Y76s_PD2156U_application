/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * kp414_compat.h — KernelPatch LKM / vivo Y76s PD2156 (4.14.186, arm64) 兼容层
 *
 * 注入：Kbuild 开关 CONFIG_KP_414_COMPAT=y（-include 强制包含）。
 * 参照 OPPO A5 的 4.9 兼容层（lkm/compat_4_9/kp49_compat.h）与 vivo Y66i 记录。
 * 4.14 与 4.9 的差异：kernel_read/kernel_write 已是 5.x 签名（无需适配）、
 * 有 linux/bits.h & linux/sched/task.h、有 p4d、有 kvzalloc。
 */
#ifndef _KP414_COMPAT_H
#define _KP414_COMPAT_H

#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 20, 0)
#error "kp414_compat.h must only be used with Linux < 4.20 (this device is 4.14.186)"
#endif

#include <linux/types.h>
#include <linux/compiler.h>
#include <linux/fs.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/pid.h>
#include <linux/kallsyms.h>
#include <linux/uaccess.h>
#include <asm/pgtable-hwdef.h>

/* 1. 5.x 才有的宏/伪关键字 */
#ifndef MODULE_IMPORT_NS
#define MODULE_IMPORT_NS(ns)
#endif
#ifndef fallthrough
#define fallthrough ((void)0)
#endif
#ifndef __nocfi
#define __nocfi
#endif

/* 2. copy_to_kernel_nofault（4.15+）→ 4.14 的 probe_kernel_write */
#ifndef copy_to_kernel_nofault
#define copy_to_kernel_nofault(dst, src, n) probe_kernel_write((dst), (src), (n))
#endif

/* 3. find_get_task_by_vpid（5.x 带 refcount）→ 4.14 用导出的 find_vpid/pid_task
 *    KP accctl.c 后面有 put_task_struct()，所以这里必须 get_task_struct()。 */
static inline struct task_struct *kp414_find_get_task_by_vpid(pid_t nr)
{
	struct task_struct *t;
	struct pid *p;

	rcu_read_lock();
	p = find_vpid(nr);
	t = p ? pid_task(p, PIDTYPE_PID) : NULL;
	if (t)
		get_task_struct(t);
	rcu_read_unlock();
	return t;
}
#define find_get_task_by_vpid(pid) kp414_find_get_task_by_vpid((pid))

/* 4b. task_work_add(4.14 第三参是 bool notify；5.9+ 是 enum task_work_notify_mode) */
#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 9, 0)
enum task_work_notify_mode { TWA_RESUME = 0, TWA_SIGNAL = 1 };
#endif

/* 4. 4.14 arm64 没有 __pte_to_phys（KP patch_memory 的页表遍历用到） */
#ifndef __pte_to_phys
#define __pte_to_phys(pte) (pte_val(pte) & PHYS_MASK)
#endif

/* 5. 4.14 没有 PTE_GP（armv8.5-BTI；本机 Cortex-A55 无） */
#ifndef PTE_GP
#define PTE_GP 0UL
#endif

#endif /* _KP414_COMPAT_H */
