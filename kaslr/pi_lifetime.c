/* pi_lifetime.c — B 对照实验：测 pi_blocked_on 的存活窗口
 * 方法：主线程持 PI futex；helper 线程 LOCK_PI 阻塞；
 *      主线程在固定延迟后 sched_setattr(helper_tid) —— 若 pi_blocked_on 非空，
 *      会走 rt_mutex_adjust_pi 的链（耗时变长）；解锁后再测一次作为对照。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <linux/futex.h>
#include <sched.h>
#include <pthread.h>
#include <errno.h>

static uint32_t *f;
static volatile int helper_tid = 0, helper_ready = 0, helper_got = 0;

static inline uint64_t ns(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000000ull+t.tv_nsec; }
static long fop(uint32_t *u,int op,uint32_t v){ return syscall(__NR_futex,u,op,v,NULL,NULL,0); }
static long sattr(int tid,int nice){
    struct sched_attr { uint32_t size, policy; uint64_t flags; int32_t nice; uint32_t prio; uint64_t rb, dl, dp, up; } a;
    memset(&a,0,sizeof a); a.size=sizeof a; a.nice=nice;
    return syscall(__NR_sched_setattr,(pid_t)tid,&a,0);
}
static void *helper(void *x){
    (void)x;
    helper_tid=(int)syscall(__NR_gettid);
    __atomic_store_n(&helper_ready,1,__ATOMIC_RELEASE);
    struct timespec ts; clock_gettime(CLOCK_REALTIME,&ts); ts.tv_sec+=3;
    long r=syscall(__NR_futex,f,FUTEX_LOCK_PI,0,&ts,NULL,0);
    helper_got=(r==0);
    return NULL;
}
int main(void){
    f=(uint32_t*)mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    *f=0;
    long r=fop(f,FUTEX_LOCK_PI,0); if(r){ perror("lock"); return 1; }
    pthread_t th; pthread_create(&th,NULL,helper,NULL);
    while(!__atomic_load_n(&helper_ready,__ATOMIC_ACQUIRE)) usleep(100);
    usleep(20000);  /* 让 helper 进入阻塞 */
    printf("BEFORE unlock: tid=%d\n",helper_tid);
    for(int i=0;i<3;i++){ uint64_t t0=ns(); long s=sattr(helper_tid,-5); uint64_t d=ns()-t0;
        printf("  pre  setattr[%d] ret=%ld errno=%d dur=%llu ns\n",i,s,errno,(unsigned long long)d); }
    fop(f,FUTEX_UNLOCK_PI,0);
    usleep(50000);  /* helper 拿到锁 */
    printf("AFTER unlock: got=%d\n",helper_got);
    for(int i=0;i<3;i++){ uint64_t t0=ns(); long s=sattr(helper_tid,-6); uint64_t d=ns()-t0;
        printf("  post setattr[%d] ret=%ld errno=%d dur=%llu ns\n",i,s,errno,(unsigned long long)d); }
    pthread_join(th,NULL);
    return 0;
}
