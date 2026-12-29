import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS_OFF=0x348; COMM_OFF=0x5f0; STACK_OFF=0x20; STATE_OFF=0x18; PID_OFF=0x640
def walk(tag=""):
    base = int(gdb.parse_and_eval("(unsigned long)&init_task"))
    head = base + TASKS_OFF; cur = rd(head); n=0
    print("=== ALLTASKS %s ===" % tag)
    while cur and cur != head and n < 500:
        t = cur - TASKS_OFF
        try: cb = inf.read_memory(t+COMM_OFF,16).tobytes().split(b'\0')[0].decode('latin1','ignore')
        except Exception: cb='?'
        st = rd(t+STATE_OFF); pid = rd(t+PID_OFF, 4); stk = rd(t+STACK_OFF)
        extra=""
        if stk:
            for off in range(0x600, 0xa00, 8):
                v=rd(t+off)
                if v and (v & ~0x3fff)==(stk & ~0x3fff) and 0x200 < (v & 0xfff) < 0x3f00 and off not in (0x9a8,0x9b0,0x9b8):
                    extra += " [off=%#x d=%#x]" % (off, v & 0x3fff)
        print("  %2d t=%#x pid=%-5s comm=%-14s st=%d%s" % (n, t, pid, cb, st & 0xff, extra))
        cur = rd(cur); n += 1
    print("=== END %d ===" % n)
