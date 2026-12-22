#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/time.h>
int main(void){
  fd_set rfds, wfds, efds;
  FD_ZERO(&rfds); FD_ZERO(&wfds); FD_ZERO(&efds);
  FD_SET(0,&rfds);
  struct timespec ts={0,20000000};
  int r=pselect(0, &rfds,&wfds,&efds,&ts, NULL);
  printf("pselect ret=%d nfds=320\n", r); fflush(stdout);
  usleep(300000);
  printf("done\n");
  return 0;
}
