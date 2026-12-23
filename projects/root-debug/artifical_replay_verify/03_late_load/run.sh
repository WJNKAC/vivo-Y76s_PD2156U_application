#!/bin/sh
# 03_late_load/run.sh — host-side automated replay:
#   fresh boot -> clean_push (APD/busybox from installed APatch APK, pack, ko,
#   test module) -> run_chain.sh (root chain + official `apd late-load` + checks).
# It parses the chain's markers and returns 0 only when every stage passed.
# On failure it reboots and retries (default 3 attempts), so LKM is never
# pre-loaded and /data/adb starts clean for every attempt.
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
HERE=$(cd "$(dirname "$0")/.." && pwd)
ATTEMPTS=${ATTEMPTS:-3}

i=1
while [ "$i" -le "$ATTEMPTS" ]; do
	echo "===== attempt $i/$ATTEMPTS ====="
	"$ADB" -s "$SERIAL" reboot >/dev/null 2>&1 || true
	sleep 5
	"$ADB" -s "$SERIAL" wait-for-device 2>/dev/null || { echo "[!] no device"; exit 1; }
	sleep 5
	sh "$HERE/01_clean_push/clean_push.sh" || { echo "[!] prepare failed"; exit 1; }
	OUTFILE=/tmp/late_load_attempt$i.log
	"$ADB" -s "$SERIAL" shell "sh /data/local/tmp/replay/pack/run_chain.sh < /dev/null" > "$OUTFILE" 2>&1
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
