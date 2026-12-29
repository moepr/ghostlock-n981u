set pagination off
set confirm off
set height 0
file /root/glqemu/vmlinux.fidelity
target remote :1234
printf "=== bp at add x21, sp, #0x70 (264B dst) ===\n"
break *0xffff000008a3f444
commands
silent
set $off = ((unsigned long)$sp) & 0x3fff
set $depth = 0x3f90UL - $off
printf "HIT SP=%p OFF=0x%lx  DST_DEPTH=0x%lx  (dst=sp+0x70)\n", $sp, $off, $depth
continue
end
printf "=== ready ===\n"
continue
