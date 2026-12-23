#!/bin/sh
# stats.sh —— N 次「新 boot 单次尝试」统计 APatch late-load 链成功率，并保存失败原因/日志。
#   usage: SERIAL=... TRIES=6 sh stats.sh
#   each try: adb reboot -> clean_push.sh -> run_chain.sh (< /dev/null)，记录 CHAIN-RESULT。
#   分类：OK / APATCH-FAIL（FAIL(late-*) 或根链已过但无结果，多为 APatch 阶段设备重启/崩溃）/
#         ROOT-FAIL（根链阶段失败或无结果，多为 ghostlock 崩溃）
#   失败时在下一轮 clean_push 之前抓取：host tail + 设备侧 apatch_start.log / selc 日志 / dmesg / logcat APatchD。
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
HERE=$(cd "$(dirname "$0")" && pwd)
TRIES=${TRIES:-6}
TAG=${TAG:-run}
ok=0; rootfail=0; apatchfail=0
summary=/tmp/apatch_stats_${TAG}_summary.txt
: > "$summary"

wait_dev() {
	k=0
	while [ "$k" -lt 36 ]; do
		"$ADB" -s "$SERIAL" get-state >/dev/null 2>&1 && return 0
		sleep 5; k=$((k + 1))
	done
	return 1
}

collect_diag() {
	OUT="$1"; DIAG="/tmp/apatch_stats_${TAG}_${i}_diag.txt"
	{
		echo "== host output tail =="; tail -30 "$OUT"
		echo "== chain markers =="; grep -aE 'CHAIN-RESULT=|APATCH-START=|LATE-PREP=|\[chain\]|\[late\]' "$OUT" | tail -50
		if wait_dev; then
			echo "== device: /data/local/tmp/replay/apatch_start.log (tail) =="
			"$ADB" -s "$SERIAL" shell 'tail -40 /data/local/tmp/replay/apatch_start.log 2>/dev/null' 2>&1
			echo "== device: latest selc log (tail) =="
			"$ADB" -s "$SERIAL" shell 'f=$(ls -t /data/local/tmp/replay/selc_*.log 2>/dev/null | head -1); echo "file=$f"; tail -25 "$f" 2>/dev/null' 2>&1
			echo "== device: state =="
			"$ADB" -s "$SERIAL" shell 'getprop sys.boot_completed; uptime; getenforce; ls -l /sys/module/kernelpatch 2>&1; pidof me.bmax.apatch; ls -la /data/local/tmp/replay 2>&1 | tail -12' 2>&1
			echo "== device: dmesg (kernelpatch/oops/panic) =="
			"$ADB" -s "$SERIAL" shell 'su -c "dmesg | grep -aE \"kernelpatch|oops|panic|BUG|Unable to handle|apd|late_load|package_config|enforcing|LKM\" | tail -40" 2>&1' 2>&1 | tail -45
			echo "== device: logcat APatchD =="
			"$ADB" -s "$SERIAL" shell 'su -c "logcat -d -s APatchD | tail -30" 2>&1' 2>&1 | tail -35
			echo "== device: /data/adb/ap/log list =="
			"$ADB" -s "$SERIAL" shell 'su -c "ls -la /data/adb/ap/log 2>&1; tail -20 /data/adb/ap/log/* 2>/dev/null" 2>&1' 2>&1 | tail -35
		else
			echo "[!] device not reachable for diagnostics"
		fi
	} > "$DIAG" 2>&1
	echo "  diag: $DIAG"
}

i=1
while [ "$i" -le "$TRIES" ]; do
	echo "===== try $i/$TRIES ====="
	if ! wait_dev; then
		echo "[!] device lost"; echo "try$i: NO-DEVICE" >> "$summary"; i=$((i + 1)); continue
	fi
	"$ADB" -s "$SERIAL" reboot >/dev/null 2>&1 || true
	sleep 8
	if ! wait_dev; then
		echo "[!] device lost after reboot"; echo "try$i: NO-DEVICE" >> "$summary"; i=$((i + 1)); continue
	fi
	sleep 10
	if ! sh "$HERE/clean_push.sh" > "/tmp/apatch_stats_${TAG}_${i}_prep.log" 2>&1; then
		echo "[!] clean_push failed"; echo "try$i: PREP-FAIL" >> "$summary"
		cp "/tmp/apatch_stats_${TAG}_${i}_prep.log" "/tmp/apatch_stats_${TAG}_${i}_diag.txt" 2>/dev/null
		i=$((i + 1)); continue
	fi
	OUT="/tmp/apatch_stats_${TAG}_${i}.log"
	"$ADB" -s "$SERIAL" shell "sh /data/local/tmp/replay/pack/run_chain.sh < /dev/null" > "$OUT" 2>&1
	RES=$(grep -a 'CHAIN-RESULT=' "$OUT" | tail -1)
	if echo "$RES" | grep -q 'CHAIN-RESULT=OK'; then
		echo "try$i: OK   ($RES)"; echo "try$i: OK" >> "$summary"; ok=$((ok + 1))
	elif echo "$RES" | grep -q 'CHAIN-RESULT=FAIL('; then
		if echo "$RES" | grep -q 'CHAIN-RESULT=FAIL(late-'; then
			echo "try$i: APATCH-FAIL ($RES)"; echo "try$i: APATCH-FAIL $RES" >> "$summary"; apatchfail=$((apatchfail + 1))
		else
			echo "try$i: ROOT-FAIL ($RES)"; echo "try$i: ROOT-FAIL $RES" >> "$summary"; rootfail=$((rootfail + 1))
		fi
		collect_diag "$OUT"
	elif grep -aq '\[chain\] su_ns id: uid=0(root)' "$OUT" && grep -aq '\[late\]' "$OUT"; then
		echo "try$i: APATCH-FAIL(no-result; device reboot/crash during APatch phase)"
		echo "try$i: APATCH-FAIL(no-result)" >> "$summary"; apatchfail=$((apatchfail + 1)); collect_diag "$OUT"
	else
		echo "try$i: ROOT-FAIL(no-result; likely ghostlock crash/reboot)"
		echo "try$i: ROOT-FAIL(no-result)" >> "$summary"; rootfail=$((rootfail + 1)); collect_diag "$OUT"
	fi
	echo "  detail log: $OUT"
	sleep 3
	i=$((i + 1))
done

total=$((ok + rootfail + apatchfail))
rootok=$((ok + apatchfail))
echo "================ APATCH-STATS ($TAG) ================"
cat "$summary"
echo "trials=$TRIES total=$total ok=$ok root_fail=$rootfail apatch_fail=$apatchfail"
[ "$total" -gt 0 ] && echo "overall_success_rate=$ok/$total"
[ "$rootok" -gt 0 ] && echo "apatch_side_success_given_root=$ok/$rootok"
exit 0
