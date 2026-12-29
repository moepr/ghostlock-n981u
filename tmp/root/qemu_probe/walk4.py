import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS_OFF=0x348; COMM_OFF=0x5f0; STATE_OFF=0x18; STACK_OFF=0x20

def walk(tag=""):
    base = int(gdb.parse_and_eval("(unsigned long)&init_task"))
    head = base + TASKS_OFF
    cur = rd(head); n=0; found=0
    print("=== SCAN %s ===" % tag)
    while cur and cur != head and n < 500:
        t = cur - TASKS_OFF
        try:
            cb = inf.read_memory(t+COMM_OFF,16).tobytes().split(b'\0')[0].decode('latin1','ignore')
        except Exception: cb='?'
        st = rd(t+STATE_OFF); stk = rd(t+STACK_OFF)
        if stk:
            base_stk = stk & ~0x3fff
            # 扫 task_struct 前 0x1000，找落在自己栈里的指针
            hits=[]
            for off in range(0, 0x1000, 8):
                v = rd(t+off)
                if v and (v & ~0x3fff) == base_stk and (v & 0xfff) > 0x100:
                    hits.append((off, v))
            if hits and (st != 0 or cb == 'init'):
                found += 1
                print("  task=%#x comm=%-12s state=%d stack=%#x" % (t, cb, st & 0xff, stk))
                for off, v in hits[:6]:
                    print("      pbo? off=%#x val=%#x depth=%#x" % (off, v, v & 0x3fff))
        cur = rd(cur); n += 1
    print("=== END %d tasks, %d scanned-hit ===" % (n, found))
