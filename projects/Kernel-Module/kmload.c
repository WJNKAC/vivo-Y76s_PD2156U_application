#define _GNU_SOURCE
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <sys/syscall.h>
int main(int argc,char**argv){
  if(argc<2){fprintf(stderr,"usage: kmload file.ko [params]\n");return 2;}
  int fd=open(argv[1],O_RDONLY); if(fd<0){perror("open");return 1;}
  const char *p = argc>2?argv[2]:"";
  errno=0; long r=syscall(SYS_finit_module, fd, p, 0);
  fprintf(stderr,"finit_module r=%ld errno=%d(%s)\n", r, errno, strerror(errno));
  close(fd); return r==0?0:1;
}
