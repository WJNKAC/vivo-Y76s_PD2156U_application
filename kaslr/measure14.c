#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <poll.h>
#include <sys/select.h>
int main(void){
  struct pollfd pfd; pfd.fd=0; pfd.events=POLLIN;
  struct timespec ts={0,20000000};
  int r=ppoll(&pfd,1,&ts,NULL);
  printf("ppoll ret=%d\n",r); fflush(stdout);
  usleep(150000);
  return 0;
}
