import gdb
inf=gdb.selected_inferior()
TEXT=0xdead0000000000bb     # 未映射靶（rb_erase 左子）
ZERO=0xffff00000928b000     # empty_zero_page（可写、恒零、owner=0）
def rd(a):
    try: return int.from_bytes(inf.read_memory(a,8).tobytes(),"little")
    except Exception: return -1
def wr(a,v):
    try: inf.write_memory(a, v.to_bytes(8,"little")); return True
    except Exception: return False
class RMW(gdb.Breakpoint):
    wa=0; wt=0
    def stop(self):
        try:
            w=int(gdb.parse_and_eval("(unsigned long)$x1"))
            if not RMW.wa:
                RMW.wa=w; RMW.wt=rd(w+0x30)
                gdb.write("RMW waiter=%#x task=%#x\n"%(w,RMW.wt))
        except Exception as e: gdb.write("RMW err %r\n"%(e,))
        return False
class TB(gdb.Breakpoint):
    done=False
    def stop(self):
        try:
            if RMW.wa and not TB.done:
                TB.done=True
                w=RMW.wa
                r=[]
                r.append(wr(w+0x00,0))        # tree.pc=0  ⇒ RB_EMPTY_NODE false
                r.append(wr(w+0x08,0))        # tree.right=0
                r.append(wr(w+0x10,TEXT))     # tree.left=未映射靶 ⇒ rb_erase 会写它
                r.append(wr(w+0x38,ZERO))     # lock=empty_zero_page（trylock 成功、owner=0）
                r.append(wr(w+0x40,0))        # prio=0（≠W 的 120，waiter_equal 不成立）
                gdb.write("TB injected fake node at %#x: %s\n"%(w,r))
        except Exception as e: gdb.write("TB err %r\n"%(e,))
        return False
RMW("remove_waiter", internal=False); TB("task_blocks_on_rt_mutex", internal=False)
gdb.write("ready14\n")
