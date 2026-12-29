#!/bin/bash
pkill -9 -f qemu-system-aarch64 2>/dev/null; sleep 1
cd /root/glqemu || exit 1
setsid nohup qemu-system-aarch64 -machine virt -cpu cortex-a72 -smp 8 -m 2048 \
 -nographic -s -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
 -kernel Image.fidelity -initrd initrd_pw7.cpio.gz -append "console=ttyAMA0 nokaslr" > t93.log 2>&1 < /dev/null &
sleep 12
timeout 75 gdb-multiarch -batch -ex "set confirm off" -ex "set pagination off" \
  -ex "file /root/glqemu/vmlinux.fidelity" -ex "target remote :1234" \
  -ex "break task_blocks_on_rt_mutex" -ex "commands" -ex "silent" \
  -ex 'printf "TBLK lock=%p waiter=%p task=%p chwalk=%d\n", $x0,$x1,$x2,$x3' -ex "continue" -ex "end" \
  -ex "break remove_waiter" -ex "commands" -ex "silent" \
  -ex 'printf "RMW lock=%p waiter=%p\n", $x0,$x1' -ex "continue" -ex "end" \
  -ex "continue" > ch13.out 2>&1
echo "=== ch13 ==="; grep -a "TBLK\|RMW" ch13.out | head -14
echo "=== t93 ==="; grep -a "pw7\|pw6" t93.log | sort -u | head -8
pkill -9 -f qemu-system-aarch64 2>/dev/null
