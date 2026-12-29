#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <netinet/in.h>
static int try_it(const char*tag,unsigned g[4],unsigned src[4],int ifidx,int flags){
 int s=socket(AF_INET,SOCK_DGRAM,0);
 struct ifreq ifr; memset(&ifr,0,sizeof ifr); strcpy(ifr.ifr_name,"lo");
 ifr.ifr_flags=flags; ioctl(s,SIOCSIFFLAGS,&ifr);
 unsigned char b[0x108]; memset(b,0x41,sizeof b);
 *(unsigned short*)(b+0)=AF_INET; *(unsigned short*)(b+0x10)=AF_INET;
 memcpy(b+8,g,4); memcpy(b+0x18,src,4); *(int*)(b+0x20)=ifidx;
 errno=0; int r=setsockopt(s,IPPROTO_IP,MCAST_JOIN_SOURCE_GROUP,b,0x108);
 printf("[mc2] %-14s ret=%d errno=%d\n",tag,r,errno);
 close(s); return r;
}
int main(void){
 mkdir("/proc",0755); mount("proc","/proc","proc",0,NULL);
 unsigned g1[1]={0x010000e0}, srcany[1]={0}, srcloop[1]={0x0100007f};
 int F=IFF_UP|IFF_RUNNING|IFF_MULTICAST|IFF_LOOPBACK;
 try_it("g224any_i1",g1,srcany,1,F);
 try_it("g224any_i0",g1,srcany,0,F);
 try_it("g224loop_i1",g1,srcloop,1,F);
 try_it("g224any_i1_nomc",g1,srcany,1,IFF_UP|IFF_RUNNING);
 printf("[mc2] DONE\n"); sync(); while(1)sleep(3600);
}
