#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/time.h>
int main(void){
  int sv[2]; if(socketpair(AF_UNIX,SOCK_DGRAM,0,sv)) return 1;
  char b[32]="hello"; struct iovec iov; iov.iov_base=b; iov.iov_len=5;
  struct mmsghdr mh[2]; memset(mh,0,sizeof mh);
  for(int i=0;i<2;i++){ mh[i].msg_hdr.msg_iov=&iov; mh[i].msg_hdr.msg_iovlen=1; }
  struct timespec ts={0,20000000};
  int n=recvmmsg(sv[0], mh, 2, MSG_DONTWAIT, &ts);
  printf("recvmmsg n=%d\n", n); fflush(stdout);
  usleep(300000);
  n=sendmmsg(sv[1], mh, 2, MSG_DONTWAIT);
  printf("sendmmsg n=%d\n", n); fflush(stdout);
  usleep(300000);
  printf("done\n");
  return 0;
}
