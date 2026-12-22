/* futex_timing.c — KernelSnitch 风格基线：测 futex 哈希桶操作时延
 * 原理：futex 哈希表桶索引 = H(uaddr, mm)。对固定 uaddr 反复
 * FUTEX_WAKE/FUTEX_WAIT 测时延；若桶位置与内核热对象冲突，时延出现离群。
 * 本程序只做基线：同一 uaddr 的时延分布 + 不同 uaddr 的均值对比。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <linux/futex.h>
#include <sched.h>
#include <errno.h>

static inline uint64_t rd_ns(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000000ull+t.tv_nsec; }

static int fw(uint32_t *u, int op, uint32_t val, uint64_t to_ns){
    struct timespec ts={ .tv_sec=(time_t)(to_ns/1000000000ull), .tv_nsec=(long)(to_ns%1000000000ull) };
    return syscall(__NR_futex, u, op, val, &ts, NULL, 0);
}

int main(int argc, char**argv){
    cpu_set_t s; CPU_ZERO(&s); CPU_SET(0,&s); sched_setaffinity(0,sizeof(s),&s);
    const int N=2000;
    uint64_t buf[N];
    /* 基线：同一地址的 WAKE 时延（桶锁已空） */
    uint32_t *u = (uint32_t*)0x10000000;
    void *p = (void*)0x10000000;
    if (mmap(p, 0x1000, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED, -1,0)==MAP_FAILED){ perror("mmap"); return 1; }
    for (int i=0;i<N;i++){
        uint64_t t0=rd_ns();
        syscall(__NR_futex, u, FUTEX_WAKE, 1, NULL, NULL, 0);
        buf[i]=rd_ns()-t0;
    }
    /* 统计 */
    uint64_t mn=~0ull, mx=0, sum=0;
    for(int i=0;i<N;i++){ if(buf[i]<mn)mn=buf[i]; if(buf[i]>mx)mx=buf[i]; sum+=buf[i]; }
    printf("same-addr WAKE: min=%llu avg=%llu max=%llu (n=%d)\n",(unsigned long long)mn,(unsigned long long)(sum/N),(unsigned long long)mx,N);
    /* 不同地址：每 0x1000 偏移，测 64 个 */
    printf("addr-scan:");
    for(int k=0;k<64;k++){
        uint32_t *a=(uint32_t*)(0x10000000ull + (uint64_t)k*0x1000);
        if (mmap(a,0x1000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0)==MAP_FAILED) continue;
        uint64_t t=0; for(int i=0;i<200;i++){ uint64_t t0=rd_ns(); syscall(__NR_futex,a,FUTEX_WAKE,1,NULL,NULL,0); t+=rd_ns()-t0; }
        printf(" %llu",(unsigned long long)(t/200));
    }
    printf("\n");
    return 0;
}
