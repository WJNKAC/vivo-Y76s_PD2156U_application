#define _GNU_SOURCE
#include <stdio.h>
#include <stddef.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <linux/seccomp.h>
#include <linux/filter.h>
#include <linux/audit.h>
int main(int argc,char**argv){
  if(argc<2){fprintf(stderr,"usage: sectest prog [args]\n");return 2;}
  struct sock_filter f[] = {
    BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(struct seccomp_data,nr)),
    BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, 99, 0, 1),
    BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_TRAP),
    BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ALLOW),
  };
  struct sock_fprog prog={.len=(unsigned short)(sizeof f/sizeof f[0]), .filter=f};
  if(prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)){perror("nnp");return 1;}
  if(prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog)){perror("seccomp");return 1;}
  execv(argv[1], &argv[1]); perror("execv"); return 1;
}
