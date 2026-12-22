#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <linux/capability.h>
int main(void){
    struct __user_cap_header_struct h; struct __user_cap_data_struct d[2];
    memset(&h,0,sizeof h); memset(d,0,sizeof d); h.version=_LINUX_CAPABILITY_VERSION_3;
    int r=syscall(SYS_capget,&h,d);
    printf("uid=%d euid=%d capget=%d eff=%08x%08x\n",(int)getuid(),(int)geteuid(),r,d[1].effective,d[0].effective);
    { char l[512]; errno=0; ssize_t n=readlink("/proc/1/exe",l,sizeof l-1); printf("readlink(/proc/1/exe) r=%zd errno=%d\n",n,n<0?errno:0); }
    { char l[512]; errno=0; ssize_t n=readlink("/proc/self/exe",l,sizeof l-1); printf("readlink(/proc/self/exe) r=%zd errno=%d\n",n,n<0?errno:0); }
    return 0;
}
