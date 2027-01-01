#!/bin/bash
# A604: 设备掉线看门狗 —— 超过 THRESHOLD 秒没能探测到设备就推微信
#   通知地址: http://192.168.31.12:10666/pushWechat?text={title}：{body}
#   用法: bash tmp/root/watch_device.sh [阈值秒=600]
#   日志: tmp/root/device_watch.log
cd "$(dirname "$0")/../.." || exit 1
THRESH=${1:-600}
DEV=192.168.31.142
PORT=5555
PUSH=http://192.168.31.12:10666/pushWechat
LOG=tmp/root/device_watch.log
STATE=tmp/root/.watch_state          # 记录: 上次在线时间 本轮是否已通知 上次通知时间

last_up=$(date +%s)
notified=0
last_notify=0
[ -f "$STATE" ] && . "$STATE" 2>/dev/null

say() { echo "[$(date '+%m-%d %H:%M:%S')] $*" | tee -a "$LOG"; }

push() {   # push "<title>" "<body>"
    local title="$1" body="$2"
    local text="${title}：${body}"
    if command -v curl >/dev/null 2>&1; then
        curl -s -m 10 -G "$PUSH" --data-urlencode "text=${text}" -o /dev/null -w '%{http_code}' 2>/dev/null
    else
        python3 - "$PUSH" "$text" <<'PY' 2>/dev/null
import sys,urllib.parse,urllib.request
u=sys.argv[1]+"?"+urllib.parse.urlencode({"text":sys.argv[2]})
try:
    print(urllib.request.urlopen(u,timeout=10).status)
except Exception as e:
    print("ERR",e)
PY
    fi
}

probe() {  # 0=在线
    ping -c1 -W2 "$DEV" >/dev/null 2>&1 || return 1
    local u
    u=$(timeout 6 adb -s ${DEV}:${PORT} shell 'cut -d. -f1 /proc/uptime' 2>/dev/null | tr -d '\r')
    [ -n "$u" ] || return 1
    UP=$u
    return 0
}

say "watchdog start: threshold=${THRESH}s dev=${DEV}:${PORT}"
while :; do
    if probe; then
        now=$(date +%s)
        if [ "$notified" = "1" ]; then
            say "设备恢复：uptime=${UP}s"
            code=$(push "【N981U 已恢复】" "设备重新上线，uptime ${UP}s（掉线约 $(( (now-last_up)/60 )) 分钟）")
            say "恢复通知 http=$code"
            notified=0
        fi
        last_up=$now
    else
        now=$(date +%s)
        down=$(( now - last_up ))
        if [ "$notified" = "0" ] && [ "$down" -ge "$THRESH" ]; then
            kp=$(ls -t tmp/root/kp/*_KP.log.gz 2>/dev/null | head -1 | xargs -r basename)
            code=$(push "【N981U 掉线 $(( down/60 )) 分钟】" \
                        "设备 ping 不通（最后在线 $(date -d @${last_up} '+%H:%M:%S')，最后一个 KP: ${kp:-无}）。需要你手动断电重启。")
            say "掉线通知 http=$code（down=${down}s）"
            notified=1
            last_notify=$now
        elif [ "$notified" = "1" ] && [ $(( now - last_notify )) -ge 1800 ]; then
            code=$(push "【N981U 仍掉线 $(( down/60 )) 分钟】" "仍未恢复，仍需要手动断电重启。")
            say "重复提醒 http=$code（down=${down}s）"
            last_notify=$now
        fi
    fi
    printf 'last_up=%s\nnotified=%s\nlast_notify=%s\n' "$last_up" "$notified" "$last_notify" > "$STATE"
    sleep 60
done
