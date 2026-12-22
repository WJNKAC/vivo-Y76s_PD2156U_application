/* measure3.c — 测 ppoll 的 stack_pps 位置（__check_object_size 的 x0） */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <poll.h>

int main(void){
  int pipefd[2]; if(pipe(pipefd)) return 1;
  struct pollfd pfd[30]; memset(pfd,0,sizeof pfd);
  for(int i=0;i<30;i++){ pfd[i].fd=pipefd[0]; pfd[i].events=POLLIN; }
  int r=poll(pfd,30,10);
  printf("ppoll ret=%d n=%d\n", r, 30); fflush(stdout);
  usleep(300000);
  printf("done\n");
  return 0;
}
