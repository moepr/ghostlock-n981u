#!/bin/bash
ADB="adb -s 192.168.31.142:5555"; BIN=/tmp/glf.g4
for t in $(seq 1 30); do timeout 8 $ADB connect >/dev/null 2>&1
  U=$(timeout 8 $ADB shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r')
  [ -n "$U" ] && [ "$U" -gt 40 ] 2>/dev/null && break; sleep 8; done
[ -z "$U" ] && { echo "no device"; exit 1; }
timeout 90 $ADB push $BIN /data/local/tmp/glfZ >/dev/null 2>&1
echo "md5=$(timeout 20 $ADB shell 'md5sum /data/local/tmp/glfZ'|cut -d' ' -f1|tr -d '\r')"
timeout 150 $ADB shell 'cd /data/local/tmp && rm -f gl12.log; G12_STAMP_FX1=1 G12_FX1_TASKREL=0x800 G12_FX1_L0=1 G12_FX1_VERIFY=1 G12_PARK_SPIN=1 G12_R1ONLY=1 G12_R1_PC=0xdead0000000000cc G12_R1_RIGHT=0 G12_TASK_FROM_CUR=1 G12_WALK_SCHED=1 G12_SKIP_TRIGGER=1 timeout 45 ./glfZ root > oZ.txt 2>&1; echo rc=$?' 2>&1|tail -2
sleep 30
for i in $(seq 1 18); do timeout 8 adb connect 192.168.31.142:5555 >/dev/null 2>&1; U=$(timeout 8 adb -s 192.168.31.142:5555 shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r'); [ -n "$U" ] && [ "$U" -gt 40 ] 2>/dev/null && { echo "up=$U"; break; }; sleep 10; done
N=$(timeout 20 adb -s 192.168.31.142:5555 shell 'ls -t /data/log/dumpstate_lastkmsg_*_KP.log.gz|head -1'|tr -d '\r'); echo "KP=$(basename $N)"
timeout 60 adb -s 192.168.31.142:5555 pull "/data/log/$(basename $N)" tmp/root/kp/ >/dev/null 2>&1
gunzip -c "tmp/root/kp/$(basename $N)" 2>/dev/null|grep -aE "Unable to handle|pc : |lr : |x0 : "|head -5
