/* ashtest — 对 ashmem 节点做 open / ASHMEM_SET_NAME / SET_SIZE / mmap 测试 */
#define _GNU_SOURCE
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <errno.h>
#include <string.h>

#define ASHMEM_SET_NAME 0x41007701u
#define ASHMEM_SET_SIZE 0x40087703u
#define ASHMEM_GET_SIZE 0x80087704u

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "/dev/ashmem";
    int rc = 0;
    errno = 0;
    int fd = open(path, O_RDWR);
    printf("open(%s) -> %d errno=%d(%s)\n", path, fd, errno, strerror(errno));
    if (fd < 0) return 1;
    errno = 0;
    int r1 = ioctl(fd, ASHMEM_SET_NAME, "ashtest");
    printf("ioctl SET_NAME -> %d errno=%d(%s)\n", r1, errno, strerror(errno));
    if (r1 < 0) rc = 2;
    errno = 0;
    int r2 = ioctl(fd, ASHMEM_SET_SIZE, (size_t)4096);
    printf("ioctl SET_SIZE(4096) -> %d errno=%d(%s)\n", r2, errno, strerror(errno));
    if (r2 < 0) rc = 3;
    errno = 0;
    size_t gs = 0;
    int r3 = ioctl(fd, ASHMEM_GET_SIZE, &gs);
    printf("ioctl GET_SIZE -> %d size=%zu errno=%d(%s)\n", r3, gs, errno, strerror(errno));
    errno = 0;
    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    printf("mmap -> %p errno=%d(%s)\n", p, errno, strerror(errno));
    if (p != MAP_FAILED) { ((char*)p)[0] = 'A'; printf("write byte ok\n"); munmap(p, 4096); }
    else rc = 4;
    close(fd);
    printf("RESULT=%s\n", rc ? "FAIL" : "OK");
    return rc;
}
