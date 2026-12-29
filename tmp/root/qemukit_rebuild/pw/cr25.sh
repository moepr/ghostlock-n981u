#!/bin/bash
pkill -9 -f qemu-system-aarch64 2>/dev/null; sleep 1
cd /root/glqemu || exit 1
setsid nohup qemu-system-aarch64 -machine virt -cpu cortex-a72 -smp 8 -m 2048 \
 -nographic -s -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
 -kernel Image.fidelity -initrd initrd_pw10.cpio.gz -append "console=ttyAMA0 nokaslr" > t105.log 2>&1 < /dev/null &
sleep 8
timeout 40 gdb-multiarch -batch -ex "set confirm off" -ex "set pagination off" \
  -ex "file /root/glqemu/vmlinux.fidelity" -ex "target remote :1234" \
  -ex "source /root/glqemu/probe11.py" -ex "continue" > ch25.out 2>&1
echo "=== ch25 ==="; grep -a "ready11\|RMW\|lock.waiters\|owner.pi_waiters\|waiter.task" ch25.out | head -14
pkill -9 -f qemu-system-aarch64 2>/dev/null
