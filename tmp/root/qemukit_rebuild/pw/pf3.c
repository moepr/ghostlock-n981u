#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <linux/perf_event.h>

#define REG_X19 19
#define REG_X20 20
#define REG_X21 21
#define REG_SP  31
#define REG_PC  32

static int perf_open(void){
    struct perf_event_attr pe; memset(&pe,0,sizeof pe);
    pe.type=PERF_TYPE_SOFTWARE;
    pe.size=sizeof pe;
    pe.config=PERF_COUNT_SW_CPU_CLOCK;
    pe.sample_period=1000;
    pe.sample_type=PERF_SAMPLE_IP|PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr = (1ULL<<REG_X19)|(1ULL<<REG_X20)|(1ULL<<REG_X21)|(1ULL<<REG_SP)|(1ULL<<REG_PC);
    pe.disabled=1;
    pe.exclude_kernel=0;
    pe.exclude_user=0;
    pe.wakeup_events=1;
    return (int)syscall(SYS_perf_event_open,&pe,0,-1,-1,0);
}
int main(void){
    int fd=perf_open();
    printf("[pf3] fd=%d errno=%d\n",fd,errno);
    if(fd<0) return 1;
    size_t pg=4096, dsz=pg*64;
    struct perf_event_mmap_page *mp=mmap(NULL,dsz+pg,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(mp==MAP_FAILED){ printf("[pf3] mmap errno=%d\n",errno); return 1; }
    ioctl(fd,PERF_EVENT_IOC_RESET,0);
    ioctl(fd,PERF_EVENT_IOC_ENABLE,0);
    volatile unsigned long acc=0; for(long i=0;i<80000000L;i++) acc+=i;
    ioctl(fd,PERF_EVENT_IOC_DISABLE,0);
    uint64_t head=mp->data_head, tail=mp->data_tail;
    unsigned char *data=(unsigned char*)mp+pg;
    printf("[pf3] head=%llu tail=%llu acc=%lu\n",(unsigned long long)head,(unsigned long long)tail,acc);
    int shown=0, kip=0, n=0;
    while(tail<head && shown<8){
        struct perf_event_header *h=(void*)(data+(tail & (dsz-1)));
        if(h->size<8||h->size>4096) break;
        if(h->type==PERF_RECORD_SAMPLE){
            unsigned char *p=(unsigned char*)h+sizeof(*h);
            uint64_t ip=*(uint64_t*)p; p+=8;
            uint64_t abi=*(uint64_t*)p; p+=8;
            uint64_t x19=*(uint64_t*)p; p+=8;
            uint64_t x20=*(uint64_t*)p; p+=8;
            uint64_t x21=*(uint64_t*)p; p+=8;
            uint64_t sp=*(uint64_t*)p; p+=8;
            uint64_t pc=*(uint64_t*)p;
            if(ip>>40 == 0xffffff) kip++;
            printf("[smp] ip=%#llx abi=%llu x19=%#llx x20=%#llx x21=%#llx sp=%#llx pc=%#llx\n",
                   (unsigned long long)ip,(unsigned long long)abi,
                   (unsigned long long)x19,(unsigned long long)x20,(unsigned long long)x21,
                   (unsigned long long)sp,(unsigned long long)pc);
            shown++;
        }
        tail+=h->size; n++;
    }
    printf("[pf3] records=%d kernel_ip=%d\n",n,kip);
    mp->data_tail=tail;
    return 0;
}
