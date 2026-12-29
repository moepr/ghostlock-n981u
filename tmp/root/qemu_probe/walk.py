import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS_OFF = 0x348
COMM_OFF  = 0x5f0
PBOS = [0x6e8, 0x8f8, 0x8d8]

def walk(tag=""):
    base = int(gdb.parse_and_eval("(unsigned long)&init_task"))
    head = base + TASKS_OFF
    cur = rd(head); n = 0
    print("=== WALK %s init_task=%#x ===" % (tag, base))
    while cur and cur != head and n < 500:
        t = cur - TASKS_OFF
        try:
            cb = inf.read_memory(t + COMM_OFF, 16).tobytes().split(b'\0')[0].decode('latin1','ignore')
        except Exception:
            cb = '?'
        vals = []
        for off in PBOS:
            v = rd(t + off)
            vals.append("%#x=%s" % (off, ("%#x" % v) if v else "0"))
        if n < 12 or any(rd(t + off) for off in PBOS):
            print("  task=%#x comm=%-16s %s" % (t, cb, " ".join(vals)))
        cur = rd(cur); n += 1
    print("=== END %d tasks ===" % n)
