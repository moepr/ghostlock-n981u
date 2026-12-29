import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS=0x348; PBO=0x6e8; COMM=0x5f0; STACK=0x20; PID=0x448
def walk(tag=""):
    base = int(gdb.parse_and_eval("(unsigned long)&init_task"))
    head = base + TASKS; cur = rd(head); n=0; hits=0
    print("=== PBO32 %s ===" % tag)
    while cur and cur != head and n < 400:
        t = cur - TASKS
        pbo = rd(t+PBO)
        if pbo:
            hits += 1
            try: cb = inf.read_memory(t+COMM,16).tobytes().split(b'\0')[0].decode('latin1','ignore')
            except Exception: cb='?'
            stk = rd(t+STACK) or 0
            print("  task=%#x pid=%s comm=%-10s pbo=%#x stack=%#x depth=%#x" % (t, rd(t+PID,4), cb, pbo, stk, (pbo & 0x3fff) if stk else 0))
        cur = rd(cur); n += 1
    print("=== END %d tasks, %d with pbo ===" % (n, hits))
