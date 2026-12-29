set pagination off
set confirm off
set height 0
file /root/glqemu/vmlinux.fidelity
target remote :1234
printf "=== probes installed ===\n"
break 'futex_wait_requeue_pi.constprop.0'
commands
silent
printf "FWRP sp=%p rt_waiter=%p\n", $sp, &rt_waiter
continue
end
break task_blocks_on_rt_mutex
commands
silent
printf "TBRM lock=%p waiter=%p task=%p sp=%p\n", $x0, $x1, $x2, $sp
continue
end
break do_ip_setsockopt
commands
silent
printf "DIPS sp=%p\n", $sp
continue
end
break __arch_copy_from_user if $x2 == 264
commands
silent
printf "COPY264 dst=%p src=%p sp=%p\n", $x0, $x1, $sp
continue
end
printf "=== continue ===\n"
continue
