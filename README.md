# GhostLock (CVE-2026-43499) — SM-N981U (c1q) 临时 root 研究

面向 **SM-N981U（c1q / SM8250 / Linux 4.19.113-27095354 / BL 锁定 / SELinux Enforcing）**
的 `rtmutex remove_waiter()` 栈 UAF（CVE-2026-43499，别名 GhostLock）利用研究记录。

## 仓库内容

| 路径 | 说明 |
|---|---|
| `tmp/root/PROJECT_STATE.md` | 完整研究日志（§一 … §二六七三，含每一步的原始输出） |
| `tmp/root/DO_NOT_REDERIVE.md` | 防重复清单 A1–A846：已证伪的路径 + 已确证的事实 |
| `tmp/root/NEXT_SESSION.md` | 交接文档：当前状态与下一步实验配方 |
| `tmp/root/target_c1q_419.h` | 本机（c1q）符号/结构偏移表（本机 `kernel.bin`+`relocs.txt` 验证） |
| `tmp/root/qemukit_rebuild/` | 触发/写入原语的 C 源码（`gl12_c1q.c` 等） |
| `tmp/root/a59/` | a59 路线：`a55_root_client`、`a59_server.so`、`ionstack_perf_target`、`smg781w_hybrid_exp32`、runner 脚本（README 有对应表） |
| `tmp/root/artifacts/reboot_test.sh` | 多轮重启可靠性测试（reboot → oneclick_end → 验证 LSPosed） |
| `WRITEUP.md` | 英文版技术说明（exploit 链 + userspace Magisk + payload/profile 怎么造） |

> 内核镜像（`kernel.bin`/`vmlinux.elf`）、KP 原始日志（`kp/*.gz`）体积过大，未入库。

## 已确证的关键事实（摘要）

- 触发：`FUTEX_CMP_REQUEUE_PI` 回滚返回 `-EDEADLK` ⇒ `remove_waiter()` 用 `current` 而非
  `waiter->task` ⇒ `pi_blocked_on` 悬垂指向栈上 `rt_mutex_waiter`。
- 本机触发率：修复 `IP_ADD_MEMBERSHIP` 后 **1/1**（此前 1/13 是 stamp 从未成功的测量误差）。
- 本机偏移（本机 Kernel 验证）：`task->cred=0x7f8`、`real_cred=0x7f0`、`pi_lock=0x8c8`、
  `cred->uid=4`、`euid=0x14`、`cred->security=0x78`、`tss->sid=4`；
  `rt_mutex_waiter = {tree@0, pi_tree@0x18, task@0x30, lock@0x38, prio@0x40, deadline@0x48}`（0x50）。
- **栈写入原语**：`pselect6(nfds=320)` 的 `fd_set` 栈缓冲落在 `栈基+0x3cc8`，
  其偏移 `0x40` 正好是 `waiter->lock` ⇒ 可完整控制 waiter 结构（全填充实验已证：内核会解引用该值）。

## 当前状态（2027-01-03 更新）

**一键 root 全自动链路已通**：重启 → 约 6.5–7 分钟到 LSPosed 已激活（实测 reboot#7–#16）。

```
开机 → adbkeep 起 Shizuku → 广播 N981U_ONECLICK → Magisk app 的 N981uJobService
  → N981uAuto.runAll：
     ① Shizuku 就绪
     ② 内置 exploit（N981uExploit：assets/kernel_profiles/4.19.113-27095354.conf + assets/gl/*
        + jniLibs 的 libghostlock_s20.so / liba59_server.so / liba55_root_client.so /
          libperf_target.so / libhybrid_exp32.so；Shizuku newProcess stage 到
          /data/local/tmp/ghostlock-app → LD_PRELOAD 跑 payload.command）
     ③ 等 a55su（uid=0）
     ④ t9.sh → v32/redo.sh
     ⑤ 一键脚本（su -c setsid sh）：chcon → nsenter -t 1 -m 做 DEFEX 软链
        → policy_live.sh → kill zygote64 → 等 system_server 换新 + boot_completed + sleep 45
        → lspd → RegSerial → kill zygiskd64 → am force-stop/start com.android.settings（触发 fork）
        → kill system_server → sleep 20 → done
```

- **PhantomSU 已不需要**：exploit 已搬进 Magisk app（`moepr/Magisk` 分支 `n981u`），
  PhantomSU app 已卸载；卸载后再重启验证一次成功。
- **LSPosed 已激活（2.2.3 (7982) API 102）**：管理器是寄生管理器（包名 com.android.shell，
  从通知「LSPosed 已加载」点开）；system_server maps `lsposed ×3`、zygote maps `libzygisk ×3`。
- **测试**：reboot 多轮成功 8/10（2 次失败：1 次 adbkeep 广播竞态已修，1 次 exploit 概率性
  kernel panic，重试成功）。
- 临时 root：KASLR 泄漏 → page holder → hybrid rb_erase 写 `ashmem_misc.fops` →
  a59 taskwork 路线 → **uid=0 服务**（abstract socket `@smg986u1.g49`）。
- 关键坑：`a59_server.so` 必须 **bionic** 版（A764）；DEFEX 软链必须在 init/shell mount
  namespace 里做（app namespace 里 rm EBUSY → `nsenter -t 1 -m`）；live policy 需
  `allow zygote domain fd use`；kill zygote 后不能太快 kill system_server（A845）。
- 已确认死路：直接写 `cred+4` / `task->cred` 被三星 RKP `security_integrity_current()` panic（A760）。
- root 客户端：`tmp/root/a59/a55_root_client`；a59 目录含 `ionstack_perf_target` /
  `smg781w_hybrid_exp32`（见 `tmp/root/a59/README.md`）。
- 改版 Magisk v31.1（no-memfd 3 处补丁）：`tmp/root/artifacts/magisk_v31_nomemfd/`。
- 详细证据：`tmp/root/DO_NOT_REDERIVE.md` A838–A846；英文说明 `WRITEUP.md`。

**下一步（待做）**：继续提高 exploit 成功率（目前偶发 kernel panic）；评估把一键流程接入
Magisk app 的 UI（N981U tab 已有步骤卡片）；清理/更新 WRITEUP 里 PhantomSU 相关段落。

## 免责

仅用于自有设备的漏洞研究与修复验证。
