#!/bin/bash
# 部署 /data/local/tmp/glfZ 并在设备上校验 md5（离线自动等待重试）
# 用法: pushbin.sh <localbin> <expect_md5> [最大尝试=6]
set -u
DEV=192.168.31.142:5555
BIN=$1; EXP=$2; MAX=${3:-6}
for t in $(seq 1 $MAX); do
  for i in $(seq 1 20); do
    adb connect $DEV >/dev/null 2>&1
    U=$(timeout 6 adb -s $DEV shell 'cut -d. -f1 /proc/uptime' 2>/dev/null | tr -d '\r')
    [ -n "${U:-}" ] && break; sleep 8
  done
  if [ -z "${U:-}" ]; then echo "  [push $t] 设备不可达"; continue; fi
  timeout 90 adb -s $DEV push "$BIN" /data/local/tmp/glfZ >/dev/null 2>&1
  M=$(timeout 20 adb -s $DEV shell 'md5sum /data/local/tmp/glfZ 2>/dev/null' | cut -d' ' -f1 | tr -d '\r')
  if [ "$M" = "$EXP" ]; then echo "OK md5=$M (尝试 $t, uptime=$U)"; exit 0; fi
  echo "  [push $t] md5=${M:-none} != $EXP，重试"
  sleep 5
done
echo "FAIL 无法部署到 $EXP"; exit 1
