/* probe_cur.c — 找出哪个采样 IP 的 x8 是 current（per-task 指针）
 * 判据：同一 IP 在两次独立进程运行中得到**不同**的 x8 ⇒ per-task ⇒ 很可能是 current
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

struct prec { uint64_t ip, x8, sp; };

static int perf_open(void)
{
    struct perf_event_attr pe; memset(&pe,0,sizeof pe);
    pe.type = PERF_TYPE_SOFTWARE; pe.size = sizeof pe;
    pe.config = PERF_COUNT_SW_CPU_CLOCK;
    pe.sample_period = 60;
    pe.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr = (1ULL<<33)-1;
    pe.wakeup_events = 64;
    pe.exclude_user = 1; pe.exclude_hv = 1; pe.disabled = 1;
    return (int)syscall(__NR_perf_event_open, &pe, 0, -1, -1, 0);
}

int main(void)
{
    enum { N = 200000 };
    struct prec *rs = calloc(N, sizeof *rs);
    size_t data_sz = 4096*1024;
    int fd = perf_open();
    if (fd < 0) { printf("perf errno=%d\n", errno); return 1; }
    void *base = mmap(NULL, data_sz+4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) { printf("mmap errno=%d\n", errno); return 1; }
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    for (long i = 0; i < 400000L; i++) syscall(SYS_getuid);
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);

    struct perf_event_mmap_page *meta = base;
    unsigned char *data = (unsigned char *)base + 4096;
    uint64_t head = meta->data_head; __sync_synchronize();
    uint64_t tail = meta->data_tail; int n = 0;
    while (tail < head && n < N) {
        struct perf_event_header hdr; size_t off = tail % data_sz;
        memcpy(&hdr, data+off, sizeof hdr);
        if (hdr.size < sizeof hdr || tail+hdr.size > head) break;
        if (hdr.type == PERF_RECORD_SAMPLE) {
            unsigned char *p = data+off+sizeof hdr; uint64_t regs[33];
            memcpy(&rs[n].ip, p, 8); p += 16;
            memcpy(regs, p, sizeof regs);
            rs[n].x8 = regs[8]; rs[n].sp = regs[31]; n++;
        }
        tail += hdr.size;
    }
    meta->data_tail = tail;
    printf("n=%d\n", n);
    /* 打印出现次数最多的 12 个 IP 偏移及其 x8 */
    for (int j = 0; j < n && j < 12; j++)
        printf("ip=+0x%llx x8=0x%llx sp=0x%llx\n",
               (unsigned long long)(rs[j].ip - 0xffffff8008080000ULL),
               (unsigned long long)rs[j].x8, (unsigned long long)rs[j].sp);
    return 0;
}
