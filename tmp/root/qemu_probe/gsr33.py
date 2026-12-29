import gdb
class B(gdb.Breakpoint):
    n = 0
    def stop(self):
        try:
            x0 = int(gdb.parse_and_eval("(unsigned long)$x0"))
            x1 = int(gdb.parse_and_eval("(unsigned long)$x1"))
            x2 = int(gdb.parse_and_eval("(unsigned long)$x2"))
            sp = int(gdb.parse_and_eval("(unsigned long)$sp"))
            if x2 >= 0x100 and B.n < 5:
                B.n += 1
                gdb.write("CPY#%d to=%#x from=%#x len=%#x sp=%#x (to&0x3fff)=%#x\n" %
                          (B.n, x0, x1, x2, sp, (x0 & 0x3fff) if x0 > 0xffff000000000000 else 0))
        except Exception as e:
            gdb.write("err %r\n" % (e,))
        return False
B("__arch_copy_from_user", type=gdb.BP_HARDWARE_BREAKPOINT, internal=False)
gdb.write("ready-gsr33\n")
