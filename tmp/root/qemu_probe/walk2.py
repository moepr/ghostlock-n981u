import gdb
inf = gdb.selected_inferior()
def rd(a, n=8):
    try: return int.from_bytes(inf.read_memory(a, n).tobytes(), "little")
    except Exception: return None
TASKS=0x540; PBO=0x8f8; COMM=0x800
class W(gdb.Breakpoint):
    n = 0
    def stop(self):
        W.n += 1
        try:
            init = int(gdb.parse_and_eval("(unsigned long)&init_task"))
            head = init + TASKS
            cur = rd(head)
            gdb.write("=== WALK#%d init_task=%#x x0(task)=%#x ===\n" % (W.n, init, int(gdb.parse_and_eval("(unsigned long)$x0"))))
            cnt = 0; hits = 0
            while cur and cur != head and cnt < 400:
                t = cur - TASKS
                pbo = rd(t + PBO)
                try:
                    cb = inf.read_memory(t + COMM, 16).tobytes().split(b'\0')[0].decode('latin1','ignore')
                except Exception:
                    cb = '?'
                if pbo:
                    hits += 1
                    gdb.write("  task=%#x comm=%-16s pbo=%#x depth=%#x\n" % (t, cb, pbo, pbo & 0x3fff))
                cur = rd(cur); cnt += 1
            gdb.write("=== END %d tasks, %d with pbo ===\n" % (cnt, hits))
        except Exception as e:
            gdb.write("walk err %r\n" % (e,))
        return False
W("rt_mutex_adjust_prio_chain", internal=False)
gdb.write("ready-walk2\n")
