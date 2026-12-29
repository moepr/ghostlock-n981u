/* 32 位（compat）GhostLock 测量探针：freestanding，raw syscalls
 * 目的：量出 compat futex_wait_requeue_pi 的 rt_waiter 相对 compat setsockopt gsr 的偏移
 */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;

static inline long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a; register long r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c; register long r3 __asm__("r3") = d;
    register long r4 __asm__("r4") = e; register long r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}
static inline long sc(long n, long a, long b, long c) { return sc6(n, a, b, c, 0, 0, 0); }

#define SYS_exit 1
#define SYS_write 4
#define SYS_fork 2
#define SYS_getpid 20
#define SYS_mmap2 192
#define SYS_futex 240
#define SYS_socket 281
#define SYS_setsockopt 294
#define SYS_sched_setattr 380
#define SYS_nanosleep 162

#define FUTEX_WAIT_REQUEUE_PI 11
#define FUTEX_CMP_REQUEUE_PI 12
#define FUTEX_LOCK_PI 6

void *memset(void *d, int c, unsigned n) { unsigned char *p = (unsigned char *)d; while (n--) *p++ = (unsigned char)c; return d; }
static void puts_(const char *s, int n) { sc(SYS_write, 1, (long)s, n); }
static void die(const char *s, int n) { puts_("ERR:", 4); puts_(s, n); puts_("\n", 1); sc(SYS_exit, 1, 0, 0); for(;;); }

struct sched_attr { u32 size, policy; u64 flags; int nice; u32 priority; u64 rt, dl, period; };

void _start(void)
{
    /* 共享页：前 8 字节放 F2（非 PI 目标词），再放 F（PI 锁词） */
    long p = sc6(SYS_mmap2, 0, 4096, 3 /*RW*/, 0x21 /*MAP_SHARED|ANON*/, -1, 0);
    if (p < 0 && p > -4096) die("mmap", 4);
    u32 *F2 = (u32 *)p;
    u32 *F  = (u32 *)(p + 64);
    *F2 = 0; *F = 0;

    long r = sc6(SYS_futex, (long)F, FUTEX_LOCK_PI, 0, 0, 0, 0);
    if (r != 0) die("lockpi", 6);
    puts_("parent owns F\n", 14);

    long pid = sc(SYS_fork, 0, 0, 0);
    if (pid == 0) {
        /* 子：等待被 requeue 到 F（PI） */
        puts_("child wait\n", 11);
        long rr = sc6(SYS_futex, (long)F2, FUTEX_WAIT_REQUEUE_PI, 0, 0, (long)F, 0);
        puts_("child back\n", 11);
        /* 等父把 RQ2 做完（父在 RQ1 后 50ms 做 RQ2；这里直接喷涂） */
        /* 喷涂：MCAST_BLOCK_SOURCE，264B 全标记 */
        {
            unsigned char buf[264];
            int i; long s;
            for (i = 0; i + 8 <= 264; i += 8) *(u64 *)(buf + i) = 0xAA00000000000000ULL | (u64)i;
            *(u32 *)buf = 0;                             /* gr_interface 必须 < MAX_IFS */
            *(u16 *)(buf + 4) = 2;                       /* A268: compat 布局 gsr_group@0x04 */
            *(u32 *)(buf + 0x08) = 0x0100FFEF;           /* group addr @0x08 */
            *(u16 *)(buf + 0x84) = 2;                    /* gsr_source family @0x84 */
            *(u32 *)(buf + 0x88) = 0x0100007f;           /* source addr @0x88 */
            s = sc(SYS_socket, 2 /*AF_INET*/, 2 /*DGRAM*/, 0);
            if (s < 0) die("sock", 4);
            {   /* 先入组（否则 ip_mc_source 直接失败） */
                u32 mreq[2];
                mreq[0] = 0x0100FFEF;   /* 239.255.0.1 */
                mreq[1] = 0;
                rr = sc6(SYS_setsockopt, s, 0, 35 /*IP_ADD_MEMBERSHIP*/, (long)mreq, 8, 0);
                if (rr) die("joinfail", 8);
            }
            rr = sc6(SYS_setsockopt, s, 0 /*IPPROTO_IP*/, 43 /*MCAST_BLOCK_SOURCE*/, (long)buf, 264, 0);
            if (rr) { char m[24]; int n=0; long e=-rr;
                m[n++]='s'; m[n++]='o'; m[n++]='='; m[n++]='0'+(e/10)%10; m[n++]='0'+e%10; m[n++]='\n'; puts_(m,n); die("sofail",6); }
            puts_("child stamped\n", 14);
        }
        /* 自触发 */
        {
            struct sched_attr sa; int i;
            unsigned char *q = (unsigned char *)&sa;
            for (i = 0; i < (int)sizeof sa; i++) q[i] = 0;
            sa.size = sizeof sa; sa.policy = 3; sa.nice = 19;
            sc(SYS_getpid, 0, 0, 0);   /* 提醒：gettid 在 32 位没有直接用，先用 pid（同进程单线程）*/
            rr = sc6(SYS_sched_setattr, sc(SYS_getpid,0,0,0), (long)&sa, 0, 0, 0, 0);
            { char m[32]; int n = 0; m[n++]='t'; m[n++]='r'; m[n++]='g'; m[n++]=' '; m[n++]='r'; m[n++]='='; m[n++]=(char)('0'+ (rr&7)); m[n++]='\n'; puts_(m, n); }
        }
        for (;;) {}
    }
    /* 父：等 200ms 让 child 真正阻塞，然后 RQ1（期望 -EDEADLK），清 F2，50ms，RQ2 */
    { unsigned int ts[2]; ts[0] = 0; ts[1] = 200000000u; sc(SYS_nanosleep, (long)ts, 0, 0); }
    r = sc6(SYS_futex, (long)F2, FUTEX_CMP_REQUEUE_PI, 1, 1 /*nr_requeue*/, (long)F, 0);
    { char m[16]; int n=0; long e=r; m[n++]='r'; m[n++]='1'; m[n++]='='; if(e<0){m[n++]='-';e=-e;} m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; puts_(m,n); }
    *F2 = 0;
    { unsigned int ts[2]; ts[0] = 0; ts[1] = 50000000u; sc(SYS_nanosleep, (long)ts, 0, 0); }
    r = sc6(SYS_futex, (long)F2, FUTEX_CMP_REQUEUE_PI, 1, 1, (long)F, 0);
    { char m[16]; int n=0; long e=r; m[n++]='r'; m[n++]='2'; m[n++]='='; if(e<0){m[n++]='-';e=-e;} m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; puts_(m,n); }
    for (;;) {}
}
