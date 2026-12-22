#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
int main(void){
  int l=socket(AF_UNIX,SOCK_STREAM,0);
  struct sockaddr_un a; memset(&a,0,sizeof a); a.sun_family=AF_UNIX;
  strcpy(a.sun_path,"/data/local/tmp/msock");
  unlink(a.sun_path); bind(l,(struct sockaddr*)&a,sizeof a); listen(l,1);
  int c=socket(AF_UNIX,SOCK_STREAM,0);
  struct sockaddr_un b; memset(&b,0,sizeof b); b.sun_family=AF_UNIX;
  strcpy(b.sun_path,"/data/local/tmp/msock");
  connect(c,(struct sockaddr*)&b,sizeof b);
  printf("connect done\n"); fflush(stdout); usleep(200000);
  struct sockaddr_storage ss; socklen_t sl=sizeof ss;
  int s=accept(l,(struct sockaddr*)&ss,&sl);
  printf("accept done s=%d\n",s); fflush(stdout); usleep(200000);
  getsockname(c,(struct sockaddr*)&ss,&sl); printf("getsockname\n"); fflush(stdout); usleep(200000);
  getpeername(c,(struct sockaddr*)&ss,&sl); printf("getpeername\n"); fflush(stdout); usleep(200000);
  unlink(a.sun_path);
  return 0;
}
