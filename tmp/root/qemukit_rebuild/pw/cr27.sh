#!/bin/bash
pkill -9 -f qemu-system-aarch64 2>/dev/null; sleep 1
cd /root/glqemu || exit 1
setsid nohup qemu-system-aarch64 -machine virt -cpu cortex-a72 -smp 8 -m 2048 \
 -nographic -s -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
 -kernel Image.fidelity -initrd initrd_pw22d.cpio.gz -append "console=ttyAMA0 nokaslr" > t107.log 2>&1 < /dev/null &
sleep 6
timeout 45 gdb-multiarch -batch -ex "set confirm off" -ex "set pagination off" \
  -ex "file /root/glqemu/vmlinux.fidelity" -ex "target remote :1234" \
  -ex "source /root/glqemu/probe12.py" -ex "continue" > ch27.out 2>&1
echo "=== ch27 ==="; grep -a "ready12\|RMW\|ADJ" ch27.out | head -10
echo "=== t107 ==="; grep -a "pw22" t107.log|sort -u|head -8
pkill -9 -f qemu-system-aarch64 2>/dev/null
