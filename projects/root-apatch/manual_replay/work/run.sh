#!/bin/sh
# run.sh —— root-apatch 重放（主机侧自动流程）：
#   fresh boot -> clean_push.sh（根链 pack + 官方 APD/busybox + kernelpatch.ko + 测试模块 + sctool）
#   -> 设备内 run_chain.sh（root 链 → APD 官方 late-load → su/模块/APD 自动检查）
# 解析 CHAIN-RESULT 与 LATE-LOAD/SU/MODULE/APD 标记；失败重启重试（默认 3 次），每次全新 boot。
# 用法（在 manual_replay 根目录）： SERIAL=3538956564001EV ATTEMPTS=3 sh work/run.sh
#   sh work/run.sh            # 默认 keep：不清空 /data/adb
#   sh work/run.sh --fresh    # 显式全新重放：清空 /data/adb
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
ATTEMPTS=${ATTEMPTS:-3}
FRESH=${FRESH:-0}
[ "${1:-}" = "--fresh" ] && FRESH=1

i=1
while [ "$i" -le "$ATTEMPTS" ]; do
	echo "===== attempt $i/$ATTEMPTS ====="
	"$ADB" -s "$SERIAL" reboot >/dev/null 2>&1 || true
	sleep 5
	"$ADB" -s "$SERIAL" wait-for-device 2>/dev/null || { echo "[!] no device"; exit 1; }
	sleep 5
	sh "$ROOT/clean_push.sh" || { echo "[!] prepare failed"; exit 1; }
	OUTFILE=/tmp/root_apatch_late_attempt$i.log
	if [ "$FRESH" = "1" ]; then
		"$ADB" -s "$SERIAL" shell "sh /data/local/tmp/replay/pack/run_chain.sh --fresh < /dev/null" > "$OUTFILE" 2>&1
	else
		"$ADB" -s "$SERIAL" shell "sh /data/local/tmp/replay/pack/run_chain.sh < /dev/null" > "$OUTFILE" 2>&1
	fi
	OUT=$(cat "$OUTFILE")
	echo "$OUT" | grep -aE '^\[late\]|^\[' | tail -50
	echo "$OUT" | grep -aE 'LATE-LOAD=|SU=|MODULE=|APD=|CHAIN-RESULT=' | tail -14
	if echo "$OUT" | grep -aq 'CHAIN-RESULT=OK'; then
		echo "LATE-LOAD-RESULT=OK attempt=$i log=$OUTFILE"
		exit 0
	fi
	echo "[!] attempt $i failed: $(echo "$OUT" | grep -a 'CHAIN-RESULT=' | tail -1)"
	i=$((i + 1))
done
echo "LATE-LOAD-RESULT=FAIL attempts=$ATTEMPTS"
exit 1
