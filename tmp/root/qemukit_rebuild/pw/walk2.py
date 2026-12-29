import gdb
inf=gdb.selected_inferior()
def O(f,t="struct task_struct"):
    return int(gdb.parse_and_eval("(unsigned long)&((%s*)0)->%s"%(t,f)))
TASKS=O("tasks"); STACK=O("stack"); PBO=O("pi_blocked_on"); COMM=O("comm"); PID=O("pid"); ST=O("state"); PIW=O("pi_waiters")
def rd(a):
    try: return int.from_bytes(inf.read_memory(a,8).tobytes(),"little")
    except Exception: return -1
def rdu(a,n=4):
    try: return int.from_bytes(inf.read_memory(a,n).tobytes(),"little")
    except Exception: return -1
init=int(gdb.parse_and_eval("&init_task")); head=init+TASKS; nxt=rd(head); cnt=0
while nxt not in (-1,head) and cnt<500:
    t=nxt-TASKS; pbo=rd(t+PBO); stk=rd(t+STACK); st=rd(t+ST)
    try: comm=inf.read_memory(t+COMM,16).tobytes().split(b"\0")[0].decode("latin1")
    except Exception: comm="?"
    if "pw" in comm or "PWB" in comm or pbo not in (0,-1):
        gdb.write("T pid=%d comm=%s state=%#x stack=%#x pbo=%#x DELTA=%#x\n"
                  % (rdu(t+PID),comm,st,stk,pbo,(pbo-stk) if pbo not in (0,-1) else 0))
    nxt=rd(nxt); cnt+=1
gdb.write("SCAN tasks=%d\n"%cnt)
