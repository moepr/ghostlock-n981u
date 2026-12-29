#!/bin/bash
pkill -9 -f qemu-system-aarch64 2>/dev/null; sleep 1
cd /root/glqemu || exit 1
setsid nohup qemu-system-aarch64 -machine virt -cpu cortex-a72 -smp 8 -m 2048 \
 -nographic -s -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
 -kernel Image.fidelity -initrd initrd_pw5.cpio.gz -append "console=ttyAMA0 nokaslr" > t90.log 2>&1 < /dev/null &
sleep 12
timeout 70 gdb-multiarch -batch -ex "set confirm off" -ex "set pagination off" \
  -ex "file /root/glqemu/vmlinux.fidelity" -ex "target remote :1234" \
  -ex "source /root/glqemu/probe5.py" -ex "continue" > ch10.out 2>&1
echo "=== ch10 ==="; grep -a "ready5\|REMOVE_WAITER\|START_PROXY\|CLEANUP_PROXY\|ADJ_CHAIN\|waiter=" ch10.out | head -22
echo "=== t90 ==="; grep -a "pw5" t90.log|head -10
pkill -9 -f qemu-system-aarch64 2>/dev/null
