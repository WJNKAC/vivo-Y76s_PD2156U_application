/* wr_window.c — 测 WAIT_REQUEUE_PI 返回后 pi_blocked_on 的有效窗口 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <linux/futex.h>
#include <pthread.h>
#include <errno.h>

static uint32_t *f_target, *f_wait;
static volatile int w_tid = 0, w_done = 0;
static long w_ret;

static long fop(uint32_t *u, int op, uint32_t v, void *to, uint32_t *u2, uint32_t v3) {
  return syscall(__NR_futex, u, op, v, to, u2, v3);
}
static void *waiter(void *x) {
  (void)x;
  w_tid = (int)syscall(__NR_gettid);
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); ts.tv_sec += 3;
  long r = fop(f_wait, FUTEX_WAIT_REQUEUE_PI, 1, &ts, f_target, 0);
  w_ret = r;
  __atomic_store_n(&w_done, 1, __ATOMIC_RELEASE);
  return NULL;
}
static long sattr(int tid, int nice) {
  struct { uint32_t size, policy; uint64_t flags; int32_t nice; uint32_t prio; uint64_t a,b,c,d; } at;
  memset(&at, 0, sizeof at); at.size = sizeof at; at.nice = nice;
  return syscall(__NR_sched_setattr, tid, &at, 0);
}
int main(void) {
  f_target = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
  f_wait = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
  *f_target = 0; *f_wait = 1;
  long r = fop(f_target, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("lock target ret=%ld errno=%d tid=%d\n", r, errno, (int)syscall(__NR_gettid));
  pthread_t th; pthread_create(&th, NULL, waiter, NULL);
  while (!w_tid) usleep(100);
  usleep(20000);
  r = fop(f_wait, FUTEX_CMP_REQUEUE_PI, 1, (void*)1, f_target, 1);
  printf("requeue ret=%ld errno=%d\n", r, errno);
  for (int i = 0; i < 300 && !w_done; i++) usleep(100);
  printf("waiter done=%d ret=%ld\n", w_done, w_ret);
  int delays[] = {0, 10, 100, 1000, 10000};
  for (unsigned i = 0; i < sizeof(delays)/sizeof(delays[0]); i++) {
    if (delays[i] > 0) usleep(delays[i]);
    long s = sattr(w_tid, -5 - (int)i);
    printf("sattr[%d] delay=%d ret=%ld errno=%d\n", i, delays[i], s, errno);
  }
  fop(f_target, FUTEX_UNLOCK_PI, 0, NULL, NULL, 0);
  pthread_join(th, NULL);
  return 0;
}
