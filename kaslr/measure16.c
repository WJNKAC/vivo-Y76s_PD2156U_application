#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
int main(void){
  int sv[2]; socketpair(AF_UNIX,SOCK_DGRAM,0,sv);
  send(sv[1],"x",1,0);
  char b[8]; struct sockaddr_storage ss; socklen_t sl=sizeof ss;
  recvfrom(sv[0], b, sizeof b, 0, (struct sockaddr*)&ss, &sl);
  printf("recvfrom done\n"); fflush(stdout);
  usleep(150000);
  struct msghdr m; memset(&m,0,sizeof m); struct iovec iov; iov.iov_base=b; iov.iov_len=1;
  m.msg_iov=&iov; m.msg_iovlen=1; m.msg_name=&ss; m.msg_namelen=sizeof ss;
  recvmsg(sv[0], &m, MSG_DONTWAIT);   /* 无数据，可能不触发 */
  printf("recvmsg done\n"); fflush(stdout);
  usleep(150000);
  return 0;
}
