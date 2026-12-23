// SPDX-License-Identifier: GPL-2.0
/* gprobe.c — 4.14 PD2156 diagnostic probe: locate the execve syscall entry.
 * Reads sys_call_table at the link-time address derived from the Y76s image
 * (el0_svc: adrp x27, 0xffffff8009ba5000) plus the KASLR slide computed from
 * the runtime _stext symbol.  Also reports which kallsyms names are hidden.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/kallsyms.h>
#include <linux/types.h>
#include <linux/version.h>
#include <linux/init.h>
#include <linux/vermagic.h>

#define LINK_STEXT       0xffffff8008081000UL
#define LINK_SYS_CALL_TABLE 0xffffff8009ba5000UL

/* 4.14 CFI: loader looks this up by name and stores it in mod->cfi_check. */
__attribute__((__used__, __aligned__(4096)))
void __cfi_check(uint64_t id, void *ptr, void *diag)
{
}

static unsigned long lookup(const char *n)
{
	return kallsyms_lookup_name(n);
}

static int __init gprobe_init(void)
{
	unsigned long stext = lookup("_stext");
	unsigned long slide;
	unsigned long *tbl;

	pr_info("gprobe: loaded (vermagic %s)\n", VERMAGIC_STRING);
	if (!stext) {
		pr_err("gprobe: _stext not found\n");
		return -ENOENT;
	}
	slide = stext - LINK_STEXT;
	tbl = (unsigned long *)(LINK_SYS_CALL_TABLE + slide);
	pr_info("gprobe: _stext=%px slide=%#lx table=%px\n",
		(void *)stext, slide, tbl);
	pr_info("gprobe: syscall[63]=%px [221 execve]=%px [281 execveat]=%px\n",
		(void *)tbl[63], (void *)tbl[221], (void *)tbl[281]);
	pr_info("gprobe: syscall[59 execve?]=%px [221-1]=%px\n",
		(void *)tbl[59], (void *)tbl[220]);
	pr_info("gprobe: execve(%px) link=%#lx\n", (void *)tbl[221],
		(unsigned long)tbl[221] - slide);
	pr_info("gprobe: execveat(%px) link=%#lx\n", (void *)tbl[281],
		(unsigned long)tbl[281] - slide);

	pr_info("gprobe: lookup sys_execve=%px do_execve=%px do_execveat_common=%px exec_binprm=%px\n",
		(void *)lookup("sys_execve"), (void *)lookup("do_execve"),
		(void *)lookup("do_execveat_common"), (void *)lookup("exec_binprm"));
	pr_info("gprobe: lookup set_memory_x=%px set_memory_rw=%px __set_fixmap=%px aarch64_insn_patch_text=%px\n",
		(void *)lookup("set_memory_x"), (void *)lookup("set_memory_rw"),
		(void *)lookup("__set_fixmap"), (void *)lookup("aarch64_insn_patch_text"));
	pr_info("gprobe: lookup kallsyms_lookup_name=%px do_execveat_common=%px\n",
		(void *)lookup("kallsyms_lookup_name"), (void *)lookup("do_execveat_common"));

	{
		unsigned long sr = lookup("sys_read");
		unsigned long sw = lookup("sys_write");
		unsigned long start = LINK_SYS_CALL_TABLE + slide - 0x20000;
		int i;
		pr_info("gprobe: sys_read=%px sys_write=%px scan %px..\n",
			(void *)sr, (void *)sw, (void *)start);
		for (i = 0; i < 0x40000 / 8; i++) {
			unsigned long v = ((unsigned long *)start)[i];
			if (v == sr || v == sw)
				pr_info("gprobe: HIT %px at %px (idx %d)\n",
					(void *)v, (void *)&((unsigned long *)start)[i], i);
		}
		for (i = 0; i < 8; i++)
			pr_info("gprobe: tbl[%d]=%px\n", i, (void *)tbl[i]);
		pr_info("gprobe: tbl[63]=%px tbl[93]=%px tbl[172]=%px tbl[221]=%px tbl[281]=%px\n",
			(void *)tbl[63], (void *)tbl[93], (void *)tbl[172],
			(void *)tbl[221], (void *)tbl[281]);
	}
	{
		unsigned long stub_lo = 0xffffff8008084d34UL + slide;
		unsigned long stub_hi = 0xffffff8008085000UL + slide;
		unsigned long lit = *(unsigned long *)(0xffffff8008084cf8UL + slide);
		unsigned long *t2 = (unsigned long *)lit;
		int i, n = 0;

		pr_info("gprobe: literal[0x8084cf8]=%px\n", (void *)lit);
		if (lit && (lit >> 48) == 0xffff) {
			for (i = 0; i < 24; i++)
				pr_info("gprobe: t2[%d]=%px link=%#lx\n", i,
					(void *)t2[i], (unsigned long)t2[i] - slide);
		}
		for (i = 0; i < 435; i++) {
			unsigned long v = tbl[i];
			if (v >= stub_lo && v < stub_hi) {
				pr_info("gprobe: stub-syscall idx=%d slot=%#lx\n", i,
					(v - (0xffffff8008084d34UL + slide)) / 8);
				n++;
			}
		}
		pr_info("gprobe: stub syscall count=%d\n", n);
	}
	return 0;
}

static void __exit gprobe_exit(void)
{
}

module_init(gprobe_init);
module_exit(gprobe_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("labs");
MODULE_DESCRIPTION("gprobe: locate execve syscall entry on Y76s 4.14");
