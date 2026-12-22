#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
int main(){
    void *p = mmap((void*)0x10007000, 0x1000, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED, -1, 0);
    if (p==MAP_FAILED){ perror("mmap"); return 1; }
    *(volatile char*)p = 1;  /* 预触发 */
    int fd = open("/proc/self/pagemap", O_RDONLY);
    if (fd<0){ perror("pagemap"); return 1; }
    uint64_t ent=0;
    off_t off = ((uint64_t)p/4096)*8;
    if (pread(fd,&ent,8,off)!=8){ perror("pread"); return 1; }
    close(fd);
    uint64_t pfn = ent & ((1ULL<<55)-1);
    printf("va=%p ent=%016llx present=%d pfn=%llu alias=%016llx\n",
        p,(unsigned long long)ent,(int)(ent>>63),(unsigned long long)pfn,
        (unsigned long long)(0xffffffc000000000ULL + (pfn<<12) - 0x40000000ULL));
    return 0;
}
