#!/bin/bash
DIR=$(cd "$(dirname "$0")" && pwd)
D=192.168.31.142:5555
for attempt in 1 2 3 4; do
  echo "##### a59 attempt $attempt $(date +%H:%M:%S)"
  timeout 10 adb -s $D shell reboot >/dev/null 2>&1
  sleep 25
  for i in $(seq 1 30); do
    out=$(timeout 5 adb -s $D shell 'cat /proc/uptime' 2>/dev/null | tr -d '\r')
    [ -n "$out" ] && break
    timeout 4 adb connect $D >/dev/null 2>&1
    sleep 4
  done
  timeout 500 "$DIR"/do_a59.sh 2>&1 | tail -14
  if timeout 10 adb -s $D shell 'grep -q "stage-a59-service-proof.*ok=1" /data/local/tmp/gl/catcher15.log' 2>/dev/null; then
    echo "SERVICE-PROOF OK at attempt $attempt"
    timeout 10 adb -s $D shell 'grep -a "service-proof" /data/local/tmp/gl/catcher15.log | tail -1' 2>/dev/null
    break
  fi
done
