#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
int main(void){
  int sv[2]; socketpair(AF_UNIX,SOCK_DGRAM,0,sv);
  struct sockaddr_un sa; memset(&sa,0,sizeof sa); sa.sun_family=AF_UNIX;
  sendto(sv[1], "x", 1, 0, (struct sockaddr*)&sa, sizeof sa);  /* queue a datagram */
  char b[8]; struct sockaddr_storage ss; socklen_t sl=sizeof ss;
  recvfrom(sv[0], b, sizeof b, 0, (struct sockaddr*)&ss, &sl);
  printf("recvfrom done\n"); fflush(stdout);
  usleep(250000);
  int s=socket(AF_INET,SOCK_STREAM,0);
  setsockopt(s, IPPROTO_TCP, TCP_CONGESTION, "reno", 5);
  printf("setsockopt done\n"); fflush(stdout);
  usleep(250000);
  printf("done\n"); return 0;
}
