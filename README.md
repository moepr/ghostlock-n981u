# GhostLock (CVE-2026-43499) — SM-N981U (c1q) 临时 root 研究

面向 **SM-N981U（c1q / SM8250 / Linux 4.19.113-27095354 / BL 锁定 / SELinux Enforcing）**
的 `rtmutex remove_waiter()` 栈 UAF（CVE-2026-43499，别名 GhostLock）利用研究记录。

## 仓库内容

| 路径 | 说明 |
|---|---|
| `tmp/root/PROJECT_STATE.md` | 完整研究日志（§一 … §二六七三，含每一步的原始输出） |
| `tmp/root/DO_NOT_REDERIVE.md` | 防重复清单 A1–A133：已证伪的路径 + 已确证的事实 |
| `tmp/root/NEXT_SESSION.md` | 交接文档：当前状态与下一步实验配方 |
| `tmp/root/target_c1q_419.h` | 本机（c1q）符号/结构偏移表（本机 `kernel.bin`+`relocs.txt` 验证） |
| `tmp/root/qemukit_rebuild/` | 触发/写入原语的 C 源码（`gl12_c1q.c` 等） |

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

## 当前状态（2027-01-01 更新）

**临时 root 已打通（SM-N981U / 4.19.113-27095354）**：KASLR 泄漏 → page holder → hybrid rb_erase
写 `ashmem_misc.fops` → a59 taskwork 路线（`taskwork-native-setexec-shell-root`）→ **uid=0 服务**
（`service-proof ok=1`，service pid `Uid: 0 0 0 0`，abstract socket `@smg986u1.g49`）。

- 关键坑：`a59_server.so` 必须用 **bionic** 版（glibc 版 `NEEDED libc.so.6` → LD_PRELOAD 必失败，
  服务永不建立、service-proof 恒 0）。见 `tmp/root/DO_NOT_REDERIVE.md` A764。
- 复现：`tmp/root/a59/a59_loop.sh`（重启后重跑；成功后 `a55_root_client -c <cmd>` / 设备上 `a55su <cmd>`）。
- 已确认死路（不要重走）：直接写 `cred+4` 或 `task->cred` 会被三星 RKP 的
  `security_integrity_current()`（bp_cred/bp_task 校验）panic 掉（A760）。
- root 客户端：`tmp/root/a59/a55_root_client`；a55 协议（abstract name / nonce / expected pid）。
- 临时 root 特性：`u:r:shell:s0`、重启即失。

**下一步（进行中）**：KernelSU 类 root 管理器 —— 走 PhantomSU 路线（fork `moepr/PhantomSU`，
构建机 上构建，已改 N981U profile 三处 offset；APK 已装、Shizuku 已授权；正在把 N981U payload 放进 APK
并修 hash/stage 报错）。详见 `tmp/root/DO_NOT_REDERIVE.md` A769–A775。

## 免责

仅用于自有设备的漏洞研究与修复验证。
