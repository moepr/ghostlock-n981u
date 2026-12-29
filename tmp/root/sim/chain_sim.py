#!/usr/bin/env python3
# 4.19 rt_mutex_adjust_prio_chain [5]-[13] + rb_erase/rb_add 的模拟器
# 目的：验证 G12_CLEAN1 的假结构能否「写落地 + 干净 return 0」
import sys

WA = dict(tree=0, pi=0x18, task=0x30, lock=0x38, prio=0x40, dl=0x48, size=0x50)
RTM = dict(wl=0, root=0x10, left=0x18, owner=0x20, size=0x28)

class Mem(dict):
    def rd(self, a, n=8):
        v = 0
        for i in range(n):
            v |= (self.get(a+i, 0) & 0xff) << (8*i)
        return v
    def wr(self, a, v, n=8):
        for i in range(n):
            self[a+i] = (v >> (8*i)) & 0xff

class Sim:
    def __init__(self):
        self.m = Mem(); self.log = []
    def put(self, a, v, n=8):
        self.m.wr(a, v, n)
    # --- struct helpers ---
    def f(self, base, off, n=8): return self.m.rd(base+off, n)
    def setf(self, base, off, v, n=8): self.m.wr(base+off, v, n)

def rb_erase_cached(sim, node, root):
    """4.19 lib/rbtree.c: 只模拟我们走到的 !tmp（无左孩子）分支"""
    left = sim.f(node, 8)
    right = sim.f(node, 16)
    sim.log.append(f"erase: node={node:#x} left={left:#x} right={right:#x}")
    if left != 0:
        sim.log.append("  ✗ 走了 left!=0 分支（本设计要求 left==0）"); return False
    # rb_erase_cached: if (root->rb_leftmost == node) root->rb_leftmost = rb_next(node)
    if sim.f(root, 8) == node:
        sim.log.append("  ! leftmost==node ⇒ 会调用 rb_next（本设计应避免）"); return False
    pc = sim.f(node, 0)
    parent = pc & ~3
    if parent == 0:
        sim.log.append("  parent==0 ⇒ root->rb_node = child（污染）")
        sim.setf(root, 0, right); return False
    if sim.f(parent, 16) == node:
        sim.log.append(f"  ✗ parent->rb_left == node（会走另一支）"); return False
    sim.log.append(f"  **write: *({parent+8:#x}) = {right:#x}**")
    sim.setf(parent, 8, right)              # parent->rb_right = child
    if right:
        sim.setf(right, 0, pc)              # child->__rb_parent_color = pc
        sim.log.append(f"  (附带) *({right:#x}) = {pc:#x}")
    sim.setf(node, 0, node)                 # RB_CLEAR_NODE
    return True

def rt_mutex_enqueue(sim, lock, waiter, prio):
    """rb_add_cached：从 rb_root 下降，按 prio 比较；结束时把节点挂上"""
    link_parent = 0; leftmost = True; link = (lock, RTM['root'])
    root_node = sim.f(lock, RTM['root'])
    cur = root_node; parent = 0; went_left = True
    while cur:
        parent = cur
        eprio = sim.f(cur + WA['prio'] - WA['tree'] if False else cur + WA['prio'], 4)
        # 注意：cur 是 tree_entry 地址（waiter+0），prio 在 waiter+0x40
        eprio = sim.f(cur + WA['prio'], 4)
        if prio < eprio:
            went_left = True; nxt = sim.f(cur, 16)     # parent->rb_left
        else:
            went_left = False; nxt = sim.f(cur, 8)     # parent->rb_right
        cur = nxt
    sim.log.append(f"enqueue: parent={parent:#x} went_left={went_left} leftmost_before={sim.f(lock, RTM['left']):#x}")
    sim.setf(waiter, 0, parent | (0 if went_left else 0))   # __rb_parent_color = parent (red)
    sim.setf(waiter, 8, 0); sim.setf(waiter, 16, 0)
    if parent == 0:
        sim.setf(lock, RTM['root'], waiter)
    elif went_left:
        sim.setf(parent, 16, waiter)
    else:
        sim.setf(parent, 8, waiter)
    if went_left:
        sim.setf(lock, RTM['left'], waiter)          # rb_insert_color_cached 的 newleft
    sim.log.append(f"  after: root={sim.f(lock, RTM['root']):#x} leftmost={sim.f(lock, RTM['left']):#x}")

def top_waiter(sim, lock):
    lm = sim.f(lock, RTM['left'])
    return lm

def adjust(sim, waiter, lock, top_task, owner):
    """[5]..[13]"""
    sim.log.append("== [5] trylock(&lock->wait_lock) ==")
    wl = sim.f(lock, RTM['wl'], 4)
    if wl != 0: sim.log.append("  ✗ wait_lock != 0"); return ('retry', None)
    sim.log.append("  ok")
    sim.log.append("== [6] owner(lock) vs top_task ==")
    ow = sim.f(lock, RTM['owner'])
    if ow == top_task: sim.log.append(f"  ✗ owner==top_task({top_task:#x}) ⇒ -EDEADLK"); return ('edeadlk', None)
    sim.log.append(f"  owner={ow:#x} != top_task={top_task:#x} ok")
    pre = top_waiter(sim, lock)
    sim.log.append(f"== [7] prerequeue_top_waiter={pre:#x} ==")
    if not rb_erase_cached(sim, waiter, lock): return ('erase-fail', None)
    sim.log.append("  waiter->prio = task->prio (=110)")
    sim.setf(waiter, WA['prio'], 110, 4)
    rt_mutex_enqueue(sim, lock, waiter, 110)
    sim.log.append("== [8] unlock pi_lock / put_task ==")
    sim.log.append("== [9] owner(lock)==0 ? ==")
    ow = sim.f(lock, RTM['owner'])
    if ow == 0:
        sim.log.append("  owner==0 ⇒ 会 wake_up_process(top->task)"); return ('wake', None)
    sim.log.append(f"  owner={ow:#x} != 0 ⇒ 不 wake ✓")
    sim.log.append("== [10] task = owner; get_task_struct; lock pi_lock ==")
    sim.log.append("== [11] waiter == top_waiter(lock) ? ==")
    top = top_waiter(sim, lock)
    if waiter == top:
        sim.log.append("  ✗ waiter==top ⇒ dequeue_pi(task, prerequeue)（prerequeue 可能为 NULL ⇒ 崩）"); return ('pi-ops', None)
    if pre == waiter:
        sim.log.append("  ✗ pre==waiter ⇒ 第二分支"); return ('pi-ops2', None)
    sim.log.append(f"  waiter={waiter:#x} != top={top:#x} 且 pre={pre:#x} != waiter ⇒ 空操作 ✓")
    sim.log.append("== [12] next_lock = task_blocked_on_lock(owner) ==")
    sim.log.append("  owner(main) 未阻塞 ⇒ NULL ⇒ [13] 双 unlock → out_put_task → return 0 ✓✓✓")
    return ('clean0', None)

def run(base=0xffffffff81000000, target=None, write_val=0, X_prio=50):
    BUF = base + 0x3c60
    LK = BUF; X = BUF + 0x30; W = BUF + 0x80
    sim = Sim()
    target = target if target else BUF + 0x2000
    # ---- 造 CLEAN1 结构（与 gl12_c1q.c 的 G12_CLEAN1 完全一致）----
    sim.setf(LK, RTM['wl'], 0, 8)
    sim.setf(LK, RTM['root'], X)
    sim.setf(LK, RTM['left'], X)
    sim.setf(LK, RTM['owner'], 0xffff0000dead0000)     # main 的 task（占位）
    sim.setf(X, 0, 0); sim.setf(X, 8, 0); sim.setf(X, 16, 0)
    sim.put(X + WA['lock'], LK)
    sim.put(X + WA['prio'], X_prio, 4)
    sim.setf(W, 0, target - 8)                          # pc = 目标-8（偶数 ⇒ parent≠0）
    sim.setf(W, 8, write_val)                           # right = 要写的值
    sim.setf(W, 16, 0)
    sim.setf(W, WA['pi'], 0); sim.setf(W, WA['pi']+8, 0); sim.setf(W, WA['pi']+16, 0)
    sim.setf(W, WA['task'], 0)
    sim.setf(W, WA['lock'], LK)
    sim.setf(W, WA['prio'], 110, 4)
    sim.setf(W, WA['dl'], 0)
    # 目标页先填一个已知值，方便验证
    sim.put(target, 0x4141414141414141)
    res = adjust(sim, W, LK, top_task=0xffff0000c1c10000, owner=None)
    for l in sim.log: print(l)
    print(f"\n结果: {res[0]}")
    print(f"目标地址 {target:#x} 的最终值 = {sim.m.rd(target):#x}  (期望 {write_val:#x})")
    ok = (res[0] == "clean0" and sim.m.rd(target) == write_val)
    print("判定:", "✅ 设计成立（写落地 + 干净 return 0）" if ok else "❌ 设计有问题")
    return ok

if __name__ == '__main__':
    print("=== 用例1：写 0 到栈内靶 ===");  a = run()
    print("\n=== 用例2：写指针值（fake cred 地址）==="); b = run(write_val=0xffffffff81000000 + 0x3d00)
    print("\n=== 用例3：X.prio > waiter.prio（应失败：leftmost 变成 waiter）==="); c = run(X_prio=200)
    sys.exit(0 if (a and b and not c) else 1)
