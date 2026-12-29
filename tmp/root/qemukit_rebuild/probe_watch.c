/* probe_watch.c — 独立采样器：perf_event_open(pid=tid) 采样目标线程内核 IP/寄存器 */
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

int main(int argc, char **argv)
{
    if (argc < 2) { printf("usage: probe_watch <tid> [ms]\n"); return 1; }
    int tid = atoi(argv[1]);
    int ms = (argc > 2) ? atoi(argv[2]) : 3000;
    struct perf_event_attr pe; memset(&pe, 0, sizeof pe);
    pe.type = PERF_TYPE_SOFTWARE; pe.size = sizeof pe;
    pe.config = PERF_COUNT_SW_CPU_CLOCK; pe.sample_period = 1000;
    pe.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr = (1ULL << 33) - 1; pe.wakeup_events = 1;
    pe.exclude_user = 1; pe.exclude_hv = 1; pe.disabled = 1;
    int fd = (int)syscall(__NR_perf_event_open, &pe, tid, -1, -1, 0);
    if (fd < 0) { printf("perf errno=%d\n", errno); return 1; }
    size_t data_sz = 4096 * 1024;
    void *base = mmap(NULL, data_sz + 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) { printf("mmap errno=%d\n", errno); return 1; }
    if (argc > 3) {                     /* 等标志文件出现再开始采样 */
        for (int i = 0; i < 1000; i++) { if (access(argv[3], F_OK) == 0) break; usleep(10000); }
    }
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    usleep(ms * 1000);
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);

    struct perf_event_mmap_page *meta = base;
    unsigned char *data = (unsigned char *)base + 4096;
    uint64_t head = meta->data_head, tail = meta->data_tail; __sync_synchronize();
    uint64_t ips[256], x0s[256]; int cnt[256]; int nv = 0, n = 0;
    while (tail < head && n < 300000) {
        struct perf_event_header hdr; size_t off = tail % data_sz;
        memcpy(&hdr, data+off, sizeof hdr);
        if (hdr.size < sizeof hdr || tail+hdr.size > head) break;
        if (hdr.type == PERF_RECORD_SAMPLE) {
            unsigned char *p = data+off+sizeof hdr; uint64_t ip, regs[33];
            memcpy(&ip, p, 8); p += 16; memcpy(regs, p, sizeof regs);
            uint64_t key = (ip - 0xffffff8008080000ULL) & ~0x3fULL;   /* 64B 粒度 */
            int k;
            for (k = 0; k < nv; k++) if (ips[k] == key) break;
            if (k == nv && nv < 256) { ips[nv] = key; x0s[nv] = regs[0] & 0x3fff; cnt[nv] = 0; nv++; }
            if (k < nv) { cnt[k]++; if (cnt[k] > 1) x0s[k] = regs[0] & 0x3fff; }
            n++;
        }
        tail += hdr.size;
    }
    meta->data_tail = tail;
    printf("samples=%d distinct=%d\n", n, nv);
    for (int i = 0; i < nv; i++)
        printf("ip=+0x%llx cnt=%d x0off=0x%llx\n",
               (unsigned long long)ips[i], cnt[i], (unsigned long long)x0s[i]);
    return 0;
}
