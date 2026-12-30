#!/usr/bin/env python3
"""组合载体（A432）落点自洽性自检
栈上三个定值（均来自实测）：
  waiter = 栈基 + 0x3ce0      (futex 帧)
  bits   = 栈基 + 0x3cd8      (pselect 320 的 6 组起点, A133/A354)
  buf    = 栈基 + 0x3c60      (MCAST 264B 起点, A-记录)
MCAST 写 [buf, buf+264)，pselect 写 [bits, bits+240)
"""
WAITER=0x3ce0; BITS=0x3cd8; BUF=0x3c60
X=WAITER-0x50; LK=BITS+0x50
def wr(ranges, start, n, name):
    ranges.append((start, start+n, name))
def covered(ranges, addr):
    return [nm for a,b,nm in ranges if a <= addr < b]
mcast=[]; psel=[]
wr(mcast, BUF, 264, "MCAST")
wr(psel,  BITS, 240, "PSELECT")
ok=[]
# family 必落点
fam=BUF+0x88
ok.append(("family@buf+0x88 == waiter+0x08 (rb_right)", fam==WAITER+0x08))
ok.append(("family 被 pselect 覆盖 ⇒ rb_right 可重写", bool(covered(psel,fam))))
# waiter 关键字段必须被 pselect 覆盖
for off,nm in ((0x00,"tree.pc"),(0x08,"rb_right"),(0x10,"rb_left"),(0x30,"task"),(0x38,"lock"),(0x40,"prio")):
    ok.append((f"waiter.{nm} 由 pselect 覆盖", bool(covered(psel,WAITER+off))))
# X 的字段必须不被 pselect 覆盖（除 deadline 边界）
for off,nm in ((0x00,"pc"),(0x08,"right"),(0x10,"left"),(0x30,"task"),(0x38,"lock"),(0x40,"prio")):
    ok.append((f"X.{nm} 不被 pselect 覆盖", not covered(psel,X+off)))
ok.append(("X.deadline 落在 pselect in[0]（值 0，可接受）", covered(psel,X+0x48)==["PSELECT"]))
# mirror 字段
for off,nm in ((0x00,"wait_lock"),(0x10,"rb_root"),(0x18,"leftmost"),(0x20,"owner")):
    ok.append((f"mirror.{nm} 由 pselect 覆盖", bool(covered(psel,LK+off))))
# X 与 mirror 不重叠
ok.append(("X 区与 mirror 区不重叠", X+0x50 <= LK))
# X.lock == mirror
ok.append(("X.lock 位置 = X+0x38", (X+0x38)==WAITER-0x18))
print("waiter=%#x bits=%#x buf=%#x X=%#x LK=%#x" % (WAITER,BITS,BUF,X,LK))
for n,g in ok: print(("PASS " if g else "FAIL ")+n)
bad=[n for n,g in ok if not g]
print("FAILED:",bad if bad else "none")
raise SystemExit(0 if not bad else 1)
