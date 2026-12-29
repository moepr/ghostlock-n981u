#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/resource.h>
#define FUTEX_LOCK_PI 6
#define FUTEX_CMP_REQUEUE_PI 12
#define FUTEX_WAIT_REQUEUE_PI 11
#define PF 128
static int *Bf,*L,*L2,*D; static int cfd=-1;
static volatile int w_owns_bf,h_owns_l,hb_enter,p6_go,p6_wait;
static void lg(const char*s,long v){ char b[128]; int n=snprintf(b,sizeof b,"[pw23] %s=%ld\n",s,v);
    if(cfd>=0)write(cfd,b,n); fwrite(b,1,n,stderr); }
static int fut(int*u,int op,int val,void*to,int*u2,int v3){
    long r=syscall(SYS_futex,u,op|PF,val,to,u2,v3); return r<0?-errno:(int)r; }
static unsigned long envu(const char*n,unsigned long d){ const char*v=getenv(n);
    return (v&&v[0])?(unsigned long)strtoull(v,NULL,0):d; }
/* A147 正确映射：fs+0x00→waiter+0x10(left)  0x08→+0x18(pi.pc) 0x10→+0x20(pi.right)
                 0x18→+0x28(pi.left) 0x20→+0x30(task) 0x40→+0x38(lock)
                 0x48→+0x40(prio)    0x50→+0x48(deadline) */
static void stamp(void){
    unsigned char fs[3*64]; struct timeval tv={0,0}; memset(fs,0,sizeof fs);
    *(unsigned long*)(fs+0x00)=envu("PW_TLEFT",0);
    *(unsigned long*)(fs+0x08)=envu("PW_PIPC",0);
    *(unsigned long*)(fs+0x10)=envu("PW_PIR",0);
    *(unsigned long*)(fs+0x18)=envu("PW_PIL",0);
    *(unsigned long*)(fs+0x20)=envu("PW_TASK",0);
    *(unsigned long*)(fs+0x40)=envu("PW_LOCK",0);
    *(unsigned int *)(fs+0x48)=(unsigned)envu("PW_PRIO",0);
    *(unsigned long*)(fs+0x50)=envu("PW_DL",0);
    errno=0; long r=syscall(SYS_pselect6,320,fs,fs+64,fs+128,&tv,(void*)0);
    lg("M pselect(payload)",r<0?-errno:r);
}
static void *w_thr(void*a){
    prctl(PR_SET_NAME,"PWW",0,0,0);
    lg("W lock_pi(Bf)",fut(Bf,FUTEX_LOCK_PI,0,NULL,NULL,0));
    lg("W lock_pi(D) [owned by W, no waiters]",fut(D,FUTEX_LOCK_PI,0,NULL,NULL,0)); w_owns_bf=1;
    while(!(h_owns_l&&hb_enter)) usleep(1000);
    lg("W WAIT_REQUEUE_PI(L2->L)",fut(L2,FUTEX_WAIT_REQUEUE_PI,0,NULL,L,0));
    for(;;) sleep(1);
}
static void *hb_thr(void*a){
    prctl(PR_SET_NAME,"PWHB",0,0,0);
    setpriority(PRIO_PROCESS,0,19);        /* ★让 HB 的 waiter 优先级低于 P6 ⇒ P6 成为 W 的 pi_waiters 最左 */
    lg("HB lock_pi(L)",fut(L,FUTEX_LOCK_PI,0,NULL,NULL,0)); h_owns_l=1;
    while(!w_owns_bf) usleep(1000);
    hb_enter=1;
    lg("HB lock_pi(Bf)",fut(Bf,FUTEX_LOCK_PI,0,NULL,NULL,0));
    for(;;) sleep(1);
}
static void *p6_thr(void*a){
    prctl(PR_SET_NAME,"PWP6",0,0,0);
    while(!p6_go) usleep(1000);
    p6_wait=1;
    lg("P6 lock_pi(D) -> top waiter of W-owned lock",fut(D,FUTEX_LOCK_PI,0,NULL,NULL,0));
    for(;;) sleep(1);
}
int main(void){
    mkdir("/dev",0755); cfd=open("/dev/console",O_WRONLY); prctl(PR_SET_NAME,"PWM",0,0,0);
    char*m=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    Bf=(int*)m; L=(int*)(m+64); L2=(int*)(m+128); D=(int*)(m+192); *Bf=*L=*L2=*D=0;
    pthread_t w,hb,p6; pthread_create(&w,NULL,w_thr,NULL); pthread_create(&hb,NULL,hb_thr,NULL);
    pthread_create(&p6,NULL,p6_thr,NULL);
    while(!(w_owns_bf&&h_owns_l&&hb_enter)) usleep(1000);
    usleep(300000);
    { int r=fut(L2,FUTEX_CMP_REQUEUE_PI,1,(void*)1,L,0); lg("M REQ(rollback)",r); }
    usleep(200000);
    stamp();                       /* M 覆盖自己栈上的陈旧 proxy waiter */
    __sync_synchronize(); p6_go=1;
    for(;;) sleep(1);
}
