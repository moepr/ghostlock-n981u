
/* ── 4.19 chain 几何（QEMU 4.19.113 实测，见 A135/A136）── */
#define WAITER_DEPTH_FUTEX_LOCK_PI  0x3c38ULL  /* [M] 16KB 栈，距栈顶 0x3c8 */
#define PS_STACK_FDS_DELTA          0x3cc8ULL  /* [M] core_sys_select 的 stack_fds */
#define TASK_PI_BLOCKED_ON_OFF      0x6e8      /* [M] QEMU 构建（设备为 0x8d8，勿混用） */
#define TSS_OSID_OFF                0
/* 判据 A 的写点：rtmutex.c:665  rt_mutex_dequeue(lock, waiter) */
#define CHAIN_TRY_WAITLOCK_OFF      0x108      /* [M] 设备 adjust_prio_chain+0x108 = bl _raw_spin_trylock */
#define CHAIN_DEADLOCK_CHK_LINE     600        /* lock == orig_lock || owner(lock)==top_task ⇒ -EDEADLK */
#define CHAIN_DEQUEUE_LINE          665        /* rt_mutex_dequeue = 目标 */

/* rt_mutex 布局（设备反汇编实测，A138） */
#define RTMUTEX_WAIT_LOCK_OFF   0x00
#define RTMUTEX_RB_NODE_OFF     0x08
#define RTMUTEX_RB_LEFTMOST_OFF 0x10
#define RTMUTEX_OWNER_OFF       0x20   /* ★ 不是 0x18 */
/* 设备符号 */
#define SYM_REMOVE_WAITER_ABS            0xffffff8008147db4ULL
#define SYM_RT_MUTEX_CLEANUP_PROXY_ABS   0xffffff80081480b4ULL
#define SYM_RT_MUTEX_START_PROXY_ABS     0xffffff8008147d14ULL
#define SYM_FUTEX_REQUEUE_ABS            0xffffff8008190864ULL

/* pselect fd_set 重映射（A147，nfds=320）：
 *   内核 buf 240B；buff[0..39]←fs[0..39]  buff[40..79]←fs[64..103]  buff[80..119]←fs[128..167]
 *   waiter = buf - 0x10  ⇒ 各字段的用户 fs 偏移：
 *   waiter+0x10 left    → fs+0x00      waiter+0x18 pi.pc   → fs+0x08
 *   waiter+0x20 pi.right→ fs+0x10      waiter+0x28 pi.left → fs+0x18
 *   waiter+0x30 task    → fs+0x20      waiter+0x38 lock    → fs+0x40
 *   waiter+0x40 prio    → fs+0x48      waiter+0x48 deadline→ fs+0x50
 *   （waiter+0x00 tree.pc / +0x08 tree.right 在 buf 之前，pselect 覆盖不到）
 */
#define PS_FS_LEFT    0x00
#define PS_FS_PIPC    0x08
#define PS_FS_PIR     0x10
#define PS_FS_PIL     0x18
#define PS_FS_TASK    0x20
#define PS_FS_LOCK    0x40
#define PS_FS_PRIO    0x48
#define PS_FS_DL      0x50
