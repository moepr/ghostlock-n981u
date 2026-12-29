import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS_OFF=0x348; COMM_OFF=0x5f0; PID_OFF=0x448; TGID_OFF=0x44c
def walk(tag=""):
    base = int(gdb.parse_and_eval("(unsigned long)&init_task"))
    head = base + TASKS_OFF; cur = rd(head); n=0; out=[]
    while cur and cur != head and n < 500:
        t = cur - TASKS_OFF
        pid = rd(t+PID_OFF,4); tgid = rd(t+TGID_OFF,4)
        try: cb = inf.read_memory(t+COMM_OFF,16).tobytes().split(b'\0')[0].decode('latin1','ignore')
        except Exception: cb='?'
        out.append("%d/%s(tgid=%s)" % (pid, cb, tgid))
        cur = rd(cur); n += 1
    print("=== PIDLIST %s (%d) ===" % (tag, n))
    print("  " + "  ".join(out))
walk("all")
