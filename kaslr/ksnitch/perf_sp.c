/* perf_sp.c — 用 perf SAMPLE_REGS_INTR 读线程的内核 SP，算出 stack_base
 * 目标：Y76s (MT6833, 4.14.186, THREAD_SIZE=0x4000)
 * 依据：refs/4.14-GhostLock-Root/src/measure_y7s.c
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static long perf_open(struct perf_event_attr *a) {
    return syscall(__NR_perf_event_open, a, 0, -1, -1, 0);
}

int main(void) {
    struct perf_event_attr a;
    int fd, pgsz;
    void *ring;
    volatile struct perf_event_mmap_page *mp;
    unsigned char *base;
    uint64_t mask;
    uint64_t tail = 0;
    int seen = 0, kern = 0;
    uint64_t sp_min = ~0ULL, sp_max = 0;

    memset(&a, 0, sizeof(a));
    a.size = sizeof(a);
    a.type = PERF_TYPE_SOFTWARE;
    a.config = PERF_COUNT_SW_CPU_CLOCK;
    a.sample_period = 10000;
    a.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_TID | PERF_SAMPLE_REGS_INTR;
    a.sample_regs_intr = (1ULL << 31 /*SP*/) | (1ULL << 32 /*PC*/);
    a.exclude_kernel = 0;
    a.watermark = 1;
    a.wakeup_watermark = 1;

    fd = (int)perf_open(&a);
    if (fd < 0) { printf("PERF open errno=%d\n", errno); return 1; }
    pgsz = (int)sysconf(_SC_PAGESIZE);
    ring = mmap(NULL, 3 * pgsz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ring == MAP_FAILED) { printf("PERF mmap errno=%d\n", errno); return 1; }
    mp = (volatile struct perf_event_mmap_page *)ring;
    base = (unsigned char *)ring + pgsz;
    mask = (uint64_t)(2 * pgsz - 1);
    printf("PERF ok pgsz=%d\n", pgsz); fflush(stdout);

    /* 制造一批内核样本：反复 getpid（浅 syscall）+ 偶尔 mmap */
    for (int round = 0; round < 4000; round++) {
        syscall(SYS_getpid);
        if ((round & 7) == 0) { void *p = mmap(NULL, 4096, PROT_READ|PROT_WRITE,
                                              MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
                                if (p != MAP_FAILED) munmap(p, 4096); }
        if ((round & 63) == 0) {
            uint64_t head;
            __sync_synchronize();
            head = mp->data_head;
            __sync_synchronize();
            while (tail != head) {
                uint64_t off = tail & mask;
                unsigned char rec[64];
                size_t first = (size_t)(2 * pgsz) - (size_t)off;
                struct { uint32_t type; uint16_t misc; uint16_t size; } h;
                if (first > sizeof(rec)) first = sizeof(rec);
                memcpy(rec, base + off, first);
                if (first < sizeof(rec)) memcpy(rec + first, base, sizeof(rec) - first);
                memcpy(&h, rec, sizeof(h));
                if (h.size < 8 || h.size > sizeof(rec)) break;
                if (h.type == PERF_RECORD_SAMPLE && h.size >= 48) {
                    uint64_t ip, sp, abi, tidw;
                    memcpy(&ip,  rec + 8, 8);
                    memcpy(&tidw, rec + 16, 8);
                    memcpy(&abi, rec + 24, 8);
                    memcpy(&sp,  rec + 32, 8);
                    seen++;
                    if (seen < 6)
                        printf("PERF rec ip=%#llx tidw=%#llx abi=%llu sp=%#llx\n",
                               (unsigned long long)ip, (unsigned long long)tidw,
                               (unsigned long long)abi, (unsigned long long)sp);
                    if (abi == 2 && sp >= 0xFFFFFF8000000000ULL) {
                        kern++;
                        if (sp < sp_min) sp_min = sp;
                        if (sp > sp_max) sp_max = sp;
                        if (kern == 1)
                            printf("PERF first_kern ip=%#llx sp=%#llx\n",
                                   (unsigned long long)ip, (unsigned long long)sp);
                    }
                }
                tail += h.size;
            }
            mp->data_tail = tail;
        }
    }
    printf("PERF samples_total=%d kernel=%d\n", seen, kern);
    if (kern) {
        printf("PERF sp_min=%#llx sp_max=%#llx\n",
               (unsigned long long)sp_min, (unsigned long long)sp_max);
        printf("PERF stack_base(min)=%#llx\n", (unsigned long long)(sp_min & ~0x3FFFULL));
        printf("PERF stack_base(max)=%#llx\n", (unsigned long long)(sp_max & ~0x3FFFULL));
        printf("PERF W_guess=%#llx  (= stack_base + 0x3CE0)\n",
               (unsigned long long)((sp_min & ~0x3FFFULL) + 0x3CE0ULL));
    }
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    munmap(ring, 3 * pgsz);
    close(fd);
    return kern ? 0 : 2;
}
