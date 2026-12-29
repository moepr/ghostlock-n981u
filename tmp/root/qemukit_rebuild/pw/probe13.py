import gdb
inf=gdb.selected_inferior()
POISON=0xdead0000000000aa
def rd(a):
    try: return int.from_bytes(inf.read_memory(a,8).tobytes(),"little")
    except Exception: return -1
def wr(a,v):
    try: inf.write_memory(a, v.to_bytes(8,"little")); return True
    except Exception: return False
class RMW(gdb.Breakpoint):
    wt=0
    def stop(self):
        try:
            wa=int(gdb.parse_and_eval("(unsigned long)$x1"))
            if not RMW.wt:
                RMW.wt=rd(wa+0x30)
                gdb.write("RMW waiter=%#x task=%#x\n"%(wa,RMW.wt))
        except Exception as e: gdb.write("RMW err %r\n"%(e,))
        return False
class TB(gdb.Breakpoint):
    n=0
    def stop(self):
        try:
            lk=int(gdb.parse_and_eval("(unsigned long)$x0"))
            if RMW.wt:
                pbo=rd(RMW.wt+0x6e8)
                if pbo and pbo not in (-1,0):
                    ok=wr(pbo+0x38, POISON)
                    TB.n+=1
                    if TB.n<=3: gdb.write("TB lock=%#x W.pbo=%#x wrote poison=%s\n"%(lk,pbo,ok))
        except Exception as e: gdb.write("TB err %r\n"%(e,))
        return False
class AC(gdb.Breakpoint):
    n=0
    def stop(self):
        AC.n+=1
        if AC.n<=4:
            try: gdb.write("ADJ#%d task=%#x rq=%#x lock=%#x\n"%(AC.n,int(gdb.parse_and_eval("(unsigned long)$x0")),int(gdb.parse_and_eval("(unsigned long)$x1")),int(gdb.parse_and_eval("(unsigned long)$x2"))))
            except Exception as e: gdb.write("ADJ err %r\n"%(e,))
        return False
RMW("remove_waiter", internal=False); TB("task_blocks_on_rt_mutex", internal=False); AC("rt_mutex_adjust_prio_chain", internal=False)
gdb.write("ready13\n")
