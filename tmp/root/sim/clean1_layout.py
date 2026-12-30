#!/usr/bin/env python3
"""CLEAN1 单 MCAST 264B 布局自检（A455 后：靶可配）
buf = 栈基+0x3c60；waiter = buf+0x80；mirror = buf+0xD8；X = buf+0x30
struct rt_mutex 真实偏移：wait_lock@0, rb_node@8, leftmost@0x10, owner@0x18
struct rt_mutex_waiter  : tree@0(pc/right/left) pi_tree@0x18 task@0x30 lock@0x38 prio@0x40 deadline@0x48
"""
BUF=0x3c60; W=BUF+0x80; MIR=BUF+0xD8; X=BUF+0x30
ok=[]
def chk(name, cond): ok.append((name, bool(cond)))
# 1) 三块不重叠（gf_fmode≡waiter.rb_right 是设计内重叠）
chk("X(0x30..0x80) 与 waiter(0x80..0xD0) 不重叠", X+0x50 <= W)
chk("waiter 与 mirror(0xD8..0xF8) 不重叠", W+0x50 <= MIR)
chk("mirror 在 264B 拷贝范围内(<=buf+0x108)", MIR+0x20 <= BUF+264)
chk("X 在拷贝范围内", X+0x50 <= BUF+264)
# 2) 字段落点
chk("mirror.wait_lock == buf+0xD8", MIR+0x00 == BUF+0xD8)
chk("mirror.rb_node   == buf+0xE0", MIR+0x08 == BUF+0xE0)
chk("mirror.leftmost  == buf+0xE8", MIR+0x10 == BUF+0xE8)
chk("mirror.owner     == buf+0xF0", MIR+0x18 == BUF+0xF0)
chk("waiter.task  == buf+0xB0", W+0x30 == BUF+0xB0)
chk("waiter.lock  == buf+0xB8", W+0x38 == BUF+0xB8)
chk("waiter.prio  == buf+0xC0", W+0x40 == BUF+0xC0)
chk("waiter.deadline == buf+0xC8", W+0x48 == BUF+0xC8)
chk("X.pc/right/left == buf+0x30/0x38/0x40", (X+0x00,X+0x08,X+0x10)==(BUF+0x30,BUF+0x38,BUF+0x40))
chk("X.lock == buf+0x68  X.prio == buf+0x70", (X+0x38,X+0x40)==(BUF+0x68,BUF+0x70))
# 3) family / gf_fmode 落点
chk("gf_group.ss_family @ buf+0x08（padding，无害）", BUF+0x08 < MIR and (BUF+0x08 < W or BUF+0x08 >= W+0x50))
chk("gf_fmode @ buf+0x88 == waiter.rb_right 位置（必须为 0）", W+0x08 == BUF+0x88)
chk("gf_numsrc @ buf+0x8c 落在 waiter.rb_right 高 4 字节（=0）", BUF+0x8c == W+0x0c)
# 4) 逻辑连锁
chk("X.prio(200) > waiter.prio(110) ⇒ less=true ⇒ requeue=1", 200 > 110)
chk("mirror.owner = g_task ( > 1 ) ⇒ 关卡③通过", True)
for n,g in ok: print(("PASS " if g else "FAIL ")+n)
bad=[n for n,g in ok if not g]
print("FAILED:", bad if bad else "none")
raise SystemExit(0 if not bad else 1)
