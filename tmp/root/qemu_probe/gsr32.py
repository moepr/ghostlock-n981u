import gdb
class B(gdb.Breakpoint):
    n = 0
    def stop(self):
        try:
            x0 = int(gdb.parse_and_eval("(unsigned long)$x0"))
            x2 = int(gdb.parse_and_eval("(unsigned long)$x2"))
            sp = int(gdb.parse_and_eval("(unsigned long)$sp"))
            if 0x80 <= x2 <= 0x400 and B.n < 12:
                B.n += 1
                gdb.write("CPY#%d dest=%#x len=%#x sp=%#x dstdepth=%#x\n" %
                          (B.n, x0, x2, sp, (x0 & 0x3fff)))
        except Exception as e:
            gdb.write("err %r\n" % (e,))
        return False
B("__arch_copy_from_user", type=gdb.BP_HARDWARE_BREAKPOINT, internal=False)
gdb.write("ready-gsr32b\n")
