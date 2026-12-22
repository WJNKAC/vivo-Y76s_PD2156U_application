#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
struct mmsghdr_l { struct msghdr msg_hdr; unsigned int msg_len; };
int main(void){
  int sv[2]; if(socketpair(AF_UNIX,SOCK_DGRAM,0,sv)) return 1;
  struct sockaddr_un sa; memset(&sa,0,sizeof sa); sa.sun_family=AF_UNIX;
  struct iovec iov; char b[8]="x"; iov.iov_base=b; iov.iov_len=1;
  struct mmsghdr_l mm; memset(&mm,0,sizeof mm);
  mm.msg_hdr.msg_name=&sa; mm.msg_hdr.msg_namelen=sizeof sa;
  mm.msg_hdr.msg_iov=&iov; mm.msg_hdr.msg_iovlen=1;
  int r=sendmmsg(sv[0], (struct mmsghdr*)&mm, 1, 0);
  printf("sendmmsg r=%d\n", r); fflush(stdout);
  usleep(200000);
  return 0;
}
