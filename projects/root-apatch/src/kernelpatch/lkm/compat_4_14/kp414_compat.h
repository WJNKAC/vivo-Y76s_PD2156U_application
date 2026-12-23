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
#include <linux/cred.h>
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

/* 6. Y76s (PD2156 4.14.186+) task_struct offsets — derived from the Y76s
 * kernel image (do NOT use the Y19 header values):
 *   cred                         0x638  prepare_creds: memcpy(new,[current,#1592],176)
 *   sighand                      0x830  __lock_task_sighand: ldr x21,[x0,#2096]
 *   seccomp (mode)               0x898  __secure_computing: ldr w9,[current,#2200]
 *   rcu_read_lock_nesting        0x4a8  __task_pid_nr_ns: [current,#1192]
 *   stack                        0x70   __secure_computing: current->stack + 0x3fd8
 * flags stays 0x44 (same as Y19).  struct cred differs in size (176 vs 168,
 * +8 bytes before the trailing union) but all cred fields used here
 * (uid..fsgid, caps, security@120, user@128, user_ns@136, group_info@144)
 * keep the Y19 offsets, so cred accessors need no change.
 */
#define KP414_TASK_CRED        0x638UL
#define KP414_TASK_SIGHAND     0x830UL
#define KP414_TASK_SECCOMP     0x898UL
#define KP414_TASK_RCU_NEST    0x4a8UL
#define KP414_TASK_STACK       0x70UL

/* task->stack drives task_pt_regs()/current_user_stack_pointer()/KPM; the
 * Y19 headers read +0x38 (Y76s has it at +0x70). */
#undef task_stack_page
#define task_stack_page(task) \
	((void *)(*(void * const *)((char *)(task) + KP414_TASK_STACK)))

static inline const struct cred *kp414_current_cred(void)
{
	return *(const struct cred * const *)((const char *)current + KP414_TASK_CRED);
}
/* current_cred() expands current->cred; override it so current_uid()/
 * current_user_ns() etc. (macro expansions at use site) follow. */
#undef current_cred
#define current_cred() kp414_current_cred()

static inline struct sighand_struct *kp414_current_sighand(void)
{
	return *(struct sighand_struct * const *)((const char *)current + KP414_TASK_SIGHAND);
}
static inline int *kp414_current_seccomp_mode_p(void)
{
	return (int *)((char *)current + KP414_TASK_SECCOMP);
}
static inline int *kp414_current_rcu_nest_p(void)
{
	return (int *)((char *)current + KP414_TASK_RCU_NEST);
}

/* 7. Y76s thread_info layout differs from the Y19 headers:
 *      flags         0x00
 *      addr_limit    0x40   (strncpy_from_user: ldr x8,[current,#64])
 *      preempt_count 0x50   (_raw_spin_lock: ldr w9,[current,#80])
 * The inline access_ok/copy_to_user/copy_from_user bodies from the Y19
 * headers are compiled with the wrong addr_limit offset (Y19 +0x8), which
 * makes copy_to_user() always fail (e.g. sucompat's filename rewrite).
 * Override them with versions using the Y76s offset.  strncpy_from_user is a
 * real kernel function and is unaffected.
 */
#define KP414_THREAD_ADDR_LIMIT 0x40UL
static inline unsigned long kp414_addr_limit(void)
{
	return *(unsigned long *)((char *)current + KP414_THREAD_ADDR_LIMIT);
}
/* Y76s user pointers may carry a TBI top-byte tag (Android arm64, e.g. mksh
 * passes 0xb4... argv pointers). The kernel's own uaccess strips it the same
 * way (strncpy_from_user: lsl #8 / asr #8); access_ok must compare the
 * untagged address. */
static inline unsigned long kp414_untag(unsigned long addr)
{
	return (unsigned long)((long)addr << 8 >> 8);
}
static inline bool kp414_access_ok(unsigned long addr, unsigned long size)
{
	unsigned long limit = kp414_addr_limit();
	unsigned long uaddr = kp414_untag(addr);

	return ((unsigned __int128)uaddr + size) <= ((unsigned __int128)limit + 1);
}
#undef access_ok
#define access_ok(type, addr, size) kp414_access_ok((unsigned long)(addr), (unsigned long)(size))

static inline unsigned long kp414_copy_to_user(void __user *to, const void *from,
					       unsigned long n)
{
	if (!kp414_access_ok((unsigned long)to, n))
		return n;
	return __arch_copy_to_user((void __user *)kp414_untag((unsigned long)to),
				   from, n);
}
static inline unsigned long kp414_copy_from_user(void *to, const void __user *from,
						 unsigned long n)
{
	if (!kp414_access_ok((unsigned long)from, n))
		return n;
	return __arch_copy_from_user(to,
				     (const void __user *)kp414_untag((unsigned long)from), n);
}
#undef copy_to_user
#define copy_to_user(to, from, n) kp414_copy_to_user((to), (from), (n))
#undef copy_from_user
#define copy_from_user(to, from, n) kp414_copy_from_user((to), (from), (n))

#endif /* _KP414_COMPAT_H */
