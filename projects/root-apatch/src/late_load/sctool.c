/* sctool - KernelPatch supercall helper (Y76s 4.14 path), freestanding.
 *  (no args)      : HELLO   (SUPERCALL_HELLO 0x1000) -> magic 0x11581158
 *  reset <path>   : SUPERCALL_SU_RESET_PATH 0x1111
 *  ver            : KERNELPATCH_VER 0x1008
 *  kver           : KERNEL_VER 0x1009
 * syscall 45 is the LKM's supercall hook.
 */
typedef unsigned long u64;
static long sc(long nr, long a0, long a1, long a2, long a3)
{
	register long x0 __asm__("x0") = a0, x1 __asm__("x1") = a1,
		      x2 __asm__("x2") = a2, x3 __asm__("x3") = a3,
		      x8 __asm__("x8") = nr;
	__asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x8) : "memory");
	return x0;
}
static long slen(const char *s) { long n = 0; while (s[n]) n++; return n; }
static int seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
static void puts(const char *s) { sc(64, 1, (long)s, slen(s), 0); }
static void puthex(u64 v)
{
	char b[19];
	const char *h = "0123456789abcdef";
	int i;
	b[0] = '0'; b[1] = 'x';
	for (i = 0; i < 16; i++) b[2 + i] = h[(v >> (60 - 4 * i)) & 15];
	b[18] = '\n';
	sc(64, 1, (long)b, 19, 0);
}
void sctool_main(u64 *sp)
{
	long argc = (long)sp[0];
	char **argv = (char **)(sp + 1);
	long rc = 0;
	if (argc >= 3 && seq(argv[1], "reset") == 0) {
		puts("RESET ");
		puthex((u64)argv[2]);
		rc = sc(45, 0, 0x1111, (long)argv[2], 0);
		puts("RC ");
		puthex((u64)rc);
	} else if (argc >= 2 && seq(argv[1], "ver") == 0) {
		rc = sc(45, 0, 0x1008, 0, 0);
		puts("KPVER ");
		puthex((u64)rc);
	} else if (argc >= 2 && seq(argv[1], "kver") == 0) {
		rc = sc(45, 0, 0x1009, 0, 0);
		puts("KVER ");
		puthex((u64)rc);
	} else {
		rc = sc(45, 0, 0x1000, 0, 0);
		puts("HELLO ");
		puthex((u64)rc);
		rc = (rc == 0x11581158L) ? 0 : 1;
	}
	sc(93, rc, 0, 0, 0);
	for (;;) {}
}
__asm__(".global _start\n.type _start,%function\n_start:\n mov x0, sp\n bl sctool_main\n");
