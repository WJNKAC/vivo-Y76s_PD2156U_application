/* measure4.c — 测 bind/sendmsg 的 sockaddr_storage 位置（move_addr_to_kernel x2） */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/uio.h>

int main(void){
  int s=socket(AF_UNIX,SOCK_DGRAM,0);
  struct sockaddr_un sa; memset(&sa,0,sizeof sa); sa.sun_family=AF_UNIX;
  snprintf(sa.sun_path,sizeof sa.sun_path,"/data/local/tmp/msock%d",getpid());
  bind(s, (struct sockaddr*)&sa, sizeof sa);
  printf("bound\n"); fflush(stdout); usleep(250000);

  int sv[2]; socketpair(AF_UNIX,SOCK_DGRAM,0,sv);
  struct iovec iov; char b[8]="hello"; iov.iov_base=b; iov.iov_len=5;
  struct msghdr m; memset(&m,0,sizeof m);
  m.msg_name=&sa; m.msg_namelen=sizeof sa;
  m.msg_iov=&iov; m.msg_iovlen=1;
  sendmsg(sv[0], &m, 0);
  printf("sent\n"); fflush(stdout); usleep(250000);

  struct msghdr r; memset(&r,0,sizeof r);
  struct sockaddr_storage ss;
  r.msg_name=&ss; r.msg_namelen=sizeof ss;
  r.msg_iov=&iov; r.msg_iovlen=1;
  recvmsg(sv[1], &r, MSG_DONTWAIT);
  printf("recvd\n"); fflush(stdout);
  return 0;
}
