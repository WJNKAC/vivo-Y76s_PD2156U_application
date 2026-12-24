#define _GNU_SOURCE
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <grp.h>
#include <sched.h>
#include <linux/capability.h>
int main(int argc, char **argv) {
  if (argc < 2) return 2;
  errno = 0;
  if (!strcmp(argv[1], "setresgid")) { int r=setresgid(0,0,0); printf("setresgid r=%d errno=%d\n",r,errno); }
  else if (!strcmp(argv[1], "setgroups")) { int r=setgroups(0,NULL); printf("setgroups r=%d errno=%d\n",r,errno); }
  else if (!strcmp(argv[1], "sched_setattr")) {
    struct { unsigned int size; unsigned int sched_policy; unsigned long long sched_flags; int sched_nice; unsigned int sched_priority; unsigned long long sched_runtime, sched_deadline, sched_period; } a; memset(&a,0,sizeof a); a.size=sizeof a; a.sched_policy=0;
    long r=syscall(__NR_sched_setattr,0,&a,0); printf("sched_setattr r=%ld errno=%d\n",r,errno); }
  else if (!strcmp(argv[1], "init_module")) {
#ifdef __NR_init_module
    long r=syscall(__NR_init_module, NULL, 0, ""); printf("init_module r=%ld errno=%d\n",r,errno);
#else
    printf("no init_module\n");
#endif
  } else if (!strcmp(argv[1], "capset")) {
    struct __user_cap_header_struct h; struct __user_cap_data_struct d[2]; memset(&h,0,sizeof h); memset(d,0,sizeof d); h.version=0x20080522; h.pid=0; int r=syscall(__NR_capset,&h,d); printf("capset r=%d errno=%d\n",r,errno);
  } else return 3;
  fflush(stdout); return 0;
}
