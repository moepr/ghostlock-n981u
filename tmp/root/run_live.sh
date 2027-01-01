#!/bin/bash
ADB="adb -s 192.168.31.142:5555"; BIN=/tmp/glf.e2
for t in $(seq 1 30); do timeout 8 $ADB connect >/dev/null 2>&1
  U=$(timeout 8 $ADB shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r')
  [ -n "$U" ] && [ "$U" -gt 40 ] 2>/dev/null && break; sleep 8; done
[ -z "$U" ] && { echo "no device"; exit 1; }
timeout 90 $ADB push $BIN /data/local/tmp/glfZ >/dev/null 2>&1
echo "md5=$(timeout 20 $ADB shell 'md5sum /data/local/tmp/glfZ'|cut -d' ' -f1|tr -d '\r')"
OLD=$(timeout 20 $ADB shell 'ls -t /data/log/dumpstate_lastkmsg_*_KP.log.gz|head -1'|tr -d '\r')
echo "[old KP]=$(basename $OLD)"
# W 保持阻塞（SKIP_RQ2），不喷涂，只让 sched_setattr 驱链
timeout 150 $ADB shell 'cd /data/local/tmp && rm -f gl12.log; G12_SKIP_RQ2=1 G12_R1ONLY=1 G12_R1_PC=0xdead0000000000cc G12_R1_RIGHT=0xdead0000000001cc G12_TASK_FROM_CUR=1 G12_WALK_SCHED=1 G12_SKIP_TRIGGER=1 timeout 45 ./glfZ root > oU.txt 2>&1; echo rc=$?' 2>&1|tail -2
sleep 30
for i in $(seq 1 20); do timeout 8 adb connect 192.168.31.142:5555 >/dev/null 2>&1; U=$(timeout 8 adb -s 192.168.31.142:5555 shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r'); [ -n "$U" ] && [ "$U" -gt 40 ] 2>/dev/null && { echo "up=$U"; break; }; sleep 10; done
timeout 20 adb -s 192.168.31.142:5555 shell 'tail -4 /data/local/tmp/gl12.log 2>/dev/null' 2>&1|head -5
