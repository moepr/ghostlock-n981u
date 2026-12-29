#!/bin/bash
# 稳健 runner：等设备就绪 → 推送 → 跑 → 等重启 → 抓 KP 的 Process 行
ADB="adb -s 192.168.31.142:5555"
BIN=$1; shift
wait_up() { for i in $(seq 1 60); do timeout 8 $ADB connect 192.168.31.142:5555 >/dev/null 2>&1; U=$(timeout 8 $ADB shell 'cut -d. -f1 /proc/uptime' 2>/dev/null|tr -d '\r'); [ -n "$U" ] && [ "$U" -gt 25 ] 2>/dev/null && return 0; sleep 6; done; return 1; }
wait_up || { echo "device never came up"; exit 1; }
timeout 90 $ADB push $BIN /data/local/tmp/glfZ >/dev/null 2>&1
echo "md5=$(timeout 20 $ADB shell 'md5sum /data/local/tmp/glfZ'|cut -d' ' -f1|tr -d '\r')"
OLD=$(timeout 20 $ADB shell 'ls -t /data/log/dumpstate_lastkmsg_*_KP.log.gz|head -1'|tr -d '\r'|xargs basename)
echo "OLD=$OLD"
timeout 150 $ADB shell "cd /data/local/tmp && rm -f gl12.log; $* timeout 40 ./glfZ root > oZ.txt 2>&1; echo rc=\$?" 2>&1|tail -2
sleep 12
# 抓当场 marks（若还活着）
timeout 20 $ADB shell 'grep -aE "comm=|fx1-stamped|walk-sched|rq1|leak failed|W stack" /data/local/tmp/gl12.log 2>/dev/null|tail -5' 2>&1|head -6
wait_up >/dev/null 2>&1
NEW=$(timeout 20 $ADB shell 'ls -t /data/log/dumpstate_lastkmsg_*_KP.log.gz|head -1'|tr -d '\r'|xargs basename)
echo "NEW=$NEW"
if [ "$NEW" != "$OLD" ]; then
  timeout 60 $ADB pull "/data/log/$NEW" /data/deepseek_harness_projects/dsh-go-repos/tmp/root/kp/ >/dev/null 2>&1
  F="/data/deepseek_harness_projects/dsh-go-repos/tmp/root/kp/$NEW"
  echo "--- crash ---"; gunzip -c "$F" 2>/dev/null | grep -aE "kernel BUG|Unable to handle|Process .*pid: |pc : |Kernel panic"|head -6
  echo "--- regs ---"; gunzip -c "$F" 2>/dev/null | grep -aE "x3 : |x8 : |x0 : "|head -3
fi
