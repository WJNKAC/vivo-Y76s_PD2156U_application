#!/bin/sh
# stats.sh —— N 次「新 boot 单次尝试」统计 APatch late-load 链成功率，并保存失败原因/日志。
#   usage: SERIAL=... TRIES=6 TAG=diag1 sh stats.sh
#          sh stats.sh --selftest        （只验证失败采集/解析路径，不跑链）
#   each try: adb reboot -> clean_push.sh -> run_chain.sh (< /dev/null)，记录 CHAIN-RESULT。
#   分类：OK / APATCH-FAIL（FAIL(late-*) 或根链已过但无结果）/ ROOT-FAIL（根链阶段失败或无结果）。
#   失败时在下一轮 clean_push 之前立即抓取（设备若被重启，先等回 boot 再抓，期间不再 reboot）：
#     host 输出、/data/local/tmp/replay 全量文件（selc_*.log/trace/apatch_start.log/...）、
#     /sys/fs/pstore/console-ramoops（≈ /proc/last_kmsg 内容）、/proc/last_kmsg（shell/root 均可试）、
#     AEE: /data/vendor/aee_exp/db_history 新增行 + 新 db.fatal.*.KE 的 ZZ_INTERNAL/BUILD_INFO/*.dbg.gz、
#     当前 dmesg/logcat/APatchD/ADB ap 日志、manager/APD 进程与连接日志。
#   解析输出 tryN/parse.txt：slide、最后 FINM 阶段、最后 w/stamp、对象状态、AEE 异常点、是否重启。
#   归档到 results/stats-<TAG>/。
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
HERE=$(cd "$(dirname "$0")" && pwd)
TAG=${TAG:-diag}
TRIES=${TRIES:-6}
RESDIR="$HERE/results/stats-${TAG}"
mkdir -p "$RESDIR"
SUMMARY="$RESDIR/summary.txt"
: > "$SUMMARY"
ok=0; rootfail=0; apatchfail=0
i=1
TRY_BID=""; TRY_UP=""; TRY_AEE_LINES=0

wait_dev() {
	k=0
	while [ "$k" -lt 36 ]; do
		"$ADB" -s "$SERIAL" get-state >/dev/null 2>&1 && return 0
		sleep 5; k=$((k + 1))
	done
	return 1
}
wait_boot() {
	k=0
	while [ "$k" -lt 60 ]; do
		bc=$("$ADB" -s "$SERIAL" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r\n')
		[ "$bc" = "1" ] && return 0
		sleep 2; k=$((k + 1))
	done
	return 1
}
dev() { "$ADB" -s "$SERIAL" shell "$@" 2>/dev/null; }
bootid() { dev 'cat /proc/sys/kernel/random/boot_id' | tr -d '\r\n'; }
uptime_s() { dev 'cut -d. -f1 /proc/uptime' | tr -d '\r\n'; }
bootreason() { dev 'getprop ro.boot.bootreason' | tr -d '\r\n'; }
aee_lines() { dev 'wc -l < /data/vendor/aee_exp/db_history' | tr -d '\r\n'; }

collect_failure() {
	CLASS="$1"; OUT="$2"; TDIR="$RESDIR/try$i"
	mkdir -p "$TDIR"
	cp "$OUT" "$TDIR/host_chain.log" 2>/dev/null
	echo "$CLASS" > "$TDIR/class.txt"
	REBOOTED=unknown; BR=""
	if wait_dev; then
		wait_boot || true
		sleep 2
		BID_NOW=$(bootid); UP_NOW=$(uptime_s); BR=$(bootreason)
		REBOOTED=no
		case "${UP_NOW:-}" in ''|*[!0-9]*) ;; *) [ "$UP_NOW" -lt "${TRY_UP:-0}" ] && REBOOTED=yes;; esac
		[ "$BID_NOW" != "$TRY_BID" ] && REBOOTED="$REBOOTED(bootid-changed)"
		{
			echo "class=$CLASS"
			echo "try_boot_id=$TRY_BID try_uptime=${TRY_UP}s"
			echo "now_boot_id=$BID_NOW now_uptime=${UP_NOW}s rebooted=$REBOOTED"
			echo "bootreason=$BR"
			echo "date=$(date)"
			echo "== host output tail =="
			tail -40 "$OUT"
		} > "$TDIR/failure.txt"
		# --- all top-level files in /data/local/tmp/replay (selc/trace/apatch_start/logs) ---
		RF=$(dev 'ls -p /data/local/tmp/replay 2>/dev/null' | tr -d '\r')
		{ echo "== replay files =="; echo "$RF"; } >> "$TDIR/failure.txt"
		echo "$RF" | while IFS= read -r f; do
			case "$f" in ''|*/|pack|*.old.*) continue;; esac
			"$ADB" -s "$SERIAL" exec-out cat "/data/local/tmp/replay/$f" > "$TDIR/dev_$f" 2>/dev/null
		done
		# --- pstore (previous-boot ram console; shell-readable) ---
		"$ADB" -s "$SERIAL" exec-out cat /sys/fs/pstore/console-ramoops > "$TDIR/dev_pstore_console_ramoops" 2>/dev/null
		"$ADB" -s "$SERIAL" exec-out cat /sys/fs/pstore/pmsg-ramoops-0 > "$TDIR/dev_pstore_pmsg" 2>/dev/null
		echo "pstore console bytes=$(wc -c < "$TDIR/dev_pstore_console_ramoops" 2>/dev/null)" >> "$TDIR/failure.txt"
		if [ -s "$TDIR/dev_pstore_console_ramoops" ]; then
			grep -a -n -B2 -A40 -E 'Unable to handle|Internal error|Kernel panic|Oops|__cfi_check_fail|misc_open' "$TDIR/dev_pstore_console_ramoops" > "$TDIR/dev_pstore_crash.txt" 2>/dev/null
			gzip -9 -c "$TDIR/dev_pstore_console_ramoops" > "$TDIR/dev_pstore_console_ramoops.gz" 2>/dev/null && rm -f "$TDIR/dev_pstore_console_ramoops"
			gzip -9 -c "$TDIR/dev_pstore_pmsg" > "$TDIR/dev_pstore_pmsg.gz" 2>/dev/null && rm -f "$TDIR/dev_pstore_pmsg"
		fi
		# --- /proc/last_kmsg via shell (usually EACCES), via su when root is available ---
		"$ADB" -s "$SERIAL" exec-out cat /proc/last_kmsg > "$TDIR/dev_last_kmsg_sh" 2>/dev/null
		if [ -s "$TDIR/dev_last_kmsg_sh" ] && head -c 200 "$TDIR/dev_last_kmsg_sh" 2>/dev/null | grep -q 'ram console'; then
			echo "last_kmsg(sh) bytes=$(wc -c < "$TDIR/dev_last_kmsg_sh")" >> "$TDIR/failure.txt"
		else
			rm -f "$TDIR/dev_last_kmsg_sh"; echo "last_kmsg(sh)=EACCES-or-empty" >> "$TDIR/failure.txt"
		fi
		# --- device state / dmesg / logcat ---
		{
			echo "== state $(date)"
			dev 'getprop sys.boot_completed; uptime; getenforce; ls -ld /sys/module/kernelpatch 2>&1; pidof me.bmax.apatch; pidof apd'
			dev 'ls -la /data/adb/ap 2>&1'
		} > "$TDIR/dev_state.txt" 2>&1
		dev 'dmesg 2>/dev/null' > "$TDIR/dev_dmesg_shell" 2>/dev/null
		dev 'logcat -d -s APatchD | tail -100' > "$TDIR/dev_logcat_APatchD_sh" 2>/dev/null
		dev 'logcat -d | grep -aE "SuperUserVM|Unable to connect|RootServices|libsu|SuperUser" | tail -40' > "$TDIR/dev_logcat_manager" 2>/dev/null
		if dev 'su -c id' | grep -q 'uid=0'; then
			echo "root_available=yes" >> "$TDIR/failure.txt"
			"$ADB" -s "$SERIAL" shell 'su -c "cat /proc/last_kmsg"' > "$TDIR/dev_last_kmsg_root" 2>/dev/null
			"$ADB" -s "$SERIAL" shell 'su -c "dmesg"' > "$TDIR/dev_dmesg_root" 2>/dev/null
			if [ -s "$TDIR/dev_dmesg_root" ]; then
				grep -aE 'kernelpatch|KernelPatch|init_module|finit_module|Unknown symbol|disagrees|Oops|panic|Unable to handle|CFI|cfi|misc_open' "$TDIR/dev_dmesg_root" > "$TDIR/dev_dmesg_root_grep" 2>/dev/null
				gzip -9 -c "$TDIR/dev_dmesg_root" > "$TDIR/dev_dmesg_root.gz" 2>/dev/null && rm -f "$TDIR/dev_dmesg_root"
			fi
			"$ADB" -s "$SERIAL" shell 'su -c "logcat -d -s APatchD"' > "$TDIR/dev_logcat_APatchD" 2>/dev/null
			"$ADB" -s "$SERIAL" shell 'su -c "tail -500 /data/adb/ap/log/logcat.log"' > "$TDIR/dev_apd_logcat" 2>/dev/null
			"$ADB" -s "$SERIAL" shell 'su -c "tail -200 /data/adb/ap/log/dmesg.log"' > "$TDIR/dev_apd_dmesg" 2>/dev/null
			"$ADB" -s "$SERIAL" shell 'su -c "ls -la /data/adb/ap; ls -la /data/adb/ap/log"' > "$TDIR/dev_adb_ap_ls" 2>/dev/null
		else
			echo "root_available=no" >> "$TDIR/failure.txt"
		fi
		# --- AEE: new db_history lines + new KE metadata/dbg ---
		AEE_AFTER=$(aee_lines)
		if [ "${AEE_AFTER:-0}" -gt "${TRY_AEE_LINES:-0}" ]; then
			dev "tail -n +$((TRY_AEE_LINES + 1)) /data/vendor/aee_exp/db_history" > "$TDIR/aee_history_new.txt" 2>/dev/null
		fi
		dev 'tail -n 40 /data/vendor/aee_exp/db_history' > "$TDIR/aee_history_tail.txt" 2>/dev/null
		if [ -s "$TDIR/aee_history_new.txt" ]; then
			for p in $(sed -n 's#^\(/data/vendor/aee_exp/db\.fatal\.[^,]*\.KE\),.*#\1#p' "$TDIR/aee_history_new.txt" 2>/dev/null | sort -u); do
				key=$(basename "$p")
				mkdir -p "$TDIR/aee_$key"
				"$ADB" -s "$SERIAL" exec-out cat "$p/ZZ_INTERNAL" > "$TDIR/aee_$key/ZZ_INTERNAL" 2>/dev/null
				"$ADB" -s "$SERIAL" exec-out cat "$p/BUILD_INFO" > "$TDIR/aee_$key/BUILD_INFO" 2>/dev/null
				dev "ls -la $p" > "$TDIR/aee_$key/ls.txt" 2>/dev/null
				DBG=$(dev "ls $p/*.dbg 2>/dev/null" | head -1 | tr -d '\r')
				if [ -n "$DBG" ]; then
					"$ADB" -s "$SERIAL" exec-out cat "$DBG" 2>/dev/null | gzip -9 > "$TDIR/aee_$key/$(basename "$DBG").gz"
					ADIR="$HERE/../work/aee/$TAG/try${i}_$key"
					mkdir -p "$ADIR"
					mv "$TDIR/aee_$key/$(basename "$DBG").gz" "$ADIR/" 2>/dev/null
					{
						echo "aee_dbg_host=$ADIR/$(basename "$DBG").gz"
						echo "aee_dbg_device=$DBG"
						echo "aee_dbg_gz_size=$(stat -c %s "$ADIR/$(basename "$DBG").gz" 2>/dev/null)"
						echo "aee_dbg_gz_sha256=$(sha256sum "$ADIR/$(basename "$DBG").gz" 2>/dev/null | cut -d' ' -f1)"
						echo "aee_dbg_device_sha256=$(dev "sha256sum $DBG 2>/dev/null" | cut -d' ' -f1)"
					} > "$TDIR/aee_$key/dbg_pointer.txt"
				fi
			done
		fi
		# --- parse ghostlock failure state ---
		SLIDE_HOST=$(grep -a '\[chain\] slide=' "$OUT" 2>/dev/null | tail -1 | sed 's/.*slide=//' | tr -d '\r')
		SELC=$(ls -t "$TDIR"/dev_selc_*.log 2>/dev/null | head -1)
		SLIDE_SELC=""; LAST_FINM=""; LAST_STAMP=""; OBJ=""
		if [ -n "$SELC" ]; then
			SLIDE_SELC=$(grep -a 'PERF slide=' "$SELC" | tail -1 | sed 's/.*slide=//;s/ .*//' | tr -d '\r')
			LAST_FINM=$(grep -a 'FINM ' "$SELC" | tail -4)
			LAST_STAMP=$(grep -aE 'WSTAMP|PRESTAMP|IP4STAMP|G1STAMP|PRESTAMP2' "$SELC" | tail -18)
			OBJ=$(grep -aE 'UHID slot=|STAGE0 |EARLYFOPS2|ION-PTR|ION-ADD|UNLINKF|REBUILD2|WALKORIG|WTEST|head\.next|head\.prev|KS_W13|KS_W14' "$SELC" | tail -30)
		fi
		{
			echo "== failure try$i class=$CLASS"
			echo "slide(host)=$SLIDE_HOST slide(selc)=$SLIDE_SELC rebooted=$REBOOTED bootreason=$BR"
			echo "-- last FINM stage --"; echo "$LAST_FINM"
			echo "-- last stamps --"; echo "$LAST_STAMP"
			echo "-- object state --"; echo "$OBJ"
			echo "-- AEE new history --"; grep -aE 'db\.fatal|KE at|bootreason' "$TDIR/aee_history_new.txt" 2>/dev/null | tail -8
			echo "-- pstore crash grep --"
			grep -aE 'Unable to handle|Kernel panic|Oops|__cfi|misc_open|Comm:|reboot:|pc :|lr :' "$TDIR/dev_pstore_crash.txt" 2>/dev/null | tail -30
			if [ -f "$TDIR/dev_apatch_start.log" ]; then
				echo "-- apatch_start.log tail --"; tail -80 "$TDIR/dev_apatch_start.log"
			fi
		} > "$TDIR/parse.txt"
		echo "== failure try$i class=$CLASS" >> "$SUMMARY"
		echo "  rebooted=$REBOOTED slide(host)=$SLIDE_HOST slide(selc)=$SLIDE_SELC" >> "$SUMMARY"
		AEE1=$(cat "$TDIR/aee_dir_meta" 2>/dev/null | head -1)
		if [ -s "$TDIR/aee_history_new.txt" ]; then
			cat "$TDIR/aee_history_new.txt" | grep -aE 'db\.fatal|bootreason' | tail -3 >> "$SUMMARY"
		fi
		[ -n "$LAST_FINM" ] && echo "  last-FINM: $(echo "$LAST_FINM" | tail -1)" >> "$SUMMARY"
	else
		echo "device unreachable for diagnostics" > "$TDIR/failure.txt"
		echo "== failure try$i class=$CLASS (device unreachable)" >> "$SUMMARY"
	fi
	echo "  diag dir: $TDIR"
}

# ---------- selftest ----------
if [ "${1:-}" = "--selftest" ]; then
	i=0; RESDIR="$HERE/results/stats-selftest"; mkdir -p "$RESDIR"; SUMMARY="$RESDIR/summary.txt"; : > "$SUMMARY"
	wait_dev || { echo "SELFTEST=FAIL(no-device)"; exit 1; }
	TRY_BID=$(bootid); TRY_UP=$(uptime_s); TRY_AEE_LINES=$(aee_lines)
	OUT=/tmp/apatch_stats_selftest_host.log
	printf '== CHAIN START selftest\n[chain] slide=0x0\n[chain] su_ns id: uid=0(root)\n[late] apatch_start.sh\n' > "$OUT"
	collect_failure "SELFTEST(no-result)" "$OUT"
	if [ -s "$RESDIR/try0/failure.txt" ] && [ -f "$RESDIR/try0/dev_pstore_console_ramoops.gz" ] && [ -s "$RESDIR/try0/parse.txt" ]; then
		echo "SELFTEST=OK dir=$RESDIR/try0"
	else
		echo "SELFTEST=FAIL dir=$RESDIR/try0"
	fi
	exit 0
fi

while [ "$i" -le "$TRIES" ]; do
	echo "===== try $i/$TRIES ====="
	if ! wait_dev; then
		echo "[!] device lost"; echo "try$i: NO-DEVICE" >> "$SUMMARY"; i=$((i + 1)); continue
	fi
	"$ADB" -s "$SERIAL" reboot >/dev/null 2>&1 || true
	sleep 8
	if ! wait_dev; then
		echo "[!] device lost after reboot"; echo "try$i: NO-DEVICE" >> "$SUMMARY"; i=$((i + 1)); continue
	fi
	sleep 10
	if ! sh "$HERE/clean_push.sh" > "$RESDIR/try${i}_prep.log" 2>&1; then
		echo "[!] clean_push failed"; echo "try$i: PREP-FAIL" >> "$SUMMARY"
		cp "$RESDIR/try${i}_prep.log" "$RESDIR/try${i}_prep_fail.log" 2>/dev/null
		i=$((i + 1)); continue
	fi
	TRY_BID=$(bootid); TRY_UP=$(uptime_s); TRY_AEE_LINES=$(aee_lines)
	OUT="$RESDIR/try${i}_chain.log"
	"$ADB" -s "$SERIAL" shell "sh /data/local/tmp/replay/pack/run_chain.sh < /dev/null" > "$OUT" 2>&1
	RES=$(grep -a 'CHAIN-RESULT=' "$OUT" | tail -1)
	if echo "$RES" | grep -q 'CHAIN-RESULT=OK'; then
		echo "try$i: OK   ($RES)"
		echo "try$i: OK" >> "$SUMMARY"; ok=$((ok + 1))
	elif echo "$RES" | grep -q 'CHAIN-RESULT=FAIL('; then
		if echo "$RES" | grep -q 'CHAIN-RESULT=FAIL(late-'; then
			echo "try$i: APATCH-FAIL ($RES)"; echo "try$i: APATCH-FAIL $RES" >> "$SUMMARY"; apatchfail=$((apatchfail + 1))
			collect_failure "APATCH-FAIL" "$OUT"
		else
			echo "try$i: ROOT-FAIL ($RES)"; echo "try$i: ROOT-FAIL $RES" >> "$SUMMARY"; rootfail=$((rootfail + 1))
			collect_failure "ROOT-FAIL" "$OUT"
		fi
	elif grep -aq '\[chain\] su_ns id: uid=0(root)' "$OUT" && grep -aq '\[late\]' "$OUT"; then
		echo "try$i: APATCH-FAIL(no-result; device lost/reboot during APatch phase)"
		echo "try$i: APATCH-FAIL(no-result)" >> "$SUMMARY"; apatchfail=$((apatchfail + 1))
		collect_failure "APATCH-FAIL(no-result)" "$OUT"
	else
		echo "try$i: ROOT-FAIL(no-result; ghostlock crash/reboot)"
		echo "try$i: ROOT-FAIL(no-result)" >> "$SUMMARY"; rootfail=$((rootfail + 1))
		collect_failure "ROOT-FAIL(no-result)" "$OUT"
	fi
	echo "  detail log: $OUT"
	sleep 3
	i=$((i + 1))
done

total=$((ok + rootfail + apatchfail))
rootok=$((ok + apatchfail))
{
	echo "================ APATCH-STATS ($TAG) ================"
	cat "$SUMMARY"
	echo "trials=$TRIES total=$total ok=$ok root_fail=$rootfail apatch_fail=$apatchfail"
	[ "$total" -gt 0 ] && echo "overall_success_rate=$ok/$total"
	[ "$rootok" -gt 0 ] && echo "apatch_side_success_given_root=$ok/$rootok"
} | tee "$RESDIR/stats.txt"
exit 0
