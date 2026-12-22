#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/uio.h>
int main(void){
  int sv[2]; socketpair(AF_UNIX,SOCK_DGRAM,0,sv);
  send(sv[1],"x",1,0);
  char b[8]; struct sockaddr_storage ss; struct iovec iov;
  iov.iov_base=b; iov.iov_len=1;
  struct msghdr m; memset(&m,0,sizeof m);
  m.msg_iov=&iov; m.msg_iovlen=1;
  m.msg_name=&ss; m.msg_namelen=sizeof ss;
  recvmsg(sv[0], &m, 0);
  printf("recvmsg done\n"); fflush(stdout);
  usleep(150000);
  return 0;
}
