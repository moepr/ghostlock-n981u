/* 32 位 GhostLock：3 任务环拓扑 ⇒ RQ1 返回 -EDEADLK（悬垂），再 RQ2 让 W 返回后喷涂+自触发 */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;
static inline long sc6(long n,long a,long b,long c,long d,long e,long f){
    register long r0 __asm__("r0")=a; register long r1 __asm__("r1")=b;
    register long r2 __asm__("r2")=c; register long r3 __asm__("r3")=d;
    register long r4 __asm__("r4")=e; register long r5 __asm__("r5")=f;
    register long r7 __asm__("r7")=n;
    __asm__ volatile("svc #0":"+r"(r0):"r"(r1),"r"(r2),"r"(r3),"r"(r4),"r"(r5),"r"(r7):"memory");
    return r0; }
static long sc(long n,long a,long b,long c){ return sc6(n,a,b,c,0,0,0); }
void *memset(void*d,int c,unsigned n){ unsigned char*p=(unsigned char*)d; while(n--)*p++=(unsigned char)c; return d; }
static void put(const char*s,int n){ sc(4,1,(long)s,n); }
#define SYS_exit 1
#define SYS_fork 2
#define SYS_getpid 20
#define SYS_nanosleep 162
#define SYS_mmap2 192
#define SYS_futex 240
#define SYS_socket 281
#define SYS_setsockopt 294
#define SYS_sched_setattr 380
#define FUTEX_WAIT 0
#define FUTEX_LOCK_PI 6
#define FUTEX_WAIT_REQUEUE_PI 11
#define FUTEX_CMP_REQUEUE_PI 12
static void ms(unsigned m){ unsigned int ts[2]; ts[0]=m/1000; ts[1]=(m%1000)*1000000u; sc(SYS_nanosleep,(long)ts,0,0); }
static void stamp(void)
{
    unsigned char buf[264]; int i; long s, r;
    for (i=0;i<264;i++) buf[i]=0;
    for (i=0;i+8<=264;i+=8) *(u64*)(buf+i)=0xAA00000000000000ULL|(u64)i;
    *(u32*)buf = 0;                    /* gr_interface */
    *(u16*)(buf+4) = 2;                /* compat: gsr_group.ss_family @0x04 */
    *(u32*)(buf+8) = 0x0100FFEF;       /* group addr @0x08 */
    *(u16*)(buf+0x84) = 2;             /* compat: gsr_source.ss_family @0x84 */
    *(u32*)(buf+0x88) = 0x0100007f;    /* source addr @0x88 */
    s = sc(SYS_socket,2,2,0);
    { u32 mr[2]; mr[0]=0x0100FFEF; mr[1]=0; r=sc6(SYS_setsockopt,s,0,35,(long)mr,8,0); if(r) { put("joinfail\n",9); sc(SYS_exit,2,0,0);} }
    r = sc6(SYS_setsockopt,s,0,43,(long)buf,264,0);
    if (r) { put("sofail\n",7); sc(SYS_exit,3,0,0); }
    put("stamped\n",8);
}
void _start(void)
{
    long p = sc6(SYS_mmap2,0,4096,3,0x21,-1,0);
    if (p<0 && p>-4096) { put("mmapfail\n",9); sc(SYS_exit,1,0,0); }
    u32 *L=(u32*)p, *M1=(u32*)(p+64), *M2=(u32*)(p+128), *L2=(u32*)(p+192), *L3=(u32*)(p+320);
    volatile u32 *rdy = (volatile u32*)(p+256);
    *L=*M1=*M2=*L2=*L3=0; *rdy=0;
    long w = sc(SYS_fork,0,0,0);
    { char m[16]; int n=0; long e=w; m[n++]='w';m[n++]='='; if(e<0){m[n++]='-';e=-e;} m[n++]=(char)('0'+(e/100)%10); m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; put(m,n); }
    if (w==0) {   /* W: 先持 M2，再 WAIT_REQUEUE_PI(L2 -> L) */
        sc6(SYS_futex,(long)M2,FUTEX_LOCK_PI,0,0,0,0);
        *rdy |= 1;
        sc6(SYS_futex,(long)L2,FUTEX_WAIT_REQUEUE_PI,0,0,(long)L,0);
        put("W back\n",7);
        stamp();
        { struct { u32 size,policy; u64 flags; int nice; u32 priority; u64 rt,dl,period; } sa;
          unsigned char *q=(unsigned char*)&sa; int i;
          for(i=0;i<(int)sizeof sa;i++) q[i]=0;
          sa.size=sizeof sa; sa.policy=3; sa.nice=19;
          sc6(SYS_sched_setattr, sc(SYS_getpid,0,0,0), (long)&sa, 0,0,0,0); put("trg done\n",9); }
        for(;;){}
    }
    long t2 = sc(SYS_fork,0,0,0);
    { char m[16]; int n=0; long e=t2; m[n++]='t';m[n++]='2';m[n++]='='; if(e<0){m[n++]='-';e=-e;} m[n++]=(char)('0'+(e/100)%10); m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; put(m,n); }
    if (t2==0) {  /* T2: 持 M1，再等 M2 */
        long r1x, r2x;
        put("T2 in\n",6);
        r1x = sc6(SYS_futex,(long)M1,FUTEX_LOCK_PI,0,0,0,0);
        { char m[16]; int n=0; long e=r1x; m[n++]='T';m[n++]='2';m[n++]='m';m[n++]='1';m[n++]='='; if(e<0){m[n++]='-';e=-e;} m[n++]=(char)('0'+(e/100)%10); m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; put(m,n); }
        *rdy |= 2;
        while ((*rdy & 1) == 0) ms(10);         /* 等 W 先持 M2 */
        r2x = sc6(SYS_futex,(long)M2,FUTEX_LOCK_PI,0,0,0,0);
        { char m[16]; int n=0; long e=r2x; m[n++]='T';m[n++]='2';m[n++]='m';m[n++]='2';m[n++]='='; if(e<0){m[n++]='-';e=-e;} m[n++]=(char)('0'+(e/100)%10); m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; put(m,n); }
        for(;;){}
    }
    long t1 = sc(SYS_fork,0,0,0);
    { char m[16]; int n=0; long e=t1; m[n++]='t';m[n++]='1';m[n++]='='; if(e<0){m[n++]='-';e=-e;} m[n++]=(char)('0'+(e/100)%10); m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; put(m,n); }
    if (t1==0) {  /* T1: 持 L，再等 M1 */
        sc6(SYS_futex,(long)L,FUTEX_LOCK_PI,0,0,0,0);
        *rdy |= 4;
        while ((*rdy & 2) == 0) ms(10);         /* 等 T2 先持 M1 */
        sc6(SYS_futex,(long)M1,FUTEX_LOCK_PI,0,0,0,0);   /* blocks (T2 owns M1) */
        for(;;){}
    }
    { int i; for (i=0;i<200 && (*rdy & 7) != 7;i++) ms(20); }
    ms(300);
    { char m[32]; int n=0; m[n++]='r';m[n++]='d';m[n++]='y';m[n++]='='; m[n++]=(char)('0'+(*rdy&7)); m[n++]=' ';m[n++]='L';m[n++]='=';m[n++]=(char)('0'+(char)(*L&0xf)); m[n++]='\n'; put(m,n); }
    { long r = sc6(SYS_futex,(long)L2,FUTEX_CMP_REQUEUE_PI,1,1,(long)L,0);
      { char m[16]; int n=0; long e=r; m[n++]='r';m[n++]='1';m[n++]='='; if(e<0){m[n++]='-';e=-e;}
        m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; put(m,n); } }
    *L2 = 0;
    ms(80);   /* A275: 不碰 L（避免污染 T1 的 PI 状态）；RQ2 的 requeue 目标改成空闲的 L3 */
    { char m[32]; int n=0; m[n++]='r';m[n++]='d';m[n++]='y';m[n++]='='; m[n++]=(char)('0'+(*rdy&7)); m[n++]=' ';m[n++]='L';m[n++]='=';m[n++]=(char)('0'+(char)(*L&0xf)); m[n++]='\n'; put(m,n); }
    { long r = sc6(SYS_futex,(long)L2,FUTEX_CMP_REQUEUE_PI,1,1,(long)L3,0);
      { char m[16]; int n=0; long e=r; m[n++]='r';m[n++]='2';m[n++]='='; if(e<0){m[n++]='-';e=-e;}
        m[n++]=(char)('0'+(e/10)%10); m[n++]=(char)('0'+e%10); m[n++]='\n'; put(m,n); } }
    for(;;){}
}
