#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/select.h>
#include <sys/time.h>
#define FUTEX_LOCK_PI 6
#define FUTEX_CMP_REQUEUE_PI 12
#define FUTEX_WAIT_REQUEUE_PI 11
#define PF 128
static int *Bf,*L,*L2,*L3; static int cfd=-1;
static volatile int w_owns_bf,h_owns_l,hb_enter,w_waiting,o3_holds;
static void lg(const char*s,long v){
    char b[128]; int n=snprintf(b,sizeof b,"[pw6] %s=%ld\n",s,v);
    if(cfd>=0) write(cfd,b,n);
    fwrite(b,1,n,stderr);
}
static int fut(int*u,int op,int val,void*to,int*u2,int v3){
    long r=syscall(SYS_futex,u,op|PF,val,to,u2,v3); return r<0?-errno:(int)r;
}
static unsigned long envu(const char*n,unsigned long d){
    const char*v=getenv(n); return (v&&v[0])?(unsigned long)strtoull(v,NULL,0):d;
}
static void stamp(void){                       /* A132: buf+0x40 == waiter->lock ⇒ waiter = buf+0x08 */
    unsigned char fs[3*64]; struct timeval tv={0,0};
    memset(fs,0,sizeof fs);
    *(unsigned long*)(fs+0x08)=envu("PW_PC",0);
    *(unsigned long*)(fs+0x10)=envu("PW_RIGHT",0);
    *(unsigned long*)(fs+0x18)=envu("PW_LEFT",0);
    *(unsigned long*)(fs+0x38)=envu("PW_TASK",0);
    *(unsigned long*)(fs+0x40)=envu("PW_LOCK",0);
    *(unsigned int *)(fs+0x48)=(unsigned)envu("PW_PRIO",0);
    if(getenv("PW_FILL")){ unsigned long v=envu("PW_FILL",0); int k;
        for(k=0;k<(int)sizeof fs;k+=8) *(unsigned long*)(fs+k)=v; }
    lg("stamp pc",(long)envu("PW_PC",0)); lg("stamp right",(long)envu("PW_RIGHT",0));
    errno=0;
    long r=syscall(SYS_pselect6,320,fs,fs+64,fs+128,&tv,(void*)0);
    lg("pselect ret",r<0?-errno:r);
}
static void *o3_thr(void*a){
    prctl(PR_SET_NAME,"PWO3",0,0,0);
    lg("O3 lock_pi(L3)",fut(L3,FUTEX_LOCK_PI,0,NULL,NULL,0));
    o3_holds=1;
    for(;;) sleep(1);
    return 0;
}
static void *w_thr(void*a){
    prctl(PR_SET_NAME,"PWW",0,0,0);
    lg("W lock_pi(Bf)",fut(Bf,FUTEX_LOCK_PI,0,NULL,NULL,0));
    w_owns_bf=1;
    while(!(h_owns_l&&hb_enter)) usleep(1000);
    w_waiting=1;
    lg("W WAIT_REQUEUE_PI",fut(L2,FUTEX_WAIT_REQUEUE_PI,0,NULL,L,0));
    return 0;
}
static void *hb_thr(void*a){
    prctl(PR_SET_NAME,"PWHB",0,0,0);
    lg("HB lock_pi(L)",fut(L,FUTEX_LOCK_PI,0,NULL,NULL,0));
    h_owns_l=1;
    while(!w_owns_bf) usleep(1000);
    hb_enter=1;
    lg("HB lock_pi(Bf) blocks",fut(Bf,FUTEX_LOCK_PI,0,NULL,NULL,0));
    return 0;
}
int main(void){
    mkdir("/dev",0755); cfd=open("/dev/console",O_WRONLY);
    prctl(PR_SET_NAME,"PWM",0,0,0);
    char*m=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    Bf=(int*)m; L=(int*)(m+64); L2=(int*)(m+128); L3=(int*)(m+192); *Bf=*L=*L2=*L3=0;
    pthread_t w,hb,o3; pthread_create(&w,NULL,w_thr,NULL); pthread_create(&hb,NULL,hb_thr,NULL);
    pthread_create(&o3,NULL,o3_thr,NULL);
    while(!o3_holds) usleep(1000);
    while(!(w_owns_bf&&h_owns_l&&hb_enter&&w_waiting)) usleep(1000);
    { const char*d=getenv("PW_DELAY"); long ms=(d&&d[0])?strtol(d,NULL,0):200; usleep(ms*1000); }
    if(getenv("PW_PS")) stamp();
    int r=fut(L2,FUTEX_CMP_REQUEUE_PI,1,(void*)1,L,0);
    lg("M CMP_REQUEUE_PI",r);
    if(r==-35) { if(cfd>=0) write(cfd,"[pw7] -EDEADLK rollback hit\n",27); fputs("[pw7] rollback hit\n",stderr); }
    /* ★A139 槽位复用：在同一线程/同一深度再建一个 waiter，其 lock = L3 的 rt_mutex */
    { char b[]="[pw8] M about to lock_pi(L3)\n"; if(cfd>=0)write(cfd,b,sizeof b-1); fputs(b,stderr); }
    lg("M lock_pi(L3) returned", fut(L3,FUTEX_LOCK_PI,0,NULL,NULL,0));
    for(;;) sleep(1);
}
