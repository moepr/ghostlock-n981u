#!/bin/bash
pkill -9 -f qemu-system-aarch64 2>/dev/null; sleep 1
cd /root/glqemu || exit 1
setsid nohup qemu-system-aarch64 -machine virt -cpu cortex-a72 -smp 8 -m 2048 \
 -nographic -s -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
 -kernel Image.fidelity -initrd initrd_pw7.cpio.gz -append "console=ttyAMA0 nokaslr" > t91.log 2>&1 < /dev/null &
sleep 12
timeout 75 gdb-multiarch -batch -ex "set confirm off" -ex "set pagination off" \
  -ex "file /root/glqemu/vmlinux.fidelity" -ex "target remote :1234" \
  -ex "source /root/glqemu/probe6.py" -ex "continue" > ch11.out 2>&1
echo "=== ch11 ==="; grep -a "ready6\|ENQ\|START_PROXY" ch11.out | head -16
echo "=== t91 ==="; grep -a "pw7\|pw6" t91.log|head -10
pkill -9 -f qemu-system-aarch64 2>/dev/null
