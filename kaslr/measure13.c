#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/select.h>
#include <sys/time.h>
int main(int argc,char**argv){
  int n = argc>1? atoi(argv[1]) : 400;
  /* 抬高 max_fds：开足够多的 fd */
  int opened=0;
  for(int i=0;i<600;i++){ int fd=open("/dev/null",O_RDONLY); if(fd<0) break; opened++; }
  printf("opened=%d n=%d\n",opened,n); fflush(stdout);
  fd_set *r=calloc(1,4096),*w=calloc(1,4096),*e=calloc(1,4096);
  FD_SET(0,r);
  struct timespec ts={0,20000000};
  int ret=pselect(n, r,w,e,&ts,NULL);
  printf("pselect ret=%d\n",ret); fflush(stdout);
  usleep(150000);
  return 0;
}
