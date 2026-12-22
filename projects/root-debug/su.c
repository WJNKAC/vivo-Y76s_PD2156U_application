/* su — GhostLock Y76s root flow: client + daemon.
 *
 *   su -d            daemon: bind abstract socket @rootd, accept one client,
 *                    read a command line, exec /system/bin/sh -c <cmd>.
 *                    (no fork: Y76s fork() after the cred edit panics)
 *   su -c "cmd"      client: run a command as root, print output
 *   su               client: interactive-ish (no pty): runs /system/bin/sh
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stddef.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SOCKNAME "rootd"

static int sock_abs(const char *name, int do_bind) {
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_un sa; memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    sa.sun_path[0] = 0;
    strncpy(sa.sun_path + 1, name, sizeof(sa.sun_path) - 2);
    socklen_t sl = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(name));
    int r = do_bind ? bind(s, (struct sockaddr *)&sa, sl) : connect(s, (struct sockaddr *)&sa, sl);
    if (r < 0) { int e = errno; close(s); errno = e; return -1; }
    return s;
}

static void set_env(void) {
    setenv("PATH", "/system/xbin:/system/bin:/system/sbin:/vendor/bin:/vendor/xbin:/data/local/tmp:/sbin:/bin", 1);
    setenv("HOME", "/data/local/tmp", 1);
    setenv("USER", "root", 1);
    setenv("LOGNAME", "root", 1);
    setenv("SHELL", "/system/bin/sh", 1);
    setenv("PS1", "root@y76s # ", 1);
}

static int run_daemon(void) {
    int ls = sock_abs(SOCKNAME, 1);
    if (ls < 0) { perror("su: bind @rootd"); return 1; }
    if (listen(ls, 8) < 0) { perror("su: listen"); return 1; }
    fprintf(stderr, "[su] daemon up pid=%d uid=%d euid=%d socket=@%s\n", (int)getpid(), (int)getuid(), (int)geteuid(), SOCKNAME);
    fflush(stderr);
    int c = accept(ls, NULL, NULL);
    if (c < 0) { perror("su: accept"); return 1; }
    char cmd[4096]; size_t n = 0;
    while (n + 1 < sizeof cmd) {
        ssize_t r = read(c, cmd + n, sizeof cmd - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
        if (memchr(cmd, '\n', n)) break;
    }
    cmd[n] = 0;
    while (n > 0 && (cmd[n-1] == '\n' || cmd[n-1] == '\r')) cmd[--n] = 0;
    if (n == 0) strcpy(cmd, "/system/bin/sh");
    dup2(c, 0); dup2(c, 1); dup2(c, 2);
    if (c > 2) close(c);
    close(ls);
    set_env();
    /* re-arm: run the command, then exec the daemon again (no fork anywhere) */
    char self[512]; ssize_t sl = readlink("/proc/self/exe", self, sizeof self - 1);
    if (sl > 0) self[sl] = 0; else strcpy(self, "/system/xbin/su");
    char script[8192];
    snprintf(script, sizeof script, "%s; exec %s -d", cmd, self);
    execl("/system/bin/sh", "sh", "-c", script, (char *)NULL);
    perror("su: exec");
    return 127;
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "-d")) return run_daemon();
    const char *cmd = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c") && i + 1 < argc) { cmd = argv[i + 1]; break; }
        if (!strcmp(argv[i], "-") || !strcmp(argv[i], "-l") || !strcmp(argv[i], "--login")) continue;
        if (argv[i][0] != '-') { cmd = argv[i]; break; }
    }
    int s = sock_abs(SOCKNAME, 0);
    if (s < 0) { perror("su: connect @rootd (daemon not running?)"); return 1; }
    if (cmd) {
        dprintf(s, "%s\n", cmd);
        shutdown(s, SHUT_WR);
    } else {
        /* no pty available through a plain socket: just ask for a shell */
        dprintf(s, "/system/bin/sh\n");
        shutdown(s, SHUT_WR);
    }
    char buf[4096]; ssize_t r;
    while ((r = read(s, buf, sizeof buf)) > 0) { ssize_t w = write(1, buf, (size_t)r); (void)w; }
    close(s);
    return 0;
}
