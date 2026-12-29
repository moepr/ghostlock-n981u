import gdb
inf=gdb.selected_inferior()
def rd(a):
    try: return int.from_bytes(inf.read_memory(a,8).tobytes(),"little")
    except Exception: return -1
class TB(gdb.Breakpoint):
    n=0
    def stop(self):
        TB.n+=1
        lk=int(gdb.parse_and_eval("(unsigned long)$x0")); wa=int(gdb.parse_and_eval("(unsigned long)$x1"))
        tk=int(gdb.parse_and_eval("(unsigned long)$x2")); ch=int(gdb.parse_and_eval("(unsigned long)$x3"))
        if TB.n<=12:
            gdb.write("TBLK%02d lock=%#x waiter=%#x task=%#x chwalk=%d w.lock=%#x w.prio=%#x\n"
                      %(TB.n,lk,wa,tk,ch,rd(wa+0x38),rd(wa+0x40)))
        return False
class FL(gdb.Breakpoint):
    n=0
    def stop(self):
        FL.n+=1
        if FL.n<=8: gdb.write("FLOCK_PI#%d uaddr=%#x\n"%(FL.n,int(gdb.parse_and_eval("(unsigned long)$x0"))))
        return False
TB("task_blocks_on_rt_mutex", internal=False); FL("futex_lock_pi", internal=False)
gdb.write("ready7\n")
