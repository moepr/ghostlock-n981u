#!/bin/bash
# 扫 G12_T2_DELAY：找"设备 ALIVE 且 rq1=-35(环成立)"的窗口。SKIP_SPRAY，不喷。
ADB="adb -s 192.168.31.142:5555"; BIN=${BIN:-/data/deepseek_harness_projects/dsh-go-repos/tmp/root/bin/glf.p28}
BASE="G12_TEXT_BASE=0xffffff8008080000 G12_LEAK_VERIFY=1 G12_W_TIMEOUT_MS=3000 G12_W_TIMEOUT_ABS=1 G12_RQ_DELAY_MS=50 G12_CLEAN1=1 G12_SKIP_SPRAY=1 G12_TRIG_N=1 G12_PARK_FOREVER=1 G12_NO_EXIT=1 G12_MARK_SD=1"
up(){ for i in $(seq 1 80); do timeout 8 $ADB connect 192.168.31.142:5555 >/dev/null 2>&1
  U=$(timeout 8 $ADB shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r'); [ -n "$U" ] && [ "$U" -gt 15 ] 2>/dev/null && { echo "$U"; return 0; }; sleep 10; done; return 1; }
one(){
  local D=$1
  local U0; U0=$(up) || { echo "D=$D NO_DEVICE"; return; }
  timeout 30 $ADB shell 'rm -f /sdcard/gl_marks.txt' >/dev/null 2>&1
  timeout 90 $ADB push "$BIN" /data/local/tmp/glfZ >/dev/null 2>&1
  local M0; M0=$(timeout 20 $ADB shell 'md5sum /data/local/tmp/glfZ'|cut -d' ' -f1|tr -d '\r')
  echo "--- D=$D md5=$M0 U0=$U0"
  timeout 90 $ADB shell "cd /data/local/tmp && $BASE G12_T2_DELAY=$D timeout 30 ./glfZ root" >/dev/null 2>&1
  sleep 3
  local U1; U1=$(timeout 8 $ADB shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r')
  local V="CRASH"; [ -n "$U1" ] && [ "$U1" -gt "$U0" ] 2>/dev/null && V="ALIVE"
  echo "    verdict=$V U1=${U1:-none}"
  # marks 在 /sdcard 跨重启保留
  for t in 1 2 3 4 5 6; do
    local M; M=$(timeout 12 $ADB shell 'cat /sdcard/gl_marks.txt 2>/dev/null' 2>/dev/null|tr -d '\r'|tr '\n' '|')
    if [ -n "$M" ]; then echo "    marks: ${M:0:300}"; return; fi
    timeout 8 $ADB connect 192.168.31.142:5555 >/dev/null 2>&1; sleep 15
  done
  echo "    marks: (unreadable)"
}
echo "=== scan start $(date +%H:%M:%S) ==="
for D in 200 500 1000; do one $D; done
echo "=== scan done $(date +%H:%M:%S) ==="
