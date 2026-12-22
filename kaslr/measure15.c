#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/uio.h>
int main(void){
  int sv[2]; socketpair(AF_UNIX,SOCK_DGRAM,0,sv);
  struct iovec iov[2]; char b[16]="x"; iov[0].iov_base=b; iov[0].iov_len=1;
  struct msghdr m; memset(&m,0,sizeof m); m.msg_iov=iov; m.msg_iovlen=1;
  recvmsg(sv[0], &m, MSG_DONTWAIT);
  printf("recvmsg done\n"); fflush(stdout);
  usleep(150000);
  writev(sv[0], iov, 1);
  printf("writev done\n"); fflush(stdout);
  usleep(150000);
  return 0;
}
