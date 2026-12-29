import gdb
inf=gdb.selected_inferior()
def O(f,t="struct task_struct"):
    return int(gdb.parse_and_eval("(unsigned long)&((%s*)0)->%s"%(t,f)))
TASKS=O("tasks"); STACK=O("stack"); COMM=O("comm"); PID=O("pid"); PIW=O("pi_waiters"); TG=O("thread_group"); PBO=O("pi_blocked_on")
def rd(a):
    try: return int.from_bytes(inf.read_memory(a,8).tobytes(),"little")
    except Exception: return -1
def rdu(a,n=4):
    try: return int.from_bytes(inf.read_memory(a,n).tobytes(),"little")
    except Exception: return -1
def nm(t):
    try: return inf.read_memory(t+COMM,16).tobytes().split(b"\0")[0].decode("latin1")
    except Exception: return "?"
def task_by_sp(sp):
    init=int(gdb.parse_and_eval("&init_task")); head=init+TASKS; nxt=rd(head); n=0
    while nxt not in (-1,head) and n<800:
        t=nxt-TASKS; cand=[t]; s=rd(t+TG)
        while s not in (-1,t+TG): cand.append(s-TG); s=rd(s)
        for c in cand:
            stk=rd(c+STACK)
            if stk>0 and stk<=sp<stk+0x8000: return c
        nxt=rd(nxt); n+=1
    return 0
class RMW(gdb.Breakpoint):
    n=0
    def stop(self):
        try:
            RMW.n+=1
            if RMW.n>2: return False
            lk=int(gdb.parse_and_eval("(unsigned long)$x0")); wa=int(gdb.parse_and_eval("(unsigned long)$x1"))
            sp=int(gdb.parse_and_eval("(unsigned long)$sp")); cur=task_by_sp(sp)
            own=rd(lk+0x20) & ~0x7
            gdb.write("RMW#%d lock=%#x owner=%#x(%s) waiter=%#x current=%#x(%s)\n"
                      %(RMW.n,lk,own,nm(own) if own else "?",wa,cur,nm(cur) if cur else "?"))
            gdb.write("  lock.waiters node=%#x leftmost=%#x | waiter.pi_tree=%#x (== leftmost? %s)\n"
                      %(rd(lk+8),rd(lk+0x10),wa+0x18,(rd(lk+0x10)==wa+0x18)))
            if own: gdb.write("  owner.pi_waiters node=%#x leftmost=%#x | ==waiter.pi_tree? %s\n"
                      %(rd(own+PIW),rd(own+PIW+8),(rd(own+PIW)==wa+0x18 or rd(own+PIW+8)==wa+0x18)))
            wt=rd(wa+0x30)
            if 0<wt<0xffffffffffffffff:
                gdb.write("  waiter.task=%#x(%s) pbo=%#x pi_waiters node=%#x leftmost=%#x\n"
                          %(wt,nm(wt),rd(wt+PBO),rd(wt+PIW),rd(wt+PIW+8)))
        except Exception as e:
            gdb.write("RMW err %r\n"%(e,))
        return False
RMW("remove_waiter", internal=False)
gdb.write("ready11\n")
