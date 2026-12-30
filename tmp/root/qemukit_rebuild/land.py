import gdb, struct
inf = gdb.selected_inferior()

def sym(n):
    return int(gdb.parse_and_eval("(unsigned long)&%s" % n))

IMS = sym("do_ip_setsockopt")   # ★264B 的 copy_from_user 在这里
CFU = sym("_copy_from_user")
gdb.write("land: ip_mc_source=%#x _copy_from_user=%#x\n" % (IMS, CFU))

def rd(a):
    try:
        return struct.unpack("<Q", inf.read_memory(a, 8).tobytes())[0]
    except Exception:
        return 0

def cur_stack():
    cur = int(gdb.parse_and_eval("(unsigned long)$sp_el0"))
    return cur, rd(cur + 0x20)

class Ims(gdb.Breakpoint):
    def stop(self):
        cur, stk = cur_stack()
        gdb.write("IP_MC_SOURCE task=%#x stack=%#x sp=%#x\n"
                  % (cur, stk, int(gdb.parse_and_eval("(unsigned long)$sp"))))
        # 单步到 _copy_from_user，抓 dst（x0）
        for i in range(4000):
            try:
                gdb.execute("si", to_string=True)
            except Exception:
                break
            pc = int(gdb.parse_and_eval("(unsigned long)$pc"))
            if pc == CFU:
                dst = int(gdb.parse_and_eval("(unsigned long)$x0"))
                sz = int(gdb.parse_and_eval("(unsigned long)$x2"))
                gdb.write("STAMPCOPY dst=%#x size=%#x off_in_stack=%#x\n"
                          % (dst, sz, (dst - stk) if stk else 0))
                break
            if i == 3999:
                gdb.write("STAMPCOPY not reached (pc=%#x)\n" % pc)
        return False

class Erase(gdb.Breakpoint):
    def stop(self):
        n = int(gdb.parse_and_eval("(unsigned long)$x0"))
        r = int(gdb.parse_and_eval("(unsigned long)$x1"))
        cur, stk = cur_stack()
        gdb.write("ERASE node=%#x root=%#x task=%#x stack=%#x node_off=%#x\n"
                  % (n, r, cur, stk, (n - stk) if stk else 0))
        try:
            f = inf.read_memory(n, 0x50).tobytes()
            pc, rgt, lft = struct.unpack("<QQQ", f[0:24])
            tk, lk, pr = struct.unpack("<QQQ", f[0x30:0x48])
            gdb.write("    fields pc=%#x right=%#x left=%#x task=%#x lock=%#x prio=%#x\n"
                      % (pc, rgt, lft, tk, lk, pr & 0xffffffff))
        except Exception as e:
            gdb.write("    rd err %r\n" % (e,))
        return False

Ims("do_ip_setsockopt", internal=False)
Erase("rb_erase_cached", internal=False)
gdb.write("land: bps set\n")
