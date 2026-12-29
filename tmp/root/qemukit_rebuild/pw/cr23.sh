#!/bin/bash
pkill -9 -f qemu-system-aarch64 2>/dev/null; sleep 1
cd /root/glqemu || exit 1
setsid nohup qemu-system-aarch64 -machine virt -cpu cortex-a72 -smp 8 -m 2048 \
 -nographic -s -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
 -kernel Image.fidelity -initrd initrd_pw13.cpio.gz -append "console=ttyAMA0 nokaslr" > t103.log 2>&1 < /dev/null &
sleep 8
timeout 45 gdb-multiarch -batch -ex "set confirm off" -ex "set pagination off" \
  -ex "file /root/glqemu/vmlinux.fidelity" -ex "target remote :1234" \
  -ex "source /root/glqemu/probe10.py" -ex "continue" > ch23.out 2>&1
echo "=== ch24 ==="; grep -a "RMW\|RMW" ch23.out | head -14
echo "=== t102 ==="; grep -a "pw13" t103.log | sort -u | head -8
pkill -9 -f qemu-system-aarch64 2>/dev/null
