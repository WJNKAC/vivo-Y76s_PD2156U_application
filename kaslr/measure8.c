#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
int main(void){
  int sv[2]; if(socketpair(AF_UNIX,SOCK_DGRAM,0,sv)) return 1;
  struct sockaddr_un sa; memset(&sa,0,sizeof sa); sa.sun_family=AF_UNIX;
  sendto(sv[0], "x", 1, 0, (struct sockaddr*)&sa, sizeof sa);
  printf("sendto done\n"); fflush(stdout);
  usleep(200000);
  return 0;
}
