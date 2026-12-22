/* measure2.c — 测 select 的 stack_fds 位置（do_select 的 fds->in 指针） */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/select.h>
#include <sys/time.h>

int main(void){
  int pipefd[2]; if(pipe(pipefd)) return 1;
  fd_set rfds; FD_ZERO(&rfds); FD_SET(pipefd[0], &rfds);
  struct timeval tv; tv.tv_sec=0; tv.tv_usec=10000;
  int r=select(pipefd[0]+1, &rfds, NULL, NULL, &tv);
  printf("select ret=%d nfds=%d\n", r, pipefd[0]+1);
  fflush(stdout);
  usleep(300000);
  printf("done\n");
  return 0;
}
