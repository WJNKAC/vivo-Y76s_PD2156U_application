/* ctest.c — 候选载体栈缓冲地址测量 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/syscall.h>
#include <time.h>

int main(void) {
  /* bind: sockaddr_storage 栈拷贝 */
  int s = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a; memset(&a, 0, sizeof a);
  a.sin_family = AF_INET; a.sin_port = 0;
  int r = bind(s, (struct sockaddr*)&a, sizeof a);
  printf("bind ret=%d errno=%d\n", r, errno);

  /* sigtimedwait: siginfo 栈拷贝 */
  sigset_t set; sigemptyset(&set); sigaddset(&set, SIGUSR1);
  struct timespec ts = {0, 1000000};
  siginfo_t info;
  long sr = syscall(__NR_rt_sigtimedwait, &set, &info, &ts, sizeof(sigset_t));
  printf("sigtimedwait ret=%ld errno=%d\n", sr, errno);
  return 0;
}
