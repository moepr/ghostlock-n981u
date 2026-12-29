set pagination off
set confirm off
set height 0
file /root/glqemu/vmlinux.fidelity
target remote :1234
printf "=== PC now ===\n"
printf "pc=%p\n", $pc
printf "=== futex_wait_requeue_pi bytes ===\n"
x/6i futex_wait_requeue_pi.constprop.0
printf "=== set bp on a surely-hit syscall ===\n"
break __arm64_sys_getpid
printf "=== set bp on futex_wait ===\n"
break futex_wait_requeue_pi.constprop.0
printf "=== continue 20s ===\n"
continue
