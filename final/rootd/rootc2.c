/* rootc2 — 优先连 @rootdwin（赢家），失败再连 @rootd */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/un.h>
static int conn(const char *name) {
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_un sa; memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    sa.sun_path[0] = 0;
    strncpy(sa.sun_path + 1, name, sizeof(sa.sun_path) - 2);
    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(name));
    if (connect(s, (struct sockaddr *)&sa, len) < 0) { close(s); return -1; }
    return s;
}
int main(int argc, char **argv) {
    int s = conn("rootdwin");
    if (s < 0) s = conn("rootd");
    if (s < 0) { perror("connect"); return 1; }
    const char *cmd = (argc > 1) ? argv[1] : "id";
    dprintf(s, "%s\n", cmd);
    shutdown(s, SHUT_WR);
    char buf[4096]; ssize_t n;
    while ((n = read(s, buf, sizeof buf)) > 0) { ssize_t w = write(1, buf, (size_t)n); (void)w; }
    close(s);
    return 0;
}
