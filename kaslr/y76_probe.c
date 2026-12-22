/* y76_probe.c — Y76s 可观测性探针：
 * EDEADLK 后用 pselect 把 W->lock 写成 0xdead...，链访问它会 oops → MTKLogger 有记录
 * pselect 布局（Y76s）：bits 在 0x3cb0，W 在 0x3ce0，W->lock(word7) = bits+0x68 = global word 13
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <sched.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/select.h>
#include <linux/futex.h>
#include <time.h>

#define NFDS 320
#define GWORD_LOCK 13            /* global word index for W->lock (shift=6, word 7) */

static volatile uint32_t *f_target,*f_wait,*f_chain;
static volatile int waiter_ready, owner_started, waiter_waiting, done_edeadlk, waiter_tid;
static long fop(volatile uint32_t *u,int op,uint32_t val,void*to,void*u2,uint32_t v3){
  return syscall(SYS_futex,u,op,val,to,u2,v3);
}
struct sched_attr_k { uint32_t size, sched_policy; uint64_t sched_flags; int32_t sched_nice; uint32_t sched_priority; uint64_t r,d,p; };

/* 把 value 写到全局 word w（nfds=320 → 每集合 320 bit）*/
static void put_gword(fd_set *in, fd_set *out, fd_set *ex, int words_per_set, int w, uint64_t value){
  (void)words_per_set;
  int global_bit = w * 64;
  int set = global_bit / (NFDS);
  int bit  = global_bit % (NFDS);
  for (int i = 0; i < 64; i++) {
    if (!((value >> i) & 1ULL)) continue;
    int b = bit + i;
    if (b >= NFDS) break;
    if (set == 0) FD_SET(b, in);
    else if (set == 1) FD_SET(b, out);
    else FD_SET(b, ex);
  }
}

static void *waiter_thread(void *x){
  (void)x;
  waiter_tid = gettid();
  fop(f_chain,FUTEX_LOCK_PI,0,NULL,NULL,0);
  waiter_ready=1;
  while(!owner_started) usleep(1000);
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); ts.tv_sec+=3;
  waiter_waiting=1;
  long w=fop(f_wait,FUTEX_WAIT_REQUEUE_PI,0,&ts,(void*)f_target,0);
  printf("W: wait ret=%ld errno=%d tid=%d\n",w,errno,gettid()); fflush(stdout);
  while(!done_edeadlk){ for(volatile int i=0;i<20000;i++); }
  /* 用 pselect 写 W->lock = 0xdead000000000038 */
  {
    fd_set in, out, ex; FD_ZERO(&in); FD_ZERO(&out); FD_ZERO(&ex);
    put_gword(&in,&out,&ex,5,GWORD_LOCK,0xdead000000000038ULL);
    struct timespec pts={0,1000000};
    long pr=syscall(SYS_pselect6, NFDS, &in,&out,&ex,&pts,NULL);
    (void)pr;
  }
  /* 之后绝不调用任何 syscall */
  while(1){ for(volatile int i=0;i<20000;i++); }
  return NULL;
}
static void *owner_thread(void *x){
  (void)x;
  fop(f_target,FUTEX_LOCK_PI,0,NULL,NULL,0);
  while(!waiter_ready) usleep(1000);
  owner_started=1;
  fop(f_chain,FUTEX_LOCK_PI,0,NULL,NULL,0);
  return NULL;
}
int main(void){
  f_target=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  f_wait  =mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  f_chain =mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  *f_target=0;*f_wait=0;*f_chain=0;
  pthread_t tw,to;
  pthread_create(&tw,NULL,waiter_thread,NULL);
  pthread_create(&to,NULL,owner_thread,NULL);
  while(!waiter_waiting||!owner_started) usleep(1000);
  usleep(100000);
  long r=fop(f_wait,FUTEX_CMP_REQUEUE_PI,1,(void*)1,(void*)f_target,0);
  printf("REQUEUE ret=%ld errno=%d\n",r,errno); fflush(stdout);
  done_edeadlk=1;
  usleep(4000000);          /* 等 futex 超时(3s) + pselect 完成 */
  struct sched_attr_k at;
  for(int i=0;i<3;i++){
    memset(&at,0,sizeof at); at.size=sizeof at; at.sched_policy=SCHED_BATCH;
    at.sched_nice = (i%2)? -5 : 5;
    errno=0;
    long sr=syscall(SYS_sched_setattr, waiter_tid, &at, 0);
    printf("sched_setattr[%d] ret=%ld errno=%d\n",i,sr,errno); fflush(stdout);
  }
  printf("done\n"); fflush(stdout);
  sleep(2);
  return 0;
}
