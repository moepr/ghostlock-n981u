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

## 已知未完成

结构化 waiter + 自引用假锁写入后，`rt_mutex_adjust_prio_chain` 未进入 `rt_mutex_dequeue`/erase，
也未走 `try_to_wake_up`。下一步在 QEMU（同版本 4.19.113）断链打印
`lock/owner/rb_leftmost/requeue` 定位退出点，详见 `NEXT_SESSION.md`。

## 免责

仅用于自有设备的漏洞研究与修复验证。
