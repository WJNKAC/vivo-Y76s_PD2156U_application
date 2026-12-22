#!/bin/sh
# adb_run.sh — 主机侧：push + run + 重试（随机写崩，设备可能重启）
#   SERIAL=3538956564001EV TRIES=30 ./adb_run.sh
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
TRIES=${TRIES:-30}
HERE=$(cd "$(dirname "$0")" && pwd)
i=0
while [ "$i" -lt "$TRIES" ]; do
    i=$((i+1))
    "$ADB" -s "$SERIAL" wait-for-device 2>/dev/null || { sleep 5; continue; }
    if "$ADB" -s "$SERIAL" shell "/system/xbin/su -c 'id'" 2>/dev/null | grep -q 'uid=0'; then
        echo "[*] su already works (uid=0)"; break
    fi
    echo "[*] try $i: push + run"
    "$ADB" -s "$SERIAL" push "$HERE" /data/local/tmp/ 2>&1 | tail -1
    timeout 240 "$ADB" -s "$SERIAL" shell "sh /data/local/tmp/root-debug/run.sh" 2>&1 | tail -4
    if "$ADB" -s "$SERIAL" shell "/system/xbin/su -c 'id'" 2>/dev/null | grep -q 'uid=0'; then
        echo "[*] su works (uid=0)"; break
    fi
    sleep 5
done
echo "[*] done tries=$i"
