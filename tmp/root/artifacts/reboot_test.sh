#!/bin/bash
# N981U 重启可靠性测试：reboot → 等 oneclick_end → 验证 LSPosed 激活
# Usage: reboot_test.sh [rounds]
set -u
cd /data/deepseek_harness_projects/dsh-go-repos/tmp/root/artifacts
ROUNDS=${1:-5}
OUT="reboot_test_$(date +%m%d_%H%M).log"
LOG() { echo "[$(date +%T)] $*" | tee -a "$OUT"; }

mdns_port() { timeout 12 python3 mdnsq.py 2>/dev/null | grep SRV | tail -1 | sed "s/.*, //;s/)$//"; }

D=""
connect_dev() {
  local r i
  for i in $(seq 1 8); do
    r=$(mdns_port)
    if [ -n "$r" ]; then
      timeout 4 adb connect 192.168.31.142:$r >/dev/null 2>&1
      if timeout 6 adb -s 192.168.31.142:$r shell 'echo ok' 2>/dev/null | grep -q ok; then
        D=192.168.31.142:$r
        return 0
      fi
    fi
    sleep 2
  done
  return 1
}

connect_dev || { echo "no device"; exit 1; }
LOG "start rounds=$ROUNDS dev=$D"

for r in $(seq 1 "$ROUNDS"); do
  N0=$(timeout 6 adb -s $D shell 'grep -c "oneclick start" /data/local/tmp/gl/n981u_oneclick.log 2>/dev/null' 2>/dev/null | tr -d '\r')
  N0=${N0:-0}
  T0=$(date +%s)
  LOG "round $r: reboot (n0=$N0, dev=$D)"
  timeout 8 adb -s $D shell 'reboot' >/dev/null 2>&1
  sleep 25
  DONE=0
  for i in $(seq 1 200); do
    sleep 3
    if ! timeout 6 adb -s $D shell 'echo ok' 2>/dev/null | grep -q ok; then
      connect_dev >/dev/null 2>&1 || continue
      LOG "  reconnected $D"
    fi
    N=$(timeout 6 adb -s $D shell 'grep -c "oneclick start" /data/local/tmp/gl/n981u_oneclick.log 2>/dev/null' 2>/dev/null | tr -d '\r')
    case "$N" in ''|*[!0-9]*) continue;; esac
    if [ "$N" -gt "$N0" ]; then
      L=$(timeout 6 adb -s $D shell 'tail -1 /data/local/tmp/gl/n981u_oneclick.log 2>/dev/null' 2>/dev/null | tr -d '\r')
      case "$L" in
        *oneclick_end*)
          T1=$(date +%s); EL=$((T1-T0))
          LOG "round $r: DONE n=$N elapsed=${EL}s"
          DONE=1
          break;;
      esac
    fi
  done
  if [ "$DONE" = 0 ]; then
    LOG "round $r: TIMEOUT after $(( $(date +%s) - T0 ))s"
  fi
  sleep 2
  if connect_dev >/dev/null 2>&1; then
    ST=$(timeout 8 adb -s $D shell 'echo up=$(cut -d" " -f1 /proc/uptime); echo z=$(pidof zygote64) ss=$(pidof system_server) lspd=$(pidof lspd) zd=$(pidof zygiskd64); tail -1 /data/local/tmp/gl/n981u_oneclick.log' 2>/dev/null | tr '\r' ' ')
    LOG "round $r: state: $(echo $ST)"
    SS=$(timeout 6 adb -s $D shell 'pidof system_server' 2>/dev/null | tr -d '\r')
    ZY=$(timeout 6 adb -s $D shell 'pidof zygote64' 2>/dev/null | tr -d '\r')
    if [ -n "$SS" ]; then
      M1=$(timeout 8 adb -s $D shell "/system_ext/bin/su -c 'grep -c lsposed /proc/$SS/maps'" 2>/dev/null | tr -d '\r')
      M2=$(timeout 8 adb -s $D shell "/system_ext/bin/su -c 'grep -c libzygisk /proc/$ZY/maps'" 2>/dev/null | tr -d '\r')
      LOG "round $r: maps lsposed=$M1 libzygisk=$M2"
    fi
    BR=$(timeout 6 adb -s $D shell 'getprop ro.boot.bootreason' 2>/dev/null | tr -d '\r')
    LOG "round $r: bootreason=$BR"
    if [ "${BR#kernel_panic}" != "$BR" ]; then
      LOG "round $r: kernel_panic -> wait uptime>300 before next round"
      for i in $(seq 1 100); do
        U=$(timeout 6 adb -s $D shell 'cut -d" " -f1 /proc/uptime' 2>/dev/null | tr -d '\r')
        case "$U" in ''|*[!0-9.]*) sleep 5; continue;; esac
        if awk "BEGIN{exit !($U > 300)}"; then LOG "  uptime=$U ok"; break; fi
        sleep 5
      done
    fi
  fi
done
LOG "ALL DONE"
