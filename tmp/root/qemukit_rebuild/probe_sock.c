/* probe_sock.c — 实测 setsockopt(MCAST_BLOCK_SOURCE,264) 里 copy_from_user 的目标偏移 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <linux/perf_event.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { printf("socket errno=%d\n", errno); return 1; }
    unsigned char buf[264]; memset(buf, 0, sizeof buf);
    *(uint16_t*)(buf+8)=AF_INET; *(uint16_t*)(buf+0x88)=AF_INET;
    /* group 239.1.1.1, source 10.1.1.1（非零，过校验） */
    *(uint32_t*)(buf+0x0c)=inet_addr("239.1.1.1");
    *(uint32_t*)(buf+0x90)=inet_addr("10.1.1.1");

    struct perf_event_attr pe; memset(&pe,0,sizeof pe);
    pe.type=PERF_TYPE_SOFTWARE; pe.size=sizeof pe;
    pe.config=PERF_COUNT_SW_CPU_CLOCK; pe.sample_period=20;
    pe.sample_type=PERF_SAMPLE_IP|PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr=(1ULL<<33)-1; pe.wakeup_events=1;
    pe.exclude_user=1; pe.exclude_hv=1; pe.disabled=1;
    int pfd=(int)syscall(__NR_perf_event_open,&pe,0,-1,-1,0);
    if (pfd<0){ printf("perf errno=%d\n",errno); return 1; }
    size_t ds=4096*1024;
    void *base=mmap(NULL,ds+4096,PROT_READ|PROT_WRITE,MAP_SHARED,pfd,0);
    if (base==MAP_FAILED){ printf("mmap errno=%d\n",errno); return 1; }

    ioctl(pfd,PERF_EVENT_IOC_RESET,0); ioctl(pfd,PERF_EVENT_IOC_ENABLE,0);
    int ret=-1;
    for (int i=0;i<400;i++) ret=setsockopt(fd,IPPROTO_IP,46,buf,sizeof buf);
    ioctl(pfd,PERF_EVENT_IOC_DISABLE,0);
    fprintf(stderr,"setsockopt ret=%d errno=%d\n",ret,errno);

    struct perf_event_mmap_page *meta=base;
    unsigned char *data=(unsigned char*)base+4096;
    uint64_t head=meta->data_head; __sync_synchronize(); uint64_t tail=meta->data_tail;
    int n=0, shown=0;
    while (tail<head){
        struct perf_event_header h; size_t off=tail%ds;
        memcpy(&h,data+off,sizeof h);
        if (h.size<sizeof h || tail+h.size>head) break;
        if (h.type==PERF_RECORD_SAMPLE){
            unsigned char *p=data+off+sizeof h; uint64_t ip,regs[33];
            memcpy(&ip,p,8); p+=16; memcpy(regs,p,sizeof regs);
            uint64_t ioff=ip-0xffffff8008080000ULL;
            if (shown<200000){ printf("%llx %llx %llx\n",
                (unsigned long long)ioff,(unsigned long long)(regs[0]&0x3fff),
                (unsigned long long)(regs[31]&0x3fff)); shown++; }
            n++;
        }
        tail+=h.size;
    }
    meta->data_tail=tail;
    printf("copy samples=%d\n",n);
    return 0;
}
