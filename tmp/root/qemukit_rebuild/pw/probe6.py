import gdb
class Enq(gdb.Breakpoint):
    n=0
    def stop(self):
        Enq.n+=1
        if Enq.n<=10:
            gdb.write("ENQ%02d lock=%#x waiter=%#x\n"%(Enq.n,
                int(gdb.parse_and_eval("(unsigned long)$x0")),
                int(gdb.parse_and_eval("(unsigned long)$x1"))))
        return False
class St(gdb.Breakpoint):
    def stop(self):
        gdb.write("START_PROXY lock=%#x waiter=%#x task=%#x\n"%(
            int(gdb.parse_and_eval("(unsigned long)$x0")),
            int(gdb.parse_and_eval("(unsigned long)$x1")),
            int(gdb.parse_and_eval("(unsigned long)$x2"))))
        return False
Enq("rt_mutex_enqueue", internal=False); St("rt_mutex_start_proxy_lock", internal=False)
gdb.write("ready6\n")
