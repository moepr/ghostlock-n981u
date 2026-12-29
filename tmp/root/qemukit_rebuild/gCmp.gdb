set pagination off
set confirm off
set $s = 0
set $c = 0
target remote :1234
break *0xffff0000089d3370
commands
silent
set $s = $s + 1
if $s <= 12
printf "S%d cur=%p\n", $s, $sp_el0
end
continue
end
break *0xffff0000081225a0
commands
silent
set $c = $c + 1
if $c <= 8
printf "C%d task=%p chwalk=%d\n", $c, $x0, $x1
end
continue
end
continue
