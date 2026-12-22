/* rootd — 最小 root daemon（不依赖管理器）
 * Unix socket 监听；accept 后 fork，child 把 socket 接到 0/1/2 并 exec sh。
 * 因为 daemon 本身以 root 运行，child 天然是 root。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/stat.h>

#define SOCK_NAME "rootd"
#define LOGF      "/data/local/tmp/rootd.log"

static void lg(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int fd = open(LOGF, O_WRONLY|O_CREAT|O_APPEND, 0644);
    if (fd >= 0) { vdprintf(fd, fmt, ap); close(fd); }
    va_end(ap);
}

int main(int argc, char **argv) {
    const char *shell = (argc > 1) ? argv[1] : "/system/bin/sh";
    signal(SIGCHLD, SIG_IGN);
    /* abstract socket: 无需 unlink */

    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) { lg("socket: %d\n", errno); return 1; }
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    /* ★ abstract socket：sun_path[0]=0，名字从 sun_path[1] 开始，不落文件系统 */
    sa.sun_path[0] = 0;
    strncpy(sa.sun_path + 1, "rootd", sizeof(sa.sun_path) - 2);
    socklen_t salen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen("rootd"));
    if (bind(s, (struct sockaddr *)&sa, salen) < 0) { lg("bind: %d\n", errno); return 1; }
    if (listen(s, 8) < 0) { lg("listen: %d\n", errno); return 1; }

    lg("rootd up pid=%d uid=%d euid=%d sock=@%s shell=%s\n",
       (int)getpid(), (int)getuid(), (int)geteuid(), SOCK_NAME, shell);

    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0) { if (errno == EINTR) continue; lg("accept: %d\n", errno); break; }
        struct ucred cr; socklen_t cl = sizeof cr;
        memset(&cr, 0, sizeof cr);
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) < 0) {
            lg("peercred: %d\n", errno); close(c); continue;
        }
        lg("accept pid=%d uid=%d gid=%d\n", (int)cr.pid, (int)cr.uid, (int)cr.gid);

        pid_t p = fork();
        if (p == 0) {
            close(s);
            dup2(c, 0); dup2(c, 1); dup2(c, 2);
            if (c > 2) close(c);
            /* daemon 已是 root，这里只是确保 euid/egid/suid */
            setresgid(0, 0, 0);
            setresuid(0, 0, 0);
            execl(shell, shell, "-i", (char *)NULL);
            _exit(127);
        }
        close(c);
    }
    return 0;
}
