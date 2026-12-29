import gdb, struct
inf = gdb.selected_inferior()
def rd(a,n=8):
    try: return int.from_bytes(inf.read_memory(a,n).tobytes(),'little')
    except Exception: return None
def wr(a,v,n=8):
    inf.write_memory(a, (v & ((1<<(8*n))-1)).to_bytes(n,'little'))
PBO=0x6e8; STACK=0x20; PID=0x448; COMM=0x5f0
STATE={'done':False}
class ChainBP(gdb.Breakpoint):
    def stop(self):
        t=int(gdb.parse_and_eval("(unsigned long)$x0"))
        pbo=rd(t+PBO) or 0; stk=rd(t+STACK) or 0
        gdb.write("CHAIN task=%#x pbo=%#x stack=%#x\n"%(t,pbo,stk))
        if pbo and stk and not STATE['done']:
            waiter=pbo; fake_lock=stk+0x3e00; target=stk+0x3f00
            # waiter 字段（case1：parent=target-8 且 RED，rb_right=0，rb_left=0）
            wr(waiter+0x00, target-8)
            wr(waiter+0x08, 0); wr(waiter+0x10, 0)
            wr(waiter+0x18, 0); wr(waiter+0x20, 0); wr(waiter+0x28, 0)
            wr(waiter+0x30, t)            # ->task
            wr(waiter+0x38, fake_lock)    # ->lock = 假锁（栈内）
            wr(waiter+0x40, 110, 4)       # prio
            # 假锁：全零 + leftmost=waiter
            for off in (0x00,0x08,0x10,0x20):
                wr(fake_lock+off, 0)
            wr(fake_lock+0x18, waiter)
            STATE['done']=True
            gdb.write("INJECT waiter=%#x lock=%#x target=%#x (tid=%d)\n"%(waiter,fake_lock,target,rd(t+PID,4)))
        return False
class EraseBP(gdb.Breakpoint):
    def stop(self):
        gdb.write("ERASE_REACHED node=%#x root=%#x\n"%(int(gdb.parse_and_eval("(unsigned long)$x0")),
                                                     int(gdb.parse_and_eval("(unsigned long)$x1"))))
        return False
ChainBP("rt_mutex_adjust_prio_chain", type=gdb.BP_HARDWARE_BREAKPOINT, internal=False)
EraseBP("rb_erase_cached", type=gdb.BP_HARDWARE_BREAKPOINT, internal=False)
gdb.write("ready-inject\n")
