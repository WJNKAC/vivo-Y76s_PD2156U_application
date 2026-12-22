#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
int main(void){
  struct sigaction sa; memset(&sa,0,sizeof sa);
  sa.sa_handler = SIG_IGN;
  sigaction(SIGUSR1, &sa, NULL);
  printf("sigaction done\n"); fflush(stdout);
  usleep(200000);
  return 0;
}
