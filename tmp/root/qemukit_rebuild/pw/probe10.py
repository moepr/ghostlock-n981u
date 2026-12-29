import gdb
inf=gdb.selected_inferior()
def rd(a):
    try: return int.from_bytes(inf.read_memory(a,8).tobytes(),"little")
    except Exception: return -1
def rdu(a,n=4):
    try: return int.from_bytes(inf.read_memory(a,n).tobytes(),"little")
    except Exception: return -1
class RMW(gdb.Breakpoint):
    n=0
    def stop(self):
        try:
            RMW.n+=1
            if RMW.n<=10:
                lk=int(gdb.parse_and_eval("(unsigned long)$x0")); wa=int(gdb.parse_and_eval("(unsigned long)$x1"))
                gdb.write("RMW#%d lock=%#x waiter=%#x pc=%#x r=%#x l=%#x task=%#x\n"
                          %(RMW.n,lk,wa,rd(wa+0x18),rd(wa+0x20),rd(wa+0x28),rd(wa+0x30)))
        except Exception as e:
            gdb.write("RMW err %r\n"%(e,))
        return False
RMW("remove_waiter", internal=False)
gdb.write("ready10\n")
