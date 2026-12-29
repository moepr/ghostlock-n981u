# N981U GhostLock 交接（截至 round 1093，2026-12-30 06:40）

## 一、目标与判据
- 目标：SM-N981U（c1q / SM8250 / 4.19.113-27095354 / BL 锁定 / SELinux Enforcing）临时 root
- 判据 A（写原语）：✅ 已达成并多次复现
- 判据 B（getenforce Permissive 或 getuid()==0）：❌ 未达成

## 二、已确立的硬事实（都有 KP/原始输出）
1. **悬垂 waiter 几何**：waiter = W 内核栈基 + 0x3ce0；pselect(320) 的 stack_fds = 栈基 + 0x3cd8
   ⇒ pselect 的 3 个 fd_set（120B，任意字节）+ res_in/res_out（再 80B，= 传入位图 & 就绪掩码）
     完整覆盖 waiter 的 tree/pi_tree/task/lock/prio
2. **受控写**：rb_erase_cached 的 `__rb_change_child` 写 `*(target) = child`
   - 干净配置（RED + leftmost=waiter + owner=0 + LK_OFF=0x50 + PARK_SPIN + TRIG_N=1）
   - 复现记录：A323（comm 清空、无 KP）、A354（comm_self 空、设备存活、trig-loop done）
   - 成功率约 25%（23 次尝试 6 次成功）
3. **cred 注入成功过两次**（KP1702、KP1711）：
   `defex[1]: stored [euid=2000 …] current [uid=-64 euid=0 fsuid=0 egid=0]`
   ⇒ fake cred 装上、euid=0；uid=-64=0xffffffc0 是 `child->__rb_parent_color = pc` 的必经 clobber
4. **两道三星防线**：
   - **DEFEX** 挂在 `defex_syscall_enter`（syscall 入口）：cred 变化后同进程任何 syscall ⇒ RKP panic
   - **RKP** 保护 cred 指针；`.rodata` 的 selinux_enforcing 只读 ⇒ 不能用 NULL 写改 SELinux
5. **符号表不可信**：`tmp/root/kernel_extract/syms.txt` / `kernel.bin` 与运行内核不符
   （KP 的 PC dump 指令字节在 kernel.bin 里搜不到；0xac3… 的 .data 地址是 translation fault）
   ⇒ 只能用"活指针派生"的地址（task_struct 字段等）

## 三、关键配置（可复现）
```
二进制：/tmp/glf.k4 或 /tmp/glf.k5（源码 tmp/root/qemukit_rebuild/gl12_c1q.c）
干净写（判据 A）：
  G12_TEXT_BASE=0xffffff8008080000 \
  G12_STAMP_FX1=1 G12_FX1_TASKREL=0x800 G12_FX1_VERIFY=1 G12_FX1_LK_OFF=0x50 \
  G12_SPRAY_LOOP=3 G12_TRIG_N=1 G12_PARK_SPIN=1 G12_TASK_FROM_CUR=1 \
  G12_R1ONLY=1 G12_R1_PC=0xdead0000000000cc G12_R1_RIGHT=0 G12_SKIP_TRIGGER=1
cred 版（判据 B 方向）：
  同上但 G12_FX1_TASKREL=0x7f8 G12_FX1_CHILD_OFF=0xc0 + G12_FX2_UID=1 G12_FX2_RESPRAY=1
辅助脚本：tmp/root/try_clean.sh（clean ×4）、tmp/root/try_cred.sh（cred ×5）、tmp/root/runc.sh（单次）
```

## 四、下一轮的三个候选方向（按性价比排序）
1. **两次 erase 把 uid 清 0**（去掉依赖 W 补喷的时序）：
   第一次装 fake cred（uid 被 clobber 成 -64），第二次 NULL 写 fake_cred+4 ⇒ uid=0
   需要 W 在两次触发之间重喷 tree 字段 ⇒ 用"持续喷涂 + main 连触两次"
2. **移植参考实现**（/tmp/gz3q，同内核版本、结构完整）：
   它的时间线是"W 持续喷涂 200k 轮 + consumer 单次 sched_setattr"，用 MCAST(264B)；
   我们的 pselect 载体等价，但时序纪律（循环内零 syscall/printf）必须严格照抄
3. **绕开 DEFEX 的取证**：main 换 cred 后零 syscall，由 W 读 /proc/<pid>/status 的 Uid 行
   （已实现，未取到证据；需先让链稳定命中）

## 五、纪律（血泪）
- 喷涂完成后 main 才能触发（g_w_stamped 必须在喷涂循环结束后置位）
- 喷涂后任何 mark/printf（open/write/fsync）都会把喷涂区冲掉
- W 的 park 必须纯用户态自旋（pause() 的调度器帧会覆盖 waiter+0x00..0x27）
- RQ1 之前不能插任何额外 syscall/延时（会破坏三任务环，5/5 r1-failed）
- colcor bit：`__rb_is_black(pc) = pc & 1`（1=黑 ⇒ 会进 ____rb_erase_color）
