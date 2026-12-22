/* edeadlk_test.c — 复现 aresin 真实时序：requeue 返回 -EDEADLK，waiter 唤醒后 pselect 栈喷 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <linux/futex.h>
#include <pthread.h>

static uint32_t *f_target, *f_wait;
static volatile int w_tid = 0, w_ret = 0, w_go = 0, w_done = 0, w_stop = 0;

static long fop(uint32_t *u, int op, uint32_t v, void *to, uint32_t *u2, uint32_t v3) {
  return syscall(__NR_futex, u, op, v, to, u2, v3);
}
static long sattr(int tid, int nice) {
  struct { uint32_t size, policy; uint64_t flags; int32_t nice; uint32_t prio; uint64_t a,b,c,d; } at;
  memset(&at, 0, sizeof at); at.size = sizeof at; at.policy = 3; at.nice = nice;
  return syscall(__NR_sched_setattr, tid, &at, 0);
}

static void *waiter(void *x) {
  (void)x;
  w_tid = (int)syscall(__NR_gettid);
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); ts.tv_nsec += 300000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
  long r = fop(f_wait, FUTEX_WAIT_REQUEUE_PI, 0, &ts, f_target, 0);
  w_ret = (int)r;
  __atomic_store_n(&w_done, 1, __ATOMIC_RELEASE);
  /* 返回后立刻 pselect 栈喷（复用 do_futex 的栈槽） */
  fd_set in, out, ex;
  FD_ZERO(&in); FD_ZERO(&out); FD_ZERO(&ex);
  /* fake 值占位（这里先用可识别常量，后续换成 fake_w0/fake_lock） */
  ((unsigned long*)&in)[0] = 0x4141414141414141UL;
  ((unsigned long*)&ex)[0] = 0x4242424242424242UL;
  ((unsigned long*)&ex)[1] = 0x4343434343434343UL;
  struct timeval tv; tv.tv_sec = 0; tv.tv_usec = 200;
  while (!__atomic_load_n(&w_stop, __ATOMIC_RELAXED)) {
    select(320, &in, &out, &ex, &tv);
  }
  return NULL;
}

int main(void) {
  f_target = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
  f_wait = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
  *f_target = 0; *f_wait = 0;
  long r = fop(f_target, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
  printf("lock target ret=%ld errno=%d\n", r, errno);
  pthread_t th; pthread_create(&th, NULL, waiter, NULL);
  while (!w_tid) usleep(100);
  usleep(20000);
  /* 超时路径：不 requeue，等 waiter 超时返回 */
  printf("no requeue; waiting timeout\n");
  for (int i = 0; i < 800 && !w_done; i++) usleep(1000);
  printf("waiter done=%d ret=%d\n", w_done, w_ret);
  for (int i = 0; i < 10; i++) {
    long s = sattr(w_tid, -5 - i);
    printf("sattr[%d] ret=%ld errno=%d\n", i, s, errno);
    usleep(1000);
  }
  __atomic_store_n(&w_stop, 1, __ATOMIC_RELEASE);
  fop(f_target, FUTEX_UNLOCK_PI, 0, NULL, NULL, 0);
  pthread_join(th, NULL);
  return 0;
}
