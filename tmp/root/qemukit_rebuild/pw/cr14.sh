#!/bin/bash
pkill -9 -f qemu-system-aarch64 2>/dev/null; sleep 1
cd /root/glqemu || exit 1
setsid nohup qemu-system-aarch64 -machine virt -cpu cortex-a72 -smp 8 -m 2048 \
 -nographic -s -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
 -kernel Image.fidelity -initrd initrd_pw8.cpio.gz -append "console=ttyAMA0 nokaslr" > t94.log 2>&1 < /dev/null &
sleep 32
timeout 60 gdb-multiarch -batch -ex "set confirm off" -ex "set pagination off" \
  -ex "file /root/glqemu/vmlinux.fidelity" -ex "target remote :1234" \
  -ex "source /root/glqemu/walk2.py" > ch14.out 2>&1
echo "=== ch14 ==="; grep -a "^T \|SCAN" ch14.out | head -12
echo "=== t94 ==="; grep -a "pw8\|pw7\|pw6" t94.log | sort -u | head -10
pkill -9 -f qemu-system-aarch64 2>/dev/null
