import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS_OFF=0x348; COMM_OFF=0x5f0; STACK_OFF=0x20; STATE_OFF=0x18; PID_OFF=0x448; TGID_OFF=0x44c
def walk(tag=""):
    base = int(gdb.parse_and_eval("(unsigned long)&init_task"))
    head = base + TASKS_OFF; cur = rd(head); n=0
    print("=== FIND-THREADS %s ===" % tag)
    while cur and cur != head and n < 500:
        t = cur - TASKS_OFF
        pid = rd(t+PID_OFF,4) or 0; tgid = rd(t+TGID_OFF,4) or 0
        if pid != tgid and tgid != 0:      # 线程（非组长）
            stk = rd(t+STACK_OFF) or 0
            try: cb = inf.read_memory(t+COMM_OFF,16).tobytes().split(b'\0')[0].decode('latin1','ignore')
            except Exception: cb='?'
            print("  THREAD pid=%d tgid=%d comm=%s task=%#x state=%d stack=%#x" %
                  (pid, tgid, cb, t, (rd(t+STATE_OFF) or 0)&0xff, stk))
            if stk:
                sb = stk & ~0x3fff
                for off in range(0x300, 0xa00, 8):
                    v = rd(t+off)
                    if v and (v & ~0x3fff) == sb and 0x100 < (v & 0xfff) < 0x3f80:
                        mark = ""
                        if off not in (0x9a8,0x9b0,0x9b8): mark = " <== 可能是 pi_blocked_on"
                        print("      off=%#06x val=%#x depth=%#x%s" % (off, v, v & 0x3fff, mark))
        cur = rd(cur); n += 1
    print("=== END %d ===" % n)
