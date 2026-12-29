#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sched.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/mman.h>
#define F_LOCK_PI 6
#define F_WAIT_REQUEUE_PI 11
#define F_CMP_REQUEUE_PI 12
#define F_WAIT 0
#define PF 128
static int *chain,*target,*waitw;
static volatile int w_has_chain, o_has_target, w_ready_park, h_go;
static pid_t w_tid, o_tid;
static int cfd=-1;
static unsigned long pl[64];
static void put(const char*s){ if(cfd>=0){ssize_t w=write(cfd,s,strlen(s));(void)w;} fputs(s,stderr); }
static void putv(const char*t,long v){ char b[96]; int n=snprintf(b,sizeof b,"[m5] %s=%ld\n",t,v); if(cfd>=0){ssize_t w=write(cfd,b,n);(void)w;} fwrite(b,1,n,stderr); }
static int fut(int*u,int op,int val,void*to,int*u2,int v3){ long r=syscall(SYS_futex,u,op|PF,val,to,u2,v3); return r<0?-errno:(int)r; }
static unsigned long envu(const char*n,unsigned long d){ const char*v=getenv(n); return (v&&v[0])?(unsigned long)strtoull(v,NULL,0):d; }
static void sigh(int s, siginfo_t *si, void *uc){
    unsigned long *v=(unsigned long*)((char*)uc+0x1d8); int i; (void)s;(void)si;
    for(i=0;i<64;i++) v[i]=pl[i];
}
static void *w_thr(void*a){
    (void)a; w_tid=(pid_t)syscall(SYS_gettid);
    putv("W lock chain", fut(chain,F_LOCK_PI,0,NULL,NULL,0)); w_has_chain=1;
    while(!o_has_target) usleep(500);
    put("[m5] W before WAIT_REQUEUE_PI(no timeout)\n");
    errno=0;
    putv("W WAIT_REQUEUE_PI", fut(waitw,F_WAIT_REQUEUE_PI,0,NULL,target,0));
    putv("W wait errno", errno);
    /* ghost 就位 → 立即 sigreturn 喷涂并 park（中间不得有 syscall） */
    { struct sigaction sa; memset(&sa,0,sizeof sa); sa.sa_sigaction=sigh; sa.sa_flags=SA_SIGINFO;
      sigemptyset(&sa.sa_mask); sigaction(SIGUSR1,&sa,NULL); }
    w_ready_park=1;
    raise(SIGUSR1);
    { syscall(SYS_pselect6,1024,0,0,0,0,0); }   /* 浅帧 park，不覆盖喷涂 */
    for(;;) pause();
}
static void *h_thr(void*a){          /* ★A179: 新线程 lock W 持有的 chain ⇒ task_blocks_on_rt_mutex(W) ⇒ 进链 */
    (void)a;
    while(!h_go) usleep(200);
    { long r=syscall(SYS_futex,chain,F_LOCK_PI|PF,0,NULL,NULL,0);
      putv("H lock chain ret", r<0?-errno:r); }
    for(;;) pause();
}
static void *o_thr(void*a){
    (void)a; o_tid=(pid_t)syscall(SYS_gettid);
    while(!w_has_chain) usleep(500);
    fut(target,F_LOCK_PI,0,NULL,NULL,0); o_has_target=1;
    putv("O lock chain", fut(chain,F_LOCK_PI,0,NULL,NULL,0));
    for(;;) pause();
}
int main(void){
    mkdir("/dev",0755); mkdir("/proc",0755);
    cfd=open("/dev/console",O_WRONLY);
    char *m=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    chain=(int*)m; target=(int*)(m+64); waitw=(int*)(m+128);
    *chain=*target=*waitw=0;
    /* payload：vregs[10..19] → waiter 字 0..9 */
    { int i; for(i=0;i<64;i++) pl[i]=0;
      pl[10]=envu("SIG_PC",0); pl[11]=envu("SIG_RIGHT",0); pl[12]=envu("SIG_LEFT",0);
      pl[13]=envu("SIG_PIPC",0); pl[14]=envu("SIG_PIR",0); pl[15]=envu("SIG_PIL",0);
      pl[16]=envu("SIG_TASK",0); pl[17]=envu("SIG_LOCK",0); pl[18]=envu("SIG_PRIO",0); }
    put("[m5] start\n");
    pthread_t w,o; pthread_create(&w,NULL,w_thr,NULL); pthread_create(&o,NULL,o_thr,NULL);
    while(!(w_has_chain&&o_has_target)) usleep(500);
    usleep(50000);
    putv("main RQ1", fut(waitw,F_CMP_REQUEUE_PI,1,(void*)1,target,0));
    usleep(50000);
    *waitw=0;
    putv("main RQ2", fut(waitw,F_CMP_REQUEUE_PI,1,(void*)1,target,0));
    usleep(300000);                      /* 等 W 返回 + 喷涂 + park */
    { struct { unsigned int size,policy; unsigned long long flags; int nice; unsigned int priority;
               unsigned long long rt,dl,period; } sa;
      memset(&sa,0,sizeof sa); sa.size=(unsigned)sizeof sa; sa.policy=3 /*SCHED_BATCH*/; sa.nice=19;
      errno=0; long r=syscall(274 /*sched_setattr*/, (int)w_tid, &sa, 0);
      putv("main sched_setattr", r); putv("errno", errno); }
    { pthread_t h; pthread_create(&h,NULL,h_thr,NULL); h_go=1; }
    for(;;) pause();
}
