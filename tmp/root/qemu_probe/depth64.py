import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
PBO=0x6e8; STACK=0x20; PID=0x448; COMM=0x5f0
class BP(gdb.Breakpoint):
    hit = 0
    def stop(self):
        BP.hit += 1
        t = int(gdb.parse_and_eval("(unsigned long)$x0"))
        pbo = rd(t + PBO) or 0
        stk = rd(t + STACK) or 0
        try: cb = inf.read_memory(t+COMM,16).tobytes().split(b'\0')[0].decode('latin1','ignore')
        except Exception: cb='?'
        gdb.write("DEPTH64#%d task=%#x pid=%s comm=%s pbo=%#x stack=%#x depth=%#x\n"
                  % (BP.hit, t, rd(t+PID,4), cb, pbo, stk, (pbo - stk) if (pbo and stk) else 0))
        return False
BP("rt_mutex_adjust_prio_chain", type=gdb.BP_HARDWARE_BREAKPOINT, internal=False)
gdb.write("ready-depth64\n")
