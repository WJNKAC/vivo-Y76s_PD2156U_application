/* leaksp.c — 检查 /proc/<tid>/syscall 是否泄露内核栈信息 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <linux/futex.h>
#include <time.h>
static volatile uint32_t *f_wait,*f_target;
static volatile int tid, waiting;
static long fop(volatile uint32_t *u,int op,uint32_t val,void*to,void*u2,uint32_t v3){
  return syscall(SYS_futex,u,op,val,to,u2,v3);
}
static void *th(void*x){(void)x; tid=gettid();
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); ts.tv_sec+=5;
  waiting=1;
  fop(f_wait,FUTEX_WAIT_REQUEUE_PI,0,&ts,(void*)f_target,0);
  return NULL;}
int main(void){
  f_wait=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  f_target=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  *f_wait=0;*f_target=0;
  pthread_t t; pthread_create(&t,NULL,th,NULL);
  while(!waiting) usleep(1000);
  usleep(200000);
  char p[64]; snprintf(p,sizeof p,"/proc/%d/syscall",tid);
  FILE *fp=fopen(p,"r");
  if(!fp){ printf("open %s failed: %s\n",p,strerror(errno)); return 1; }
  char buf[512]; if(fgets(buf,sizeof buf,fp)) printf("syscall: %s",buf); else printf("read empty\n");
  fclose(fp);
  snprintf(p,sizeof p,"/proc/%d/stack",tid);
  fp=fopen(p,"r");
  if(!fp) printf("stack: open failed: %s\n",strerror(errno));
  else { printf("stack:\n"); while(fgets(buf,sizeof buf,fp)) printf("  %s",buf); fclose(fp); }
  return 0;
}
