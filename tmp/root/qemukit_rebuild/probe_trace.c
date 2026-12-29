/* probe_trace.c <tid> <ms> <outfile> — 采样目标线程并**边采边落盘**，用于抓崩溃前的执行轨迹 */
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
    if (argc < 4) { printf("usage: probe_trace <tid> <ms> <out>\n"); return 1; }
    int tid = atoi(argv[1]); int ms = atoi(argv[2]);
    const char *out = argv[3];
    struct perf_event_attr pe; memset(&pe, 0, sizeof pe);
    pe.type = PERF_TYPE_SOFTWARE; pe.size = sizeof pe;
    pe.config = PERF_COUNT_SW_CPU_CLOCK; pe.sample_period = 20;
    pe.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_INTR;
    pe.sample_regs_intr = (1ULL << 33) - 1; pe.wakeup_events = 1;
    pe.exclude_user = 1; pe.exclude_hv = 1; pe.disabled = 1;
    int fd = (int)syscall(__NR_perf_event_open, &pe, tid, -1, -1, 0);
    if (fd < 0) { printf("perf errno=%d\n", errno); return 1; }
    size_t data_sz = 4096*1024;
    void *base = mmap(NULL, data_sz+4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) { printf("mmap errno=%d\n", errno); return 1; }
    ioctl(fd, PERF_EVENT_IOC_RESET, 0); ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    int ofd = open(out, O_WRONLY|O_CREAT|O_TRUNC, 0644);
    if (ofd < 0) { printf("open(%s) errno=%d\n", out, errno); }
    struct perf_event_mmap_page *meta = base;
    unsigned char *data = (unsigned char*)base + 4096;
    long deadline = ms * 1000, waited = 0;
    while (waited < deadline) {
        usleep(20000); waited += 20000;
        uint64_t head = meta->data_head; __sync_synchronize();
        uint64_t tail = meta->data_tail;
        int batch = 0;
        while (tail < head) {
            struct perf_event_header hdr; size_t off = tail % data_sz;
            memcpy(&hdr, data+off, sizeof hdr);
            if (hdr.size < sizeof hdr || tail + hdr.size > head) break;
            if (hdr.type == PERF_RECORD_SAMPLE) {
                unsigned char *p = data+off+sizeof hdr; uint64_t ip, regs[33];
                memcpy(&ip, p, 8); p += 16; memcpy(regs, p, sizeof regs);
                if (ofd >= 0) {
                    char line[96];
                    int n = snprintf(line, sizeof line, "%llx %llx %llx %llx\n",
                        (unsigned long long)(ip - 0xffffff8008080000ULL),
                        (unsigned long long)(regs[0] & 0x3fff),
                        (unsigned long long)(regs[31] & 0x3fff),
                        (unsigned long long)(regs[30] - 0xffffff8008080000ULL));
                    if (write(ofd, line, n) > 0) batch++;
                }
            }
            tail += hdr.size;
        }
        meta->data_tail = tail;
        if (ofd >= 0 && batch) fsync(ofd);
    }
    if (ofd >= 0) close(ofd);
    return 0;
}
