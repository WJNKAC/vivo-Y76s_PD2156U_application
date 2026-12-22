/* uaf4_test.c — 正确三线程：owner 持 target 且阻塞在 chain（aresin 原版设计） */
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

static volatile uint32_t *f_target, *f_wait, *f_chain;
static volatile int waiter_ready, owner_started, waiter_waiting, owner_chain_done;

static long fop(volatile uint32_t *u, int op, uint32_t val, void *to, void *u2, uint32_t v3) {
  return syscall(SYS_futex, u, op, val, to, u2, v3);
}

static void *waiter_thread(void *x) {
  (void)x;
  long lc = fop(f_chain, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("waiter lock chain ret=%ld errno=%d tid=%d\n", lc, errno, gettid());
  waiter_ready = 1;
  while (!owner_started) usleep(1000);
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); ts.tv_sec += 2;
  waiter_waiting = 1;
  long w = fop(f_wait, FUTEX_WAIT_REQUEUE_PI, 0, &ts, (void*)f_target, 0);
  printf("waiter wait ret=%ld errno=%d\n", w, errno);
  return NULL;
}

static void *owner_thread(void *x) {
  (void)x;
  long lt = fop(f_target, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("owner lock target ret=%ld errno=%d tid=%d\n", lt, errno, gettid());
  while (!waiter_ready) usleep(1000);
  owner_started = 1;
  long lch = fop(f_chain, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("owner lock chain ret=%ld errno=%d (should block)\n", lch, errno);
  owner_chain_done = 1;
  return NULL;
}

int main(void) {
  f_target = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
  f_wait   = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
  f_chain  = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
  *f_target = 0; *f_wait = 0; *f_chain = 0;
  pthread_t tw, to;
  pthread_create(&tw, NULL, waiter_thread, NULL);
  pthread_create(&to, NULL, owner_thread, NULL);
  while (!waiter_waiting || !owner_started) usleep(1000);
  usleep(100000);
  printf("before requeue: target=%u wait=%u chain=%u chain_done=%d\n",
         *f_target, *f_wait, *f_chain, owner_chain_done);
  long r = fop(f_wait, FUTEX_CMP_REQUEUE_PI, 1, (void*)1, (void*)f_target, 0);
  printf("REQUEUE ret=%ld errno=%d target_after=%u\n", r, errno, *f_target);
  sleep(5);
  printf("after sleep: waiter_task_alive check done\n");
  fop(f_chain, FUTEX_UNLOCK_PI, 0, NULL, NULL, 0);
  fop(f_target, FUTEX_UNLOCK_PI, 0, NULL, NULL, 0);
  return 0;
}
