#!/bin/sh
# ab.sh —— A/B 驱动：逐个 variant 调用 stats.sh（OVERRIDE + MISC_CHECK），输出 O1/O2/O3 指标。
#   usage（manual_replay 根目录）： SERIAL=... TRIES=3 SOAK=60 sh work/ab.sh v0_baseline v1_lean ...
#   variant 文件在 work/ab/<name>.env；结果在 work/results/ab/<name>/
set -u
SERIAL=${SERIAL:-3538956564001EV}
TRIES=${TRIES:-3}
SOAK=${SOAK:-60}
HERE=$(cd "$(dirname "$0")" && pwd)
RESBASE="$HERE/results/ab"
mkdir -p "$RESBASE"
for v in "$@"; do
	VAR="$HERE/ab/$v.env"
	[ -f "$VAR" ] || { echo "[!] no variant $v"; continue; }
	RD="$RESBASE/$v"; mkdir -p "$RD"
	echo "===== variant $v (TRIES=$TRIES SOAK=$SOAK) ====="
	SERIAL="$SERIAL" TRIES="$TRIES" SOAK="$SOAK" OVERRIDE="$VAR" MISC_CHECK=1 RESDIR="$RD" TAG="ab_$v" sh "$HERE/stats.sh" > "$RD/driver.log" 2>&1
	tail -4 "$RD/driver.log"
	awk '
	/^try[0-9]+: (OK|FAIL)/ {
		runs++
		if ($0 ~ /: OK/) late++
		if ($0 ~ /m1=OK/) m1++
		if ($0 ~ /m2=OK/) m2++
		if ($0 ~ /soak=OK/) soak++
		if ($0 ~ /cfi=1/) cfi++
		if ($0 ~ /miscopen=1/) mo++
		if ($0 ~ /other=1/) oth++
		if ($0 ~ /newaee=1/) na++
		if ($0 ~ /: FAIL/) fail++
		if ($0 ~ /unsafe=1/) unsafe++
		if ($0 ~ /root=UNSAFE/) unsafe_root++
		if (match($0, /tread=[0-9]+/)) { s=substr($0,RSTART+6,RLENGTH-6); tread+=s; tread_seen++ }
		if (match($0, /window=[0-9]+/)) { s=substr($0,RSTART+7,RLENGTH-7); if (s+0>wmax) wmax=s+0; wseen++ }
	}
	END { printf("AB-SUMMARY runs=%d late_ok=%d fail=%d m1_ok=%d m2_ok=%d soak_ok=%d cfi=%d miscopen=%d other=%d newaee=%d unsafe=%d tread_anom=%d window_max_us=%s\n", runs+0, late+0, fail+0, m1+0, m2+0, soak+0, cfi+0, mo+0, oth+0, na+0, unsafe+0, tread+0, (wseen?wmax:"na")) }
	' "$RD/verdicts.txt" 2>/dev/null | tee "$RD/ab_summary.txt"
done
