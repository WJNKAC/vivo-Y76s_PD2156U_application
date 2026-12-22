#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <stddef.h>
#include <signal.h>

#define SOCKNAME "SHX"

static int send_int(int fd, int v){ ssize_t w=write(fd,&v,sizeof v); return w==(ssize_t)sizeof v?0:-1; }
static int recv_int(int fd, int *v){ ssize_t g=0,r; while(g<(ssize_t)sizeof *v){ r=read(fd,(char*)v+g,(size_t)(sizeof *v-g)); if(r<=0) return -1; g+=r;} return 0; }
static int send_str(int fd,const char*s){ int n=(int)strlen(s)+1; if(send_int(fd,n)) return -1; ssize_t g=0; while(g<n){ ssize_t w=write(fd,s+g,(size_t)(n-g)); if(w<=0) return -1; g+=w;} return 0; }
static char *recv_str(int fd){ int n; if(recv_int(fd,&n)) return NULL; if(n<=0||n>65536) return NULL; char *b=malloc((size_t)n); if(!b) return NULL; ssize_t g=0,r; while(g<n){ r=read(fd,b+g,(size_t)(n-g)); if(r<=0){free(b);return NULL;} g+=r;} b[n-1]=0; return b; }

static int send_fd(int sock,int fd){
  struct msghdr msg; memset(&msg,0,sizeof msg);
  char buf[1]={0}; struct iovec io={buf,1};
  char cbuf[CMSG_SPACE(sizeof(int))]; memset(cbuf,0,sizeof cbuf);
  msg.msg_iov=&io; msg.msg_iovlen=1; msg.msg_control=cbuf; msg.msg_controllen=sizeof cbuf;
  struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
  c->cmsg_level=SOL_SOCKET; c->cmsg_type=SCM_RIGHTS; c->cmsg_len=CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(c),&fd,sizeof fd);
  return sendmsg(sock,&msg,0)<0?-1:0;
}
static int recv_fd(int sock){
  struct msghdr msg; memset(&msg,0,sizeof msg);
  char buf[1]; struct iovec io={buf,1};
  char cbuf[CMSG_SPACE(sizeof(int))]; memset(cbuf,0,sizeof cbuf);
  msg.msg_iov=&io; msg.msg_iovlen=1; msg.msg_control=cbuf; msg.msg_controllen=sizeof cbuf;
  if(recvmsg(sock,&msg,0)<=0) return -1;
  struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
  if(!c) return -1;
  int fd; memcpy(&fd,CMSG_DATA(c),sizeof fd); return fd;
}

static volatile sig_atomic_t g_winch=0;
static void on_winch(int sig){ (void)sig; g_winch=1; }
static volatile sig_atomic_t g_stop=0;
static void on_stop(int sig){ (void)sig; g_stop=1; }
static void on_sigchld(int sig){ (void)sig; int st; while(waitpid(-1,&st,WNOHANG)>0){} }

static void bridge_pair(int sock, int peer, int ctrl){
  char b[8192]; fd_set rf; int ctrl_ok = (ctrl>=0);
  for(;;){
    FD_ZERO(&rf); FD_SET(sock,&rf); FD_SET(peer,&rf); if(ctrl_ok) FD_SET(ctrl,&rf);
    int maxfd = sock>peer?sock:peer; if(ctrl_ok && ctrl>maxfd) maxfd=ctrl;
    int n=select(maxfd+1,&rf,NULL,NULL,NULL);
    if(n<0){ if(errno==EINTR) continue; break; }
    if(ctrl_ok && FD_ISSET(ctrl,&rf)){
      int r=0,c=0,xp=0,yp=0;
      if(recv_int(ctrl,&r)||recv_int(ctrl,&c)||recv_int(ctrl,&xp)||recv_int(ctrl,&yp)){ ctrl_ok=0; }
      else { struct winsize ws; memset(&ws,0,sizeof ws); ws.ws_row=(unsigned short)r; ws.ws_col=(unsigned short)c; ws.ws_xpixel=(unsigned short)xp; ws.ws_ypixel=(unsigned short)yp; if(r>0&&c>0) ioctl(sock,TIOCSWINSZ,&ws); }
    }
    if(FD_ISSET(sock,&rf)){ ssize_t r=read(sock,b,sizeof b); if(r<=0) break; ssize_t g=0; while(g<r){ ssize_t w=write(peer,b+g,(size_t)(r-g)); if(w<=0) break; g+=w; } }
    if(FD_ISSET(peer,&rf)){ ssize_t r=read(peer,b,sizeof b); if(r<=0) break; ssize_t g=0; while(g<r){ ssize_t w=write(sock,b+g,(size_t)(r-g)); if(w<=0) break; g+=w; } }
  }
}

static void bridge_client(int sock, int ctrl, int interactive){
  char b[8192]; fd_set rf;
  for(;;){
    if(g_stop) break;
    FD_ZERO(&rf); FD_SET(sock,&rf); if(interactive) FD_SET(0,&rf);
    int maxfd = sock>0?sock:0;
    int n=select(maxfd+1,&rf,NULL,NULL,NULL);
    if(n<0){
      if(errno==EINTR){
        if(g_winch){ g_winch=0; struct winsize ws; memset(&ws,0,sizeof ws);
          if(isatty(0) && ioctl(0,TIOCGWINSZ,&ws)==0){ send_int(ctrl,(int)ws.ws_row); send_int(ctrl,(int)ws.ws_col); send_int(ctrl,(int)ws.ws_xpixel); send_int(ctrl,(int)ws.ws_ypixel); } }
        continue;
      }
      break;
    }
    if(FD_ISSET(sock,&rf)){ ssize_t r=read(sock,b,sizeof b); if(r<=0) break; ssize_t g=0; while(g<r){ ssize_t w=write(1,b+g,(size_t)(r-g)); if(w<=0) break; g+=w; } }
    if(interactive && FD_ISSET(0,&rf)){ ssize_t r=read(0,b,sizeof b); if(r<=0){ char eof=0x04; ssize_t _w=write(sock,&eof,1); (void)_w; interactive=0; } else { ssize_t g=0; while(g<r){ ssize_t w=write(sock,b+g,(size_t)(r-g)); if(w<=0) break; g+=w; } } }
  }
}

static struct termios g_saved_tty; static int g_saved_tty_ok=0;
static void tty_raw(void){
  struct termios t;
  if(!isatty(0)) return;
  if(tcgetattr(0,&t)!=0) return;
  g_saved_tty=t; g_saved_tty_ok=1;
  t.c_iflag &= ~(BRKINT|ICRNL|INPCK|ISTRIP|IXON);
  t.c_oflag &= ~(OPOST);
  t.c_cflag |= (CS8);
  t.c_lflag &= ~(ECHO|ICANON|IEXTEN|ISIG);
  t.c_cc[VMIN]=1; t.c_cc[VTIME]=0;
  tcsetattr(0,TCSANOW,&t);
}
static void tty_restore(void){ if(g_saved_tty_ok){ tcsetattr(0,TCSANOW,&g_saved_tty); g_saved_tty_ok=0; } }

static void handle_conn(int ctrl, int interactive_unused){
  (void)interactive_unused;
  int nargc=0, nenv=0, i;
  if(recv_int(ctrl,&nargc)) _exit(2);
  char **av=calloc((size_t)nargc+1,sizeof(char*));
  for(i=0;i<nargc;i++){ av[i]=recv_str(ctrl); if(!av[i]) _exit(2); } av[nargc]=NULL;
  if(recv_int(ctrl,&nenv)) _exit(2);
  char **ev=calloc((size_t)nenv+1,sizeof(char*));
  for(i=0;i<nenv;i++){ ev[i]=recv_str(ctrl); if(!ev[i]) _exit(2); } ev[nenv]=NULL;
  int rows=0, cols=0, xp=0, yp=0;
  recv_int(ctrl,&rows); recv_int(ctrl,&cols); recv_int(ctrl,&xp); recv_int(ctrl,&yp);
  int data_fd=recv_fd(ctrl);
  if(data_fd<0) _exit(2);

  int master=posix_openpt(O_RDWR|O_NOCTTY);
  if(master<0){ send_int(ctrl,-1); _exit(2); }
  grantpt(master); unlockpt(master);
  char *sn=ptsname(master);
  int slave = sn?open(sn,O_RDWR|O_NOCTTY):-1;
  if(slave<0){ send_int(ctrl,-1); _exit(2); }
  if(rows>0&&cols>0){ struct winsize ws; memset(&ws,0,sizeof ws); ws.ws_row=(unsigned short)rows; ws.ws_col=(unsigned short)cols; ws.ws_xpixel=(unsigned short)xp; ws.ws_ypixel=(unsigned short)yp; ioctl(master,TIOCSWINSZ,&ws); }
  send_int(ctrl,0);

  pid_t p=fork();
  if(p==0){
    setsid();
    ioctl(slave,TIOCSCTTY,0);
    dup2(slave,0); dup2(slave,1); dup2(slave,2);
    if(slave>2) close(slave);
    close(master); close(ctrl); close(data_fd);
    execve(av[0],av,ev);
    perror("execve"); _exit(127);
  }
  close(slave);
  bridge_pair(master,data_fd,ctrl);
  int st=0; if(p>0) waitpid(p,&st,0);
  int code = WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? 128+WTERMSIG(st) : 128);
  send_int(ctrl,code);
  close(master); close(data_fd); close(ctrl);
  _exit(0);
}

static int server(void){
  int ls=socket(AF_UNIX,SOCK_STREAM,0); if(ls<0){ perror("socket"); return 1; }
  struct sockaddr_un sa; memset(&sa,0,sizeof sa); sa.sun_family=AF_UNIX; sa.sun_path[0]=0; strcpy(sa.sun_path+1,SOCKNAME);
  socklen_t sl=(socklen_t)(offsetof(struct sockaddr_un,sun_path)+1+strlen(SOCKNAME));
  if(bind(ls,(struct sockaddr*)&sa,sl)<0){ perror("bind"); return 1; }
  if(listen(ls,8)<0){ perror("listen"); return 1; }
  fprintf(stderr,"shx srv listening (abstract \\0%s)\n",SOCKNAME); fflush(stderr);
  { struct sigaction sc; memset(&sc,0,sizeof sc); sc.sa_handler=on_sigchld; sigemptyset(&sc.sa_mask); sc.sa_flags=SA_NOCLDSTOP; sigaction(SIGCHLD,&sc,NULL); }
  for(;;){
    int c=accept(ls,NULL,NULL); if(c<0){ if(errno==EINTR) continue; break; }
    pid_t p=fork();
    if(p==0){ close(ls); signal(SIGCHLD,SIG_DFL); handle_conn(c,0); _exit(0); }
    close(c);
  }
  return 0;
}

static int client(int argc,char**argv){
  int interactive=1; const char *shell="/system/bin/sh"; int cmd_i=-1;
  int a0 = (argc>1 && !strcmp(argv[1],"cli")) ? 2 : 1;
  for(int i=a0;i<argc;i++){
    if(!strcmp(argv[i],"-c") && i+1<argc){ cmd_i=i+1; interactive=0; break; }
    if(!strcmp(argv[i],"-s") && i+1<argc){ shell=argv[i+1]; }
    if(!strcmp(argv[i],"--")) break;
  }
  int ctrl=socket(AF_UNIX,SOCK_STREAM,0); if(ctrl<0){ perror("socket"); return 1; }
  struct sockaddr_un sa; memset(&sa,0,sizeof sa); sa.sun_family=AF_UNIX; sa.sun_path[0]=0; strcpy(sa.sun_path+1,SOCKNAME);
  socklen_t sl=(socklen_t)(offsetof(struct sockaddr_un,sun_path)+1+strlen(SOCKNAME));
  if(connect(ctrl,(struct sockaddr*)&sa,sl)<0){ perror("connect"); return 1; }

  char *av[8]; int nargc=0; av[nargc++]=(char*)shell;
  if(cmd_i>=0){ av[nargc++]="-c"; av[nargc++]=(char*)argv[cmd_i]; } else av[nargc++]="-i";
  av[nargc]=NULL;
  send_int(ctrl,nargc); for(int i=0;i<nargc;i++) send_str(ctrl,av[i]);

  extern char **environ;
  char buf_home[256]; snprintf(buf_home,sizeof buf_home,"HOME=/");
  char buf_shell[256]; snprintf(buf_shell,sizeof buf_shell,"SHELL=%s",shell);
  const char *udes[4]={buf_home,buf_shell,"USER=root","LOGNAME=root"};
  int cnt=0; for(char **e=environ;*e;e++){ if(!strncmp(*e,"HOME=",5)||!strncmp(*e,"SHELL=",6)||!strncmp(*e,"USER=",5)||!strncmp(*e,"LOGNAME=",8)) continue; cnt++; }
  send_int(ctrl,cnt+4);
  for(char **e=environ;*e;e++){ if(!strncmp(*e,"HOME=",5)||!strncmp(*e,"SHELL=",6)||!strncmp(*e,"USER=",5)||!strncmp(*e,"LOGNAME=",8)) continue; send_str(ctrl,*e); }
  for(int i=0;i<4;i++) send_str(ctrl,udes[i]);

  struct winsize ws; memset(&ws,0,sizeof ws);
  if(isatty(0) && ioctl(0,TIOCGWINSZ,&ws)!=0) memset(&ws,0,sizeof ws);
  send_int(ctrl,(int)ws.ws_row); send_int(ctrl,(int)ws.ws_col); send_int(ctrl,(int)ws.ws_xpixel); send_int(ctrl,(int)ws.ws_ypixel);

  int sv[2]; if(socketpair(AF_UNIX,SOCK_STREAM,0,sv)<0){ perror("socketpair"); return 1; }
  send_fd(ctrl,sv[1]); close(sv[1]);
  int ok=0; recv_int(ctrl,&ok);
  if(ok!=0){ fprintf(stderr,"remote setup failed\n"); return 1; }
  { struct sigaction sa; memset(&sa,0,sizeof sa); sa.sa_handler=on_winch; sigemptyset(&sa.sa_mask); sa.sa_flags=0; sigaction(SIGWINCH,&sa,NULL);
    struct sigaction st; memset(&st,0,sizeof st); st.sa_handler=on_stop; sigemptyset(&st.sa_mask); st.sa_flags=0;
    sigaction(SIGTERM,&st,NULL); sigaction(SIGHUP,&st,NULL); signal(SIGPIPE, SIG_IGN); }
  tty_raw();
  bridge_client(sv[0],ctrl,interactive);
  tty_restore();
  if(g_stop){ close(sv[0]); close(ctrl); return 130; }
  int code=0; if(recv_int(ctrl,&code)!=0) code=0;
  close(sv[0]); close(ctrl);
  return code;
}

int main(int argc,char**argv){
  if(argc>=2 && !strcmp(argv[1],"srv")) return server();
  return client(argc,argv);
}
