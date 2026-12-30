#!/bin/bash
# 严格存活判定：运行前 U0，运行后立刻 U1（连续即存活）
ADB="adb -s 192.168.31.142:5555"; BIN=${BIN:-/tmp/glf.m4}
BASE="G12_TEXT_BASE=0xffffff8008080000 G12_STAMP_FX1=1 G12_FX1_VERIFY=1 G12_FX1_LK_OFF=0x50 G12_SPRAY_LOOP=3 G12_TRIG_N=1 G12_PARK_SPIN=1 G12_TASK_FROM_CUR=1 G12_R1ONLY=1 G12_R1_PC=0xdead0000000000cc G12_R1_RIGHT=0 G12_SKIP_TRIGGER=1 G12_SKIP_SLIDE=1 G12_MARK_SD=1"
wait_up(){ for i in $(seq 1 110); do timeout 8 $ADB connect 192.168.31.142:5555 >/dev/null 2>&1
  U=$(timeout 8 $ADB shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r'); [ -n "$U" ] && { echo "$U"; return 0; }; sleep 7; done; return 1; }
for spec in "TASKREL 0x800" "DSMS 0x3449BC0" "TASKREL 0x800" "DSMS 0x3449BC0"; do
  set -- $spec; tag=$1; off=$2
  U0=$(wait_up) || { echo "[$tag] no device"; continue; }
  timeout 30 $ADB shell 'rm -f /sdcard/gl_marks.txt' >/dev/null 2>&1
  timeout 90 $ADB push $BIN /data/local/tmp/glfZ >/dev/null 2>&1
  timeout 150 $ADB shell "cd /data/local/tmp && $BASE G12_FX1_TARGET_REL=$off timeout 40 ./glfZ root >/dev/null 2>&1; echo rc=\$?" 2>&1|tail -1
  U1=""; for k in 1 2 3 4 5; do U1=$(timeout 6 $ADB shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r'); [ -n "$U1" ] && break; sleep 2; done
  M=$(timeout 15 $ADB shell 'cat /sdcard/gl_marks.txt 2>/dev/null' 2>/dev/null|tr -d '\r'|tr '\n' '|')
  V="CRASH(reboot)"; [ -n "$U1" ] && [ "$U1" -gt "$U0" ] 2>/dev/null && V="ALIVE"
  echo "[$tag off=$off] U0=$U0 U1=$U1 => $V"
  echo "    marks=${M:0:150}"
  [ "$V" != "ALIVE" ] && sleep 20
done
