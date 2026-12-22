#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <sys/syscall.h>

int main(void) {
  sigset_t set; sigemptyset(&set); sigaddset(&set, SIGUSR1);
  struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 100000;
  siginfo_t info; memset(&info, 0, sizeof info);
  long r = syscall(__NR_rt_sigtimedwait, &set, &info, &ts, 8);
  printf("sigtimedwait ret=%ld errno=%d\n", r, errno);
  return 0;
}
