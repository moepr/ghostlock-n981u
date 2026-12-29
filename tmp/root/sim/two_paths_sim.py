#!/usr/bin/env python3
"""两条「把 fake_cred.uid 清零」路径的后置条件自检（A371）
A) 零缓冲 pselect 重喷（G12_FX2_RESPRAY）：res_in/res_out/res_ex 全 0 ⇒ bits+0x78..0xf0 归零
   ⇒ uid=0 ✓，但 **waiter 的 lock/tree 字段也被清掉**（链已完成才做，安全）
B) 结构化 phase2（G12_FX_TWO_ERASE）：只改 tree(parent=bits+0xbc, child=0)，
   其余字段保持 ⇒ uid=0 ✓，且 waiter/假锁结构仍自洽（可以再走一次链）
"""
BITS=0x1000000; WAITER=BITS+0x08; LK=BITS+0x50; FC=BITS+0xc0; TASK=0xffffffc001234600
M={}
def put(a,v,n=8):
    for i,b in enumerate((v & ((1<<(8*n))-1)).to_bytes(n,'little')): M[a+i]=b
def get(a,n=8): return int.from_bytes(bytes(M.get(a+i,0) for i in range(n)),'little')
def clr(a,n): 
    for i in range(n): M[a+i]=0

def p1():
    put(BITS+0x08,(TASK+0x7f8-8)); put(BITS+0x10,FC); put(BITS+0x18,0)
    put(BITS+0x38,TASK); put(BITS+0x40,LK); put(BITS+0x48,110,4)
    put(BITS+0x50,0); put(BITS+0x60,0); put(BITS+0x68,WAITER); put(BITS+0x70,0)
    pc=get(BITS+0x08); put(TASK+0x7f8,FC); put(FC,pc)     # erase case1 + clobber
def zip_sizes():
    # 零缓冲 pselect 会写：in/out/exp(0x00..0x78) + res_in/res_out/res_ex(0x78..0xf0)
    return BITS+0x00, 0xc8-0x00

ok=[]
p1(); ok.append(("A0 p1 后 uid=0xffffffc0", get(FC+4,4)==0xffffffc0))
# ---- 路径 A：零缓冲重喷（res_in: 0x78..0xa0 = in&ready, res_out: 0xa0..0xc8 = out&writable）----
base,ln = zip_sizes(); clr(base,ln)
ok.append(("A  uid=0",            get(FC+4,4)==0))
ok.append(("A  waiter->lock 被清", get(BITS+0x40)==0))

# ---- 路径 B：结构化 phase2（先恢复 p1 现场）----
M.clear(); p1()
put(BITS+0x08,(FC+4)-8)          # parent=bits+0xbc
put(BITS+0x10,0)                 # child=NULL
put(BITS+0x50,0); put(BITS+0x60,0); put(BITS+0x68,WAITER); put(BITS+0x70,0)
put(BITS+0x38,TASK); put(BITS+0x40,LK); put(BITS+0x48,110,4); put(BITS+0x18,0)
parent=get(BITS+0x08)&~3; put(parent+8,0)   # erase case1(NULL)
ok.append(("B  uid=0",            get(FC+4,4)==0))
ok.append(("B  waiter->lock 保持", get(BITS+0x40)==LK))
ok.append(("B  leftmost=waiter",  get(BITS+0x68)==WAITER))
ok.append(("B  owner=0",          get(BITS+0x70)==0))
for n,g in ok: print(("PASS " if g else "FAIL ")+n)
raise SystemExit(0 if all(g for _,g in ok) else 1)
