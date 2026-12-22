/* capchild — su-daemon 复现用：以 root 启动，降 uid=UID 但保留满 caps，再 exec 目标
 * 用法: capchild <uid> <prog> [args...]
 * 目的：造出 "real uid/gid=2000、euid=0、caps 全满"（= ghostlock 阶段 EUIDONLY+caps 的形态，
 *       即 caps 与 daemon shell 对齐）的客户端上下文
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <grp.h>
#include <string.h>
#include <errno.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <linux/capability.h>

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: capchild UID PROG [ARGS...]\n"); return 2; }
    uid_t uid = (uid_t) atoi(argv[1]);
    if (geteuid() != 0) { fprintf(stderr, "capchild: need root (euid=0)\n"); return 1; }
    /* real uid/gid = uid；effective/saved 保持 0 → caps 仍全满（EUIDONLY+caps 形态） */
    /* 保留附加组（adb shell 含 readproc 3009；hidepid=2 下 su 要读 /proc/<ppid>/cmdline） */
    if (setresgid(uid, 0, 0)) { perror("setresgid"); return 1; }
    if (setresuid(uid, 0, 0)) { perror("setresuid"); return 1; }
    /* 关键：exec 后 caps 仍保留（ghostlock 阶段用的 ambient caps 手法） */
    struct __user_cap_header_struct hdr; struct __user_cap_data_struct data[2];
    memset(&hdr, 0, sizeof hdr); memset(data, 0, sizeof data);
    hdr.version = _LINUX_CAPABILITY_VERSION_3;
    for (int i = 0; i < 2; i++) { data[i].effective = 0xffffffff; data[i].permitted = 0xffffffff; data[i].inheritable = 0xffffffff; }
    if (syscall(SYS_capset, &hdr, data)) { perror("capset"); return 1; }
    { int _ok=0, _last=-1; for (int c = 0; c < 40; c++) { if (prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, c, 0, 0)==0) _ok++; else _last=errno; }
      fprintf(stderr, "capchild: ambient raised=%d last_errno=%d\n", _ok, _last); }
    fprintf(stderr, "capchild: ruid=%d euid=%d -> exec %s\n", (int)getuid(), (int)geteuid(), argv[2]);
    execv(argv[2], &argv[2]);
    perror("execv"); return 1;
}
