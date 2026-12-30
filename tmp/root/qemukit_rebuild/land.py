import gdb, struct
inf = gdb.selected_inferior()

def sym(n):
    try:
        return int(gdb.parse_and_eval("(unsigned long)&%s" % n))
    except Exception:
        return 0

CFU = sym("__arch_copy_from_user")     # copy_from_user 的真实实现
RMAPI = sym("rt_mutex_adjust_pi")      # rt_mutex_adjust_prio_chain 被内联进它
gdb.write("land: __arch_copy_from_user=%#x rt_mutex_adjust_pi=%#x\n" % (CFU, RMAPI))

def rd(a):
    try:
        return struct.unpack("<Q", inf.read_memory(a, 8).tobytes())[0]
    except Exception:
        return 0

def cur_stack():
    cur = int(gdb.parse_and_eval("(unsigned long)$sp_el0"))
    return cur, rd(cur + 0x20)

class Copy(gdb.Breakpoint):
    """只关心 264B 的 group_source_req 拷贝（盖章）"""
    def stop(self):
        try:
            sz = int(gdb.parse_and_eval("(unsigned long)$x2"))
        except Exception:
            return False
        if sz != 264:
            return False
        dst = int(gdb.parse_and_eval("(unsigned long)$x0"))
        cur, stk = cur_stack()
        gdb.write("STAMPCOPY dst=%#x size=%#x task=%#x stack=%#x off=%#x\n"
                  % (dst, sz, cur, stk, (dst - stk) if stk else 0))
        return False

class AdjPi(gdb.Breakpoint):
    def stop(self):
        t = int(gdb.parse_and_eval("(unsigned long)$x0"))
        wa = rd(t + 0x8f8)          # task->pi_blocked_on（A600: 0x8F8）
        cur, stk = cur_stack()
        gdb.write("ADJPI task=%#x pi_blocked_on=%#x curtask=%#x curstack=%#x waiter_sb=%#x\n"
                  % (t, wa, cur, stk, (wa - 0x3c38) if wa else 0))
        return False

class Erase(gdb.Breakpoint):
    def stop(self):
        n = int(gdb.parse_and_eval("(unsigned long)$x0"))
        r = int(gdb.parse_and_eval("(unsigned long)$x1"))
        gdb.write("ERASE node=%#x root=%#x\n" % (n, r))
        try:
            f = inf.read_memory(n, 0x50).tobytes()
            pc, rgt, lft = struct.unpack("<QQQ", f[0:24])
            tk, lk, pr = struct.unpack("<QQQ", f[0x30:0x48])
            gdb.write("    fields pc=%#x right=%#x left=%#x task=%#x lock=%#x prio=%#x\n"
                      % (pc, rgt, lft, tk, lk, pr & 0xffffffff))
        except Exception as e:
            gdb.write("    rd err %r\n" % (e,))
        return False

if CFU:
    Copy("__arch_copy_from_user", internal=False)
if RMAPI:
    AdjPi("rt_mutex_adjust_pi", internal=False)
Erase("rb_erase_cached", internal=False)
gdb.write("land: bps set (copy=%d adjpi=%d)\n" % (1 if CFU else 0, 1 if RMAPI else 0))
