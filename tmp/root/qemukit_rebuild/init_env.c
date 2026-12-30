/* A600: QEMU 试验台用的 init —— 从 /proc/cmdline 里解析 G12_* 开关，
 * 全部 setenv 后 exec /glf。这样每次实验只需改 qemu 的 -append，不用重编 launcher。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>

int main(void)
{
    mkdir("/proc", 0755);
    mkdir("/dev", 0755);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);

    int fd = open("/dev/console", O_WRONLY);
    char buf[4096];
    int n = -1;
    FILE *f = fopen("/proc/cmdline", "r");
    if (f) { n = (int)fread(buf, 1, sizeof buf - 1, f); fclose(f); }
    if (n <= 0) { if (fd >= 0) write(fd, "[init_env] no cmdline\n", 22); }
    else {
        buf[n] = 0;
        char *save = NULL;
        for (char *tok = strtok_r(buf, " \t\n", &save); tok; tok = strtok_r(NULL, " \t\n", &save)) {
            if (strncmp(tok, "G12_", 4) != 0) continue;
            char *eq = strchr(tok, '=');
            if (!eq) continue;
            *eq = 0;
            setenv(tok, eq + 1, 1);
            if (fd >= 0) { char m[192]; int k = snprintf(m, sizeof m, "[init_env] %s=%s\n", tok, eq + 1); write(fd, m, k); }
        }
    }
    /* ★A602: 先把 init 降权到 2000，再 exec glf —— 否则 guest 进程天生 uid=0，
     * "变成 root" 这类判据在 QEMU 里完全无效（A600 的更正）。 */
    {
        const char *gu = getenv("G12_GUEST_UID");
        if (gu && gu[0]) {
            unsigned u = (unsigned)strtoul(gu, NULL, 0);
            if (setgid(u) == 0 && setuid(u) == 0) {
                if (fd >= 0) { char m[128]; int k = snprintf(m, sizeof m, "[init_env] dropped to uid=%u\n", u); if (write(fd, m, k) < 0) {} }
            } else if (fd >= 0) {
                if (write(fd, "[init_env] drop failed\n", 24) < 0) {}
            }
        }
    }
    char *av[] = { "glf", "root", NULL };
    execv("/glf", av);
    if (fd >= 0) write(fd, "[init_env] execv failed\n", 24);
    for (;;) sleep(3600);
    return 0;
}
