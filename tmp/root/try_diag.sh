#!/bin/bash
ADB="adb -s 192.168.31.142:5555"; BIN=/tmp/glf.m4
BASE="G12_TEXT_BASE=0xffffff8008080000 G12_STAMP_FX1=1 G12_FX1_VERIFY=1 G12_FX1_LK_OFF=0x50 G12_SPRAY_LOOP=3 G12_TRIG_N=1 G12_PARK_SPIN=1 G12_TASK_FROM_CUR=1 G12_R1ONLY=1 G12_R1_PC=0xdead0000000000cc G12_R1_RIGHT=0 G12_SKIP_TRIGGER=1 G12_SKIP_SLIDE=1 G12_MARK_SD=1"
wait_up(){ for i in $(seq 1 40); do timeout 8 $ADB connect 192.168.31.142:5555 >/dev/null 2>&1
  U=$(timeout 8 $ADB shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r'); [ -n "$U" ] && return 0; sleep 6; done; return 1; }
runone(){ local tag="$1" extra="$2"; local i
  wait_up || { echo "[$tag] no device"; return; }
  timeout 30 $ADB shell 'rm -f /sdcard/gl_marks.txt; rm -f /data/local/tmp/gl12.log' >/dev/null 2>&1
  timeout 90 $ADB push $BIN /data/local/tmp/glfZ >/dev/null 2>&1
  echo "[$tag] md5=$(timeout 20 $ADB shell 'md5sum /data/local/tmp/glfZ'|cut -d' ' -f1|tr -d '\r')"
  timeout 150 $ADB shell "cd /data/local/tmp && $BASE $extra timeout 40 ./glfZ root >/dev/null 2>&1; echo rc=\$?" 2>&1|tail -1
  sleep 6
  for i in 1 2 3 4 5 6; do
    adb connect 192.168.31.142:5555 >/dev/null 2>&1
    M=$(timeout 15 $ADB shell 'cat /sdcard/gl_marks.txt 2>/dev/null' 2>/dev/null|tr -d '\r'|tr '\n' '|')
    [ -n "$M" ] && break; sleep 8
  done
  echo "[$tag] marks='$M'"
}
for n in 1 2; do runone "TR$n" "G12_FX1_TARGET_REL=0x2465200"; done
for n in 1 2; do runone "TK$n" "G12_FX1_TASKREL=0x800"; done
