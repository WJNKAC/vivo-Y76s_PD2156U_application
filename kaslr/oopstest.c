/* oopstest.c — 构造良性 kernel oops（不 panic），用于从 MTKLogger 日志取 PC/LR 地址 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>

#define BINDER_VERSION         _IOWR('b', 9, struct binder_version)
#define BINDER_WRITE_READ      _IOWR('b', 1, struct binder_write_read)

struct binder_version { int protocol_version; };
struct binder_write_read {
  signed long write_size, write_consumed;
  unsigned long write_buffer;
  signed long read_size, read_consumed;
  unsigned long read_buffer;
};

int main(void) {
  int fd = open("/dev/binder", O_RDWR);
  if (fd < 0) { perror("open /dev/binder"); return 1; }
  struct binder_version ver; memset(&ver, 0, sizeof ver);
  int r = ioctl(fd, BINDER_VERSION, &ver);
  printf("BINDER_VERSION ret=%d errno=%d version=%d\n", r, errno, ver.protocol_version);

  /* malformed write: 64 zero bytes as the binder transaction */
  unsigned char buf[4096];
  memset(buf, 0, sizeof buf);
  struct binder_write_read bwr;
  memset(&bwr, 0, sizeof bwr);
  bwr.write_size = 256;
  bwr.write_buffer = (unsigned long)buf;
  bwr.read_size = 256;
  unsigned char rbuf[4096]; memset(rbuf, 0, sizeof rbuf);
  bwr.read_buffer = (unsigned long)rbuf;
  errno = 0;
  r = ioctl(fd, BINDER_WRITE_READ, &bwr);
  printf("BINDER_WRITE_READ ret=%d errno=%d\n", r, errno);
  close(fd);
  return 0;
}
