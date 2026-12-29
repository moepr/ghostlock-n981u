#!/bin/bash
pkill -9 -f qemu-system-aarch64 2>/dev/null; sleep 1
cd /root/glqemu || exit 1
setsid nohup qemu-system-aarch64 -machine virt -cpu cortex-a72 -smp 8 -m 2048 \
 -nographic -s -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
 -kernel Image.fidelity -initrd initrd_pw7.cpio.gz -append "console=ttyAMA0 nokaslr" > t92.log 2>&1 < /dev/null &
sleep 12
timeout 75 gdb-multiarch -batch -ex "set confirm off" -ex "set pagination off" \
  -ex "file /root/glqemu/vmlinux.fidelity" -ex "target remote :1234" \
  -ex "source /root/glqemu/probe7.py" -ex "continue" > ch12.out 2>&1
echo "=== ch12 ==="; grep -a "ready7\|TBLK\|FLOCK_PI" ch12.out | head -20
echo "=== ch12 errors ==="; grep -aiE "error|Cannot|Traceback|disabled" ch12.out | head -6
echo "=== t92 tail ==="; tail -6 t92.log
pkill -9 -f qemu-system-aarch64 2>/dev/null
