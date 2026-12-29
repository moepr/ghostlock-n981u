#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/syscall.h>
#include <linux/futex.h>
static int M=0, L=0;
static int lpi(int*u){return syscall(__NR_futex,u,FUTEX_LOCK_PI,0,NULL,NULL,0);}
static int upi(int*u){return syscall(__NR_futex,u,FUTEX_UNLOCK_PI,0,NULL,NULL,0);}
static volatile int g3=0, gm=0, gw=0;
static void *t3(void*x){(void)x;
 printf("[p2] t3 lock M ret=%d\n", lpi(&M));
 g3=1; __sync_synchronize();
 while(!gw) usleep(1000);
 usleep(800000);
 printf("[p2] t3 unlock M (after worker blocked on L)\n"); upi(&M); return NULL;}
static void *wk(void*x){(void)x;
 while(!gm) usleep(1000);
 usleep(300000);
 gw=1; __sync_synchronize();
 printf("[p2] worker about to block on L\n");
 printf("[p2] worker lock L ret=%d (3-deep chain here)\n", lpi(&L));
 return NULL;}
int main(void){
 mkdir("/proc",0755);mount("proc","/proc","proc",0,NULL);
 printf("[p2] start\n");
 { FILE*f=fopen("/proc/kallsyms","r"); char ln[256];
   if(f){ while(fgets(ln,sizeof ln,f)){
     if(strstr(ln,"rt_mutex_adjust_prio_chain")||strstr(ln," _text")||strstr(ln," __schedule"))
       printf("[ks] %s",ln); } fclose(f);} else printf("[ks] no kallsyms\n"); }
 pthread_t a,b; pthread_create(&a,NULL,t3,NULL);
 while(!g3) usleep(1000);
 printf("[p2] main lock L ret=%d\n", lpi(&L));
 pthread_create(&b,NULL,wk,NULL);
 gm=1; __sync_synchronize();
 printf("[p2] main lock M (will block on M owned by t3)\n");
 int r=lpi(&M);
 printf("[p2] main lock M ret=%d\n", r);
 printf("[p2] DONE\n"); sync(); while(1)sleep(3600);
}
