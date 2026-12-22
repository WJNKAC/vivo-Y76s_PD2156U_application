#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/time.h>
int main(int argc,char**argv){
  int n = argc>1? atoi(argv[1]) : 336;
  fd_set *r=calloc(1,1024),*w=calloc(1,1024),*e=calloc(1,1024);
  FD_SET(0,r);
  struct timespec ts={0,20000000};
  int ret=pselect(n, r,w,e,&ts,NULL);
  printf("pselect n=%d ret=%d\n",n,ret); fflush(stdout);
  usleep(150000);
  return 0;
}
