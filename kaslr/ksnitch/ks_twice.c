#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "kernelsnitch/kernelsnitch.h"
int main(void){
  setvbuf(stdout,NULL,_IONBF,0);
  long cpus = sysconf(_SC_NPROCESSORS_ONLN);
  size_t a = kernelsnitch_param(0x500, 3, (size_t)(cpus*2), 4, 0, 0);
  printf("[*] run1 = 0x%zx\n", a); fflush(stdout);
  size_t b = kernelsnitch_param(0x500, 3, (size_t)(cpus*2), 4, 0, 0);
  printf("[*] run2 = 0x%zx\n", b); fflush(stdout);
  printf("[*] SAME=%d\n", (a==b) && (a!=(size_t)-1));
  return 0;
}
