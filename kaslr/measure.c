/* measure.c — 安全测量各 syscall 栈缓冲相对栈顶的偏移（不触发 UAF） */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <sched.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/socket.h>
#include <poll.h>

struct sched_attr_k { uint32_t size, sched_policy; uint64_t sched_flags; int32_t sched_nice; uint32_t sched_priority; uint64_t sched_runtime, sched_deadline, sched_period; };

int main(void){
  int sv[2]; if(socketpair(AF_UNIX,SOCK_DGRAM,0,sv)) return 1;
  int pipefd[2]; if(pipe(pipefd)) return 1;

  struct iovec iov[8]; char buf[64]; memset(buf,'C',sizeof buf);
  for(int i=0;i<8;i++){ iov[i].iov_base=buf; iov[i].iov_len=8; }
  ssize_t n=writev(pipefd[1], iov, 8);
  printf("writev n=%zd\n", n); fflush(stdout);
  usleep(200000);

  struct msghdr msg; memset(&msg,0,sizeof msg);
  msg.msg_iov=iov; msg.msg_iovlen=8;
  n=recvmsg(sv[0],&msg,MSG_DONTWAIT);
  printf("recvmsg n=%zd\n", n); fflush(stdout);
  usleep(200000);

  struct sched_attr_k at; memset(&at,0,sizeof at); at.size=sizeof at; at.sched_policy=SCHED_BATCH;
  long sr=syscall(SYS_sched_setattr,0,&at,0);
  printf("sched_setattr ret=%ld\n", sr); fflush(stdout);
  usleep(200000);

  struct pollfd pfd[4]; memset(pfd,0,sizeof pfd);
  pfd[0].fd=pipefd[0]; pfd[0].events=POLLIN;
  int pr=poll(pfd,4,10);
  printf("poll ret=%d\n", pr); fflush(stdout);
  usleep(200000);

  printf("done\n");
  return 0;
}
