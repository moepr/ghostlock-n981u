set pagination off
set confirm off
set $c = 0
target remote :1234
break *0xffff0000081225a0
commands
silent
set $c = $c + 1
if $c <= 10
printf "C%d task=%p pid=%d state=%d chwalk=%d\n", $c, $x0, *(int*)($x0+0x448), *(long*)($x0+0x18), $x1
end
continue
end
continue
