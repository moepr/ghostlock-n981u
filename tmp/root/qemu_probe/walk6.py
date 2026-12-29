import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS_OFF=0x348; COMM_OFF=0x5f0; STACK_OFF=0x20; STATE_OFF=0x18
def walk(tag=""):
    base = int(gdb.parse_and_eval("(unsigned long)&init_task"))
    head = base + TASKS_OFF
    cur = rd(head); n=0
    print("=== INIT-TASKS %s ===" % tag)
    while cur and cur != head and n < 500:
        t = cur - TASKS_OFF
        try: cb = inf.read_memory(t+COMM_OFF,16).tobytes().split(b'\0')[0].decode('latin1','ignore')
        except Exception: cb='?'
        if cb.startswith('init'):
            st = rd(t+STATE_OFF); stk = rd(t+STACK_OFF)
            print("  task=%#x comm=%s state=%d stack=%#x" % (t, cb, st & 0xff, stk or 0))
            for off in range(0x6c0, 0x9d8, 8):
                v = rd(t+off)
                if v and stk and (v & ~0x3fff) == (stk & ~0x3fff):
                    print("      off=%#06x val=%#x depth=%#x  <== 栈内指针" % (off, v, v & 0x3fff))
        cur = rd(cur); n += 1
    print("=== END %d ===" % n)
