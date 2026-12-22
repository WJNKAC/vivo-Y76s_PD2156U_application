#define _GNU_SOURCE
#include <stdio.h>
#include <poll.h>
#include <time.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <errno.h>
int main(void) {
  struct pollfd p[3];
  for (int i = 0; i < 3; i++) { p[i].fd = 0; p[i].events = POLLIN; p[i].revents = 0; }
  struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = 100000;
  long r = syscall(__NR_ppoll, p, 3, &ts, NULL, 0);
  printf("ppoll ret=%ld errno=%d\n", r, errno);
  struct timespec ts2; ts2.tv_sec = 0; ts2.tv_nsec = 100000;
  long r2 = syscall(__NR_ppoll, p, 1, &ts2, NULL, 0);
  printf("ppoll1 ret=%ld errno=%d\n", r2, errno);
  return 0;
}
