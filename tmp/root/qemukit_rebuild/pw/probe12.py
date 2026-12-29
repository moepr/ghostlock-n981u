import gdb
inf=gdb.selected_inferior()
POISON=0xdead0000000000aa
def wr(a,v):
    try: inf.write_memory(a, v.to_bytes(8,"little")); return True
    except Exception as e: return False
class RMW(gdb.Breakpoint):
    done=False
    def stop(self):
        try:
            wa=int(gdb.parse_and_eval("(unsigned long)$x1"))
            if not RMW.done:
                RMW.done=True
                ok=wr(wa+0x38, POISON)          # waiter->lock = 毒
                gdb.write("RMW waiter=%#x wrote lock=poison ok=%s\n"%(wa,ok))
        except Exception as e:
            gdb.write("RMW err %r\n"%(e,))
        return False
class AC(gdb.Breakpoint):
    n=0
    def stop(self):
        AC.n+=1
        if AC.n<=3:
            try:
                t=int(gdb.parse_and_eval("(unsigned long)$x0"))
                wa=int(gdb.parse_and_eval("(unsigned long)$x1"))
                gdb.write("ADJ#%d task=%#x rq=%#x waiter=%#x\n"%(AC.n,t,wa,int(gdb.parse_and_eval("(unsigned long)$x2"))))
            except Exception as e: gdb.write("ADJ err %r\n"%(e,))
        return False
RMW("remove_waiter", internal=False); AC("rt_mutex_adjust_prio_chain", internal=False)
gdb.write("ready12\n")
