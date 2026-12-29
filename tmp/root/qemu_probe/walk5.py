import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS_OFF=0x348; COMM_OFF=0x5f0; STACK_OFF=0x20

def walk(tag=""):
    base = int(gdb.parse_and_eval("(unsigned long)&init_task"))
    head = base + TASKS_OFF
    tasks = []
    cur = rd(head); n = 0
    while cur and cur != head and n < 500:
        t = cur - TASKS_OFF
        stk = rd(t + STACK_OFF)
        try:
            cb = inf.read_memory(t+COMM_OFF,16).tobytes().split(b'\0')[0].decode('latin1','ignore')
        except Exception: cb='?'
        tasks.append((t, cb, stk)); cur = rd(cur); n += 1
    print("=== STATS %s: %d tasks ===" % (tag, len(tasks)))
    # 对每个偏移，统计"值落在该任务自己栈内"的任务数
    for off in range(0, 0x1000, 8):
        hits = []
        for (t, cb, stk) in tasks:
            if not stk: continue
            v = rd(t + off)
            if v and (v & ~0x3fff) == (stk & ~0x3fff) and (v & 0xfff) < 0x3f00:
                hits.append((t, cb, v))
        if 1 <= len(hits) <= 2 and off not in (0x9a8, 0x9b0, 0x9b8):
            for (t, cb, v) in hits:
                print("  off=%#06x task=%#x comm=%-12s val=%#x depth(val&0x3fff)=%#x" % (off, t, cb, v, v & 0x3fff))
    print("=== END ===")
