#!/bin/bash
ADB="adb -s 192.168.31.142:5555"
for i in 1 2 3; do timeout 15 $ADB connect 192.168.31.142:5555 >/dev/null 2>&1; done
timeout 90 $ADB push /tmp/glf.h3 /data/local/tmp/glfZ >/dev/null 2>&1
echo "md5=$(timeout 20 $ADB shell 'md5sum /data/local/tmp/glfZ'|cut -d' ' -f1|tr -d '\r')"
OLD=$(timeout 20 $ADB shell 'ls -t /data/log/dumpstate_lastkmsg_*_KP.log.gz|head -1'|tr -d '\r')
timeout 150 $ADB shell 'cd /data/local/tmp && rm -f gl12.log; G12_TEXT_BASE=0xffffff8008080000 G12_STAMP_FX1=1 G12_FX1_TASKREL=0x800 G12_FX1_VERIFY=1 G12_FX1_L0=1 G12_PARK_SPIN=1 G12_TASK_FROM_CUR=1 G12_R1ONLY=1 G12_R1_PC=0xdead0000000000cc G12_R1_RIGHT=0 G12_WALK_SCHED=1 G12_SKIP_TRIGGER=1 timeout 45 ./glfZ root > oZ.txt 2>&1; echo rc=$?' 2>&1|tail -1
sleep 18
timeout 20 $ADB shell 'grep -aE "comm=|fx1-stamped|walk-sched|rq1|leak failed|W stack" /data/local/tmp/gl12.log 2>/dev/null|tail -6; grep -a "W stack" /data/local/tmp/oZ.txt 2>/dev/null|head -2' 2>&1|head -10
NEW=$(timeout 20 $ADB shell 'ls -t /data/log/dumpstate_lastkmsg_*_KP.log.gz|head -1'|tr -d '\r')
echo "OLD=$(basename "$OLD") NEW=$(basename "$NEW")"
