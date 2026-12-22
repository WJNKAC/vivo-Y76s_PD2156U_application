/* binder_tr.c — 触发 binder transaction 的良性 oops */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <sys/ioctl.h>

#define BINDER_WRITE_READ _IOWR('b', 1, struct binder_write_read)
#define BC_TRANSACTION    _IOW('c', 0, struct binder_transaction_data)
#define BC_FREE_BUFFER    _IOW('c', 3, void*)

struct binder_write_read {
  int64_t write_size, write_consumed;
  uint64_t write_buffer;
  int64_t read_size, read_consumed;
  uint64_t read_buffer;
};
struct binder_transaction_data {
  uint32_t target_handle;
  uint32_t code;
  uint32_t flags;
  uint32_t sender_pid;
  uint32_t sender_euid;
  uint64_t data_size;
  uint64_t offsets_size;
  uint64_t data_ptr;
  uint64_t offsets_ptr;
};
struct flat_binder_object {
  uint32_t type;
  uint32_t flags;
  uint64_t handle;
};

int main(void) {
  int fd = open("/dev/binder", O_RDWR);
  if (fd < 0) { perror("open"); return 1; }
  /* 先拿一个有效的 handle：用 target_handle=0（context manager） */
  uint8_t wbuf[512]; memset(wbuf, 0, sizeof wbuf);
  uint32_t cmd = BC_TRANSACTION;
  memcpy(wbuf, &cmd, 4);
  struct binder_transaction_data *tr = (void*)(wbuf + 4);
  tr->target_handle = 0;
  tr->code = 1;
  tr->data_size = 8;
  tr->offsets_size = 0;
  struct flat_binder_object obj; memset(&obj, 0, sizeof obj);
  obj.type = 0x73622a85; /* BINDER_TYPE_BINDER */
  uint8_t *data = wbuf + 4 + sizeof(*tr);
  memcpy(data, &obj, 8);
  tr->data_ptr = (uint64_t)(uintptr_t)data;
  struct binder_write_read bwr; memset(&bwr, 0, sizeof bwr);
  bwr.write_size = 4 + sizeof(*tr);
  bwr.write_buffer = (uint64_t)(uintptr_t)wbuf;
  uint8_t rbuf[512]; memset(rbuf, 0, sizeof rbuf);
  bwr.read_size = sizeof rbuf;
  bwr.read_buffer = (uint64_t)(uintptr_t)rbuf;
  errno = 0;
  int r = ioctl(fd, BINDER_WRITE_READ, &bwr);
  printf("BC_TRANSACTION ret=%d errno=%d\n", r, errno);
  close(fd);
  return 0;
}
