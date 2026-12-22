/* uaf5_test.c — EDEADLK 后让 waiter 线程继续存活并再锁 PI futex，
   在 task_blocks_on_rt_mutex 入口读 task->pi_blocked_on 是否仍是旧 W */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <linux/futex.h>
#include <time.h>

static volatile uint32_t *f_target, *f_wait, *f_chain, *f_c2;
static volatile int waiter_ready, owner_started, waiter_waiting, second_go;

static long fop(volatile uint32_t *u, int op, uint32_t val, void *to, void *u2, uint32_t v3) {
  return syscall(SYS_futex, u, op, val, to, u2, v3);
}

static void *waiter_thread(void *x) {
  (void)x;
  fop(f_chain, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("waiter lock chain tid=%d\n", gettid());
  waiter_ready = 1;
  while (!owner_started) usleep(1000);
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); ts.tv_sec += 1;
  waiter_waiting = 1;
  long w = fop(f_wait, FUTEX_WAIT_REQUEUE_PI, 0, &ts, (void*)f_target, 0);
  printf("waiter wait ret=%ld errno=%d (survives)\n", w, errno);
  while (!second_go) usleep(1000);
  /* 第二次 PI 操作：f_c2 已被 owner 线程持有 → 触发 task_blocks_on_rt_mutex(task=本线程) */
  long l2 = fop(f_c2, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("waiter lock c2 ret=%ld errno=%d\n", l2, errno);
  return NULL;
}

static void *owner_thread(void *x) {
  (void)x;
  fop(f_target, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("owner lock target tid=%d\n", gettid());
  while (!waiter_ready) usleep(1000);
  owner_started = 1;
  long lch = fop(f_chain, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("owner lock chain ret=%ld (blocks)\n", lch);
  return NULL;
}

static void *c2_holder(void *x) {
  (void)x;
  fop(f_c2, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  sleep(10);   /* 保持存活，避免 ESRCH */
  return NULL;
}

int main(void) {
  f_target = mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  f_wait   = mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  f_chain  = mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  f_c2     = mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  *f_target=0;*f_wait=0;*f_chain=0;*f_c2=0;
  pthread_t th; pthread_create(&th,NULL,c2_holder,NULL); usleep(20000);
  pthread_t tw,to;
  pthread_create(&tw,NULL,waiter_thread,NULL);
  pthread_create(&to,NULL,owner_thread,NULL);
  while(!waiter_waiting||!owner_started) usleep(1000);
  usleep(100000);
  long r = fop(f_wait, FUTEX_CMP_REQUEUE_PI, 1, (void*)1, (void*)f_target, 0);
  printf("REQUEUE ret=%ld errno=%d\n", r, errno);
  sleep(2);              /* 等 waiter 超时返回、线程仍存活 */
  second_go = 1;
  sleep(2);
  printf("done\n");
  return 0;
}
