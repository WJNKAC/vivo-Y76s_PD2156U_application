#define _GNU_SOURCE
#include <stdio.h>
#include <poll.h>
int main(void) {
  struct pollfd p; p.fd = 0; p.events = POLLIN; p.revents = 0;
  int r = poll(&p, 1, 100);
  printf("poll ret=%d\n", r);
  return 0;
}
