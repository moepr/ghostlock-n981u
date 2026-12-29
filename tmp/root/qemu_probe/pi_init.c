#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <sys/mount.h>
#include <linux/futex.h>

static int F = 0;
static volatile int tid_b = 0;

static void *thb(void *a)
{
    (void)a;
    tid_b = (int)syscall(SYS_gettid);
    printf("[pi] B tid=%d entering LOCK_PI\n", tid_b); fflush(stdout);
    long r = syscall(SYS_futex, &F, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
    printf("[pi] B LOCK_PI ret=%ld errno=%d\n", r, errno); fflush(stdout);
    for (;;) pause();
    return NULL;
}

int main(void)
{
    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    printf("[pi] init start\n"); fflush(stdout);
    errno = 0;
    long r = syscall(SYS_futex, &F, FUTEX_LOCK_PI, 0, NULL, NULL, 0);
    printf("[pi] main LOCK_PI ret=%ld errno=%d (main owns F)\n", r, errno); fflush(stdout);
    pthread_t t; pthread_create(&t, NULL, thb, NULL);
    sleep(8);   /* 给 gdb 留 attach 时间 */
    printf("[pi] TRIGGER sched_setattr(B)\n"); fflush(stdout);
    struct { unsigned int size, policy; unsigned long long flags; int nice;
             unsigned int priority; unsigned long long rt, dl, period; } sa;
    memset(&sa, 0, sizeof sa);
    sa.size = (unsigned)sizeof sa; sa.policy = 3; sa.nice = 19;
    errno = 0;
    long rr = syscall(274, (int)tid_b, &sa, 0);
    printf("[pi] sched_setattr ret=%ld errno=%d\n", rr, errno); fflush(stdout);
    for (;;) pause();
    return 0;
}
