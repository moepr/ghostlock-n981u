/* A603: QEMU 试验台 supervisor
 *  - 从 /proc/cmdline 读 G12_* 全部开关
 *  - fork 子进程：setgid/setuid(G12_GUEST_UID) → exec /glf
 *  - 父进程（root）每 100ms 读 /proc/<pid>/status 的 Uid 行：
 *      出现 "0\t0\t0\t0" ⇒ 打印 [SUP] ROOT! 并退出
 *  - 子进程没退出但也没变 0 ⇒ 超时后杀掉，下一轮
 *  - 子进程崩了 ⇒ 从 /dev/kmsg 捞最后一条 "x27: ffff...." 的 pi_blocked_on，
 *      按 stack_base = x27 - 0x3c38 重算 G12_SB_ABS 后重试（自校准）
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/types.h>

static int con = -1;
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (con >= 0 && n > 0) { ssize_t w = write(con, b, (size_t)n); (void)w; }
}

/* 从 /dev/kmsg 里找最后一条 Oops 的 x27（= task->pi_blocked_on） */
static unsigned long last_x27(void)
{
    int fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
    unsigned long found = 0;
    if (fd < 0) return 0;
    char rec[1024];
    ssize_t n;
    while ((n = read(fd, rec, sizeof rec - 1)) > 0) {
        rec[n] = 0;
        char *p = rec;
        while ((p = strstr(p, "x27:")) != NULL) {
            unsigned long v = strtoul(p + 4, NULL, 16);
            if (v) found = v;
            p += 4;
        }
    }
    close(fd);
    return found;
}

static int read_uid_line(pid_t pid, char *out, size_t cap)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/status", (int)pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char buf[4096];
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;
    char *u = strstr(buf, "\nUid:");
    if (!u) u = strstr(buf, "Uid:");
    if (!u) return 0;
    char *e = strchr(u, '\n');
    size_t len = e ? (size_t)(e - u) : strlen(u);
    if (len >= cap) len = cap - 1;
    memcpy(out, u, len);
    out[len] = 0;
    return 1;
}

static void apply_env(char *buf)
{
    char *save = NULL;
    for (char *tok = strtok_r(buf, " \t\n", &save); tok; tok = strtok_r(NULL, " \t\n", &save)) {
        if (strncmp(tok, "G12_", 4) != 0) continue;
        char *eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        setenv(tok, eq + 1, 1);
    }
}

int main(void)
{
    mkdir("/proc", 0755);
    mkdir("/dev", 0755);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    con = open("/dev/console", O_WRONLY);

    /* 1) 先读 initramfs 里的 /env.txt（★A603: 长 cmdline 会让 guest 静默不启动，>~500B 就别放 cmdline 了） */
    char buf[4096];
    int n = -1;
    FILE *f = fopen("/env.txt", "r");
    if (f) { n = (int)fread(buf, 1, sizeof buf - 1, f); fclose(f);
             if (n > 0) { buf[n] = 0; apply_env(buf); say("[SUP] env.txt applied\n"); } }
    /* 2) cmdline 覆盖（短小覆盖项） */
    f = fopen("/proc/cmdline", "r");
    if (f) { n = (int)fread(buf, 1, sizeof buf - 1, f); fclose(f);
             if (n > 0) { buf[n] = 0; apply_env(buf); } }

    unsigned guest_uid = 0;
    const char *gu = getenv("G12_GUEST_UID");
    if (gu && gu[0]) guest_uid = (unsigned)strtoul(gu, NULL, 0);
    int max_try = 6;
    const char *mt = getenv("G12_SUP_TRIES");
    if (mt && mt[0]) max_try = atoi(mt);

    for (int t = 0; t < max_try; t++) {
        say("[SUP] try=%d SB_ABS=%s\n", t, getenv("G12_SB_ABS") ? getenv("G12_SB_ABS") : "(unset)");
        pid_t pid = fork();
        if (pid == 0) {
            if (guest_uid) { if (setgid(guest_uid) || setuid(guest_uid)) _exit(97); }
            char *av[] = { "glf", "root", NULL };
            execv("/glf", av);
            _exit(98);
        }
        if (pid < 0) { say("[SUP] fork failed\n"); return 1; }

        int secs = 20;
        const char *sc = getenv("G12_SUP_SECS");
        if (sc && sc[0]) secs = atoi(sc);
        int hit = 0, status = 0;
        for (int k = 0; k < secs * 10; k++) {
            usleep(100 * 1000);
            char ul[128];
            if (read_uid_line(pid, ul, sizeof ul)) {
                if (ul[4] == '0' && (ul[5] == '\t' || ul[5] == ' ')) {
                    say("[SUP] ROOT! %s\n", ul);
                    hit = 1;
                    break;
                }
            }
            if (waitpid(pid, &status, WNOHANG) == pid) { status = -1; break; }
        }
        if (hit) {
            for (;;) sleep(3600);
        }
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        say("[SUP] try=%d ended (status=%d)\n", t, status);

        unsigned long x27 = last_x27();
        if (x27) {
            unsigned long sb = x27 - 0x3c38UL;
            if ((sb & 0x3fffUL) == 0) {
                char b[32];
                snprintf(b, sizeof b, "0x%lx", sb);
                setenv("G12_SB_ABS", b, 1);
                say("[SUP] recalibrate from x27=%#lx -> SB_ABS=%s\n", x27, b);
            } else {
                say("[SUP] x27=%#lx not usable (sb=%#lx misaligned)\n", x27, sb);
            }
        } else {
            say("[SUP] no x27 found in kmsg\n");
        }
    }
    say("[SUP] give up\n");
    for (;;) sleep(3600);
    return 0;
}
