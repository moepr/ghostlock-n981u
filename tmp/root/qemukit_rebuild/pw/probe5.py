import gdb
inf=gdb.selected_inferior()
def rd(a):
    try: return int.from_bytes(inf.read_memory(a,8).tobytes(),"little")
    except Exception: return -1
def rdu(a,n=4):
    try: return int.from_bytes(inf.read_memory(a,n).tobytes(),"little")
    except Exception: return -1
def wdump(tag,w):
    if not (0<w<0xffffffff): gdb.write("%s waiter=%#x (bad)\n"%(tag,w)); return
    gdb.write("%s waiter=%#x pc=%#x r=%#x l=%#x task=%#x lock=%#x prio=%#x\n"
              %(tag,w,rd(w),rd(w+8),rd(w+0x10),rd(w+0x30),rd(w+0x38),rdu(w+0x40)))
class RW(gdb.Breakpoint):
    def stop(self):
        lk=int(gdb.parse_and_eval("(unsigned long)$x0")); wa=int(gdb.parse_and_eval("(unsigned long)$x1"))
        gdb.write("REMOVE_WAITER lock=%#x owner=%#x lknode=%#x lklm=%#x\n"%(lk,rd(lk+0x20),rd(lk+8),rd(lk+0x10)))
        wdump("  ",wa)
        return False
class SP(gdb.Breakpoint):
    def stop(self):
        gdb.write("START_PROXY lock=%#x task=%#x\n"%(int(gdb.parse_and_eval("(unsigned long)$x0")),int(gdb.parse_and_eval("(unsigned long)$x2"))))
        wdump("  ",int(gdb.parse_and_eval("(unsigned long)$x1")))
        return False
class CP(gdb.Breakpoint):
    def stop(self):
        gdb.write("CLEANUP_PROXY lock=%#x\n"%(int(gdb.parse_and_eval("(unsigned long)$x0")),))
        wdump("  ",int(gdb.parse_and_eval("(unsigned long)$x1")))
        return False
class AC(gdb.Breakpoint):
    n=0
    def stop(self):
        AC.n+=1
        if AC.n<=4: gdb.write("ADJ_CHAIN#%d task=%#x rq=%#x lock=%#x\n"%(AC.n,int(gdb.parse_and_eval("(unsigned long)$x0")),int(gdb.parse_and_eval("(unsigned long)$x1")),int(gdb.parse_and_eval("(unsigned long)$x2"))))
        return False
RW("remove_waiter", internal=False); SP("rt_mutex_start_proxy_lock", internal=False)
CP("rt_mutex_cleanup_proxy_lock", internal=False); AC("rt_mutex_adjust_prio_chain", internal=False)
gdb.write("ready5\n")
