// SPDX-License-Identifier: GPL-2.0
/* sugate.c — lift the vivo anti-root "su" exec gate on Y76s (4.14.186+).
 *
 * The vendor exec path (do_execveat_common) calls two hidden checks:
 *   0x8664dc0 (pre-lookup)  -> 0x8664e64: basename == "su" -> predicate()
 *   0x8664ec4 (post-open)   -> dentry name == "su"        -> predicate()
 * Both turn a non-zero predicate() into -1 via `csetm w0, ne`.
 * We patch those two instructions (link 0xffffff8008664ebc and
 * 0xffffff8008664f38) from `csetm w0, ne` (0x5a9f03e0) to
 * `mov w0, wzr` (0x2a1f03e0), so the su branch never denies.
 *
 * Kernel text is RO (STRICT_KERNEL_RWX; linear alias also RO), and there is
 * no kprobes/ftrace/set_memory_rw, so we walk TTBR1 page tables, clear the
 * AP[2] read-only bit of the leaf, write the instructions, restore the
 * descriptor, then flush TLB and I-cache.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/kallsyms.h>
#include <linux/types.h>
#include <linux/init.h>
#include <linux/vermagic.h>
#include <linux/mm.h>
#include <linux/printk.h>
#include <asm/memory.h>
#include <asm/cacheflush.h>

#define LINK_STEXT        0xffffff8008081000UL
#define LINK_GATE_A       0xffffff8008664ebcUL
#define LINK_GATE_B       0xffffff8008664f38UL
#define INSN_CSETM_NE     0x5a9f03e0u
#define INSN_MOV_W0_ZR    0x2a1f03e0u
#define PHYSMASK          0x0000fffffffff000UL

__attribute__((__used__, __aligned__(4096)))
void __cfi_check(uint64_t id, void *ptr, void *diag)
{
}

static inline unsigned long read_ttbr1(void)
{
	unsigned long v;
	asm volatile("mrs %0, ttbr1_el1" : "=r"(v));
	return v;
}

static inline void flush_tlb_all_local(void)
{
	asm volatile("dsb ishst\n"
		     "tlbi vmalle1is\n"
		     "dsb ish\n"
		     "isb\n" ::: "memory");
}

static inline void flush_icache_all_local(void)
{
	asm volatile("dsb ish\n"
		     "ic ialluis\n"
		     "dsb ish\n"
		     "isb\n" ::: "memory");
}

/* Walk the 39-bit / 4K / 3-level TTBR1 tables for @va.
 * Returns the leaf descriptor pointer (pte or pmd block) and sets *is_block. */
static unsigned long *walk_leaf(unsigned long va, int *is_block)
{
	unsigned long pgd_pa = read_ttbr1() & PHYSMASK;
	u64 *l0, *l1;
	u64 e0, e1;

	l0 = (u64 *)__phys_to_virt((phys_addr_t)pgd_pa);
	e0 = l0[(va >> 30) & 0x1ffULL];
	if ((e0 & 3) != 3) {
		pr_err("sugate: pgd entry not table: %016llx\n", (u64)e0);
		return NULL;
	}
	l1 = (u64 *)__phys_to_virt((phys_addr_t)(e0 & PHYSMASK));
	e1 = l1[(va >> 21) & 0x1ffULL];
	if ((e1 & 3) == 1) {
		*is_block = 1;
		return (unsigned long *)&l1[(va >> 21) & 0x1ffULL];
	}
	if ((e1 & 3) != 3) {
		pr_err("sugate: pmd entry not table/block: %016llx\n", (u64)e1);
		return NULL;
	}
	*is_block = 0;
	return (unsigned long *)&((u64 *)__phys_to_virt((phys_addr_t)(e1 & PHYSMASK)))[(va >> 12) & 0x1ffULL];
}

static int patch_two(unsigned long slide)
{
	unsigned long va_a = LINK_GATE_A + slide;
	unsigned long va_b = LINK_GATE_B + slide;
	unsigned long page_va = va_a & ~0xfffUL;
	unsigned long *leaf;
	u64 saved, expect_phys, got_phys;
	int block = 0, rc = 0;

	pr_info("sugate: gateA=%px gateB=%px page=%px\n",
		(void *)va_a, (void *)va_b, (void *)page_va);
	pr_info("sugate: before A=%08x B=%08x (expect csetm %08x)\n",
		*(volatile u32 *)va_a, *(volatile u32 *)va_b, INSN_CSETM_NE);

	if (*(volatile u32 *)va_a == INSN_MOV_W0_ZR &&
	    *(volatile u32 *)va_b == INSN_MOV_W0_ZR) {
		pr_info("sugate: already patched\n");
		return 0;
	}
	if (*(volatile u32 *)va_a != INSN_CSETM_NE ||
	    *(volatile u32 *)va_b != INSN_CSETM_NE) {
		pr_err("sugate: unexpected instruction bytes, refuse to patch\n");
		return -EINVAL;
	}

	leaf = walk_leaf(va_a, &block);
	if (!leaf) {
		pr_err("sugate: page-table walk failed\n");
		return -ENOENT;
	}
	saved = *leaf;
	got_phys = saved & PHYSMASK;
	expect_phys = (va_a - kimage_voffset) & ~0xfffUL;
	pr_info("sugate: leaf=%px block=%d desc=%016llx phys=%#lx expect=%#lx\n",
		(void *)leaf, block, (u64)saved, got_phys, expect_phys);
	if (block) {
		if ((got_phys & ~0x1fffffUL) != (expect_phys & ~0x1fffffUL)) {
			pr_err("sugate: block phys mismatch, refuse to patch\n");
			return -EINVAL;
		}
	} else if (got_phys != expect_phys) {
		pr_err("sugate: phys mismatch, refuse to patch\n");
		return -EINVAL;
	}

	/* make the leaf writable (clear AP[2], bit 7) */
	WRITE_ONCE(*leaf, saved & ~(1UL << 7));
	flush_tlb_all_local();

	WRITE_ONCE(*(volatile u32 *)va_a, INSN_MOV_W0_ZR);
	WRITE_ONCE(*(volatile u32 *)va_b, INSN_MOV_W0_ZR);

	/* restore descriptor */
	WRITE_ONCE(*leaf, saved);
	flush_tlb_all_local();
	flush_icache_range(va_a, va_a + 4);
	if ((va_b & ~0xfffUL) == page_va)
		flush_icache_range(va_b, va_b + 4);
	flush_icache_all_local();

	if (*(volatile u32 *)va_a != INSN_MOV_W0_ZR ||
	    *(volatile u32 *)va_b != INSN_MOV_W0_ZR) {
		pr_err("sugate: verify failed after patch\n");
		rc = -EIO;
	}
	pr_info("sugate: after A=%08x B=%08x rc=%d\n",
		*(volatile u32 *)va_a, *(volatile u32 *)va_b, rc);
	return rc;
}

static int __init sugate_init(void)
{
	unsigned long stext, slide;

	pr_info("sugate: loaded (vermagic %s)\n", VERMAGIC_STRING);
	stext = kallsyms_lookup_name("_stext");
	if (!stext) {
		pr_err("sugate: _stext not found\n");
		return -ENOENT;
	}
	slide = stext - LINK_STEXT;
	pr_info("sugate: _stext=%px slide=%#lx\n", (void *)stext, slide);
	return patch_two(slide);
}

static void __exit sugate_exit(void)
{
	pr_info("sugate: unloaded (patch left in place)\n");
}

module_init(sugate_init);
module_exit(sugate_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("labs");
MODULE_DESCRIPTION("sugate: lift vivo su exec gate on Y76s 4.14");
