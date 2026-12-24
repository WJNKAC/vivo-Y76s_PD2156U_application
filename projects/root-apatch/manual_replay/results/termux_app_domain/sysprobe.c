#define _GNU_SOURCE
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/mount.h>
#include <sched.h>
int main(int argc, char **argv) {
  if (argc < 2) return 2;
  errno = 0;
  if (!strcmp(argv[1], "mount")) {
    int r = mount("none", "/data/local/tmp/x", "tmpfs", 0, "");
    printf("mount r=%d errno=%d\n", r, errno);
  } else if (!strcmp(argv[1], "unshare")) {
    int r = unshare(CLONE_NEWNS);
    printf("unshare r=%d errno=%d\n", r, errno);
  } else if (!strcmp(argv[1], "finit_module")) {
#ifdef __NR_finit_module
    long r = syscall(__NR_finit_module, -1, "", 0);
    printf("finit_module r=%ld errno=%d\n", r, errno);
#else
    printf("no __NR_finit_module\n");
#endif
  } else if (!strcmp(argv[1], "perf")) {
#ifdef __NR_perf_event_open
    long r = syscall(__NR_perf_event_open, 0, 0, -1, -1, 0);
    printf("perf r=%ld errno=%d\n", r, errno);
#else
    printf("no __NR_perf_event_open\n");
#endif
  } else if (!strcmp(argv[1], "setresuid")) {
    int r = setresuid(0,0,0);
    printf("setresuid r=%d errno=%d\n", r, errno);
  } else { return 3; }
  fflush(stdout);
  return 0;
}
