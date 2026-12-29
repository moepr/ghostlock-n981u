import gdb
inf=gdb.selected_inferior()
def O(f,t="struct task_struct"):
    return int(gdb.parse_and_eval("(unsigned long)&((%s*)0)->%s"%(t,f)))
TASKS=O("tasks"); STACK=O("stack"); PBO=O("pi_blocked_on"); COMM=O("comm"); PID=O("pid"); PIW=O("pi_waiters")
def rd(a):
    try: return int.from_bytes(inf.read_memory(a,8).tobytes(),"little")
    except Exception: return -1
def rdu(a,n=4):
    try: return int.from_bytes(inf.read_memory(a,n).tobytes(),"little")
    except Exception: return -1
gdb.write("OFFS tasks=0x%x stack=0x%x pbo=0x%x pi_waiters=0x%x\n"%(TASKS,STACK,PBO,PIW))
init=int(gdb.parse_and_eval("&init_task")); head=init+TASKS; nxt=rd(head); cnt=0; blk=0
while nxt not in (-1,head) and cnt<500:
    t=nxt-TASKS; pbo=rd(t+PBO); stk=rd(t+STACK)
    try: comm=inf.read_memory(t+COMM,16).tobytes().split(b"\0")[0].decode("latin1")
    except Exception: comm="?"
    if pbo and pbo!=-1:
        blk+=1
        gdb.write("BLK pid=%d comm=%s task=%#x stack=%#x pbo=%#x DELTA=%#x pw_node=%#x pw_left=%#x\n"
                  % (rdu(t+PID),comm,t,stk,pbo,pbo-stk,rd(t+PIW),rd(t+PIW+8)))
        if 0<pbo<0xffffffff:
            gdb.write("   waiter: pc=%#x right=%#x left=%#x task=%#x lock=%#x prio=%#x owner=%#x lk_rbnode=%#x lk_left=%#x\n"
                      % (rd(pbo),rd(pbo+8),rd(pbo+0x10),rd(pbo+0x30),rd(pbo+0x38),rdu(pbo+0x40),
                         rd(rd(pbo+0x38)+0x18),rd(rd(pbo+0x38)+0x8),rd(rd(pbo+0x38)+0x10)))
    nxt=rd(nxt); cnt+=1
gdb.write("SUMMARY tasks=%d blocked=%d\n"%(cnt,blk))
