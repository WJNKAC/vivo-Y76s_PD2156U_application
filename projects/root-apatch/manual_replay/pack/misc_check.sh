#!/system/bin/sh
# misc_check.sh —— misc 列表完整性校验（O1）。
#   usage (as root): sh misc_check.sh --mode m1|m2 [--soak SECONDS]
#   校验：/proc/misc 与 /sys/class/misc 均为 41 项、逐项 minor/name 一致、与 golden 41 项一致、无重复 minor；
#         安全 open/close /dev/{ashmem,ion,uhid,alarm}；--soak 每 2s 重复探针+校验并检查 AEE 无新增。
#   输出：REPORT 文件 + stdout 的 MISC-CHECK=OK/FAIL(...), SOAK=OK/FAIL(...)
set -u
MODE=m1
SOAK=0
while [ $# -gt 0 ]; do
	case "$1" in
		--mode) MODE=${2:-m1}; shift 2;;
		--soak) SOAK=${2:-0}; shift 2;;
		*) shift;;
	esac
done
OUTDIR=/data/local/tmp/replay
mkdir -p "$OUTDIR" 2>/dev/null
TS=$(date +%H%M%S)
REPORT="$OUTDIR/misc_check_${MODE}_${TS}.txt"
: > "$REPORT" 2>/dev/null
chmod 644 "$REPORT" 2>/dev/null
log() { echo "$*"; echo "$*" >> "$REPORT" 2>/dev/null; }
GOLD="$OUTDIR/.misc_gold_$$"
PROC="$OUTDIR/.misc_proc_$$"
SYS="$OUTDIR/.misc_sys_$$"
cat > "$GOLD" <<'EOL'
94 wlan
95 mtp_usb
96 usb_accessory
97 memory_bandwidth
98 network_throughput
99 network_latency
100 cpu_dma_latency
101 vivo_audio_ktv_dev
102 usip
103 smartpa
104 log_common
105 log_drop
106 alarm
107 ashmem
108 misc-sd
109 nq-nci
110 filedelete
111 handshake_accessory
112 gbe
113 cpu_loading
114 mdp_sync
115 RT_Monitor
116 aed1
117 aed0
118 scp
119 vivo_sensorhub
120 mali0
121 mcupm
122 sspm
123 atf_raw_buf
124 atf_log
125 gz_kree
126 mmp
127 ion
183 hw_random
200 tun
223 uinput
229 fuse
236 device-mapper
237 loop-control
239 uhid
EOL

check_misc() {
	awk '{print $1" "$2}' /proc/misc 2>/dev/null | sort -n > "$PROC" || return 1
	: > "$SYS"
	for d in /sys/class/misc/*; do
		[ -d "$d" ] || continue
		n=${d##*/}
		dv=$(cat "$d/dev" 2>/dev/null) || dv=""
		m=${dv##*:}
		[ -n "$m" ] && echo "$m $n" >> "$SYS"
	done
	sort -n "$SYS" -o "$SYS" 2>/dev/null
	PC=$(wc -l < "$PROC" 2>/dev/null | tr -d ' ')
	SC=$(wc -l < "$SYS" 2>/dev/null | tr -d ' ')
	case "$PC" in 41) :;; *) echo "FAIL(proc-count=$PC)"; return 1;; esac
	case "$SC" in 41) :;; *) echo "FAIL(sysfs-count=$SC)"; return 1;; esac
	if ! cmp -s "$PROC" "$SYS"; then
		echo "FAIL(proc!=sysfs)"
		diff "$PROC" "$SYS" 2>/dev/null | head -20 >> "$REPORT" 2>/dev/null
		return 1
	fi
	if ! cmp -s "$PROC" "$GOLD"; then
		echo "FAIL(proc!=golden)"
		diff "$GOLD" "$PROC" 2>/dev/null | head -20 >> "$REPORT" 2>/dev/null
		return 1
	fi
	dup=$(awk '{print $1}' "$PROC" | sort | uniq -d 2>/dev/null)
	if [ -n "$dup" ]; then echo "FAIL(dup-minor:$(echo "$dup" | tr '\n' ','))"; return 1; fi
	echo "OK"
	return 0
}

probe_one() {
	d="$1"
	( exec 3<"$d" ) 2>/dev/null || return 1
	echo "OPEN-OK $d"
	return 0
}

log "MISC-MODE=$MODE date=$(date) enforce=$(getenforce 2>/dev/null)"
R=$(check_misc) || { log "MISC-CHECK=$R"; rm -f "$GOLD" "$PROC" "$SYS"; exit 1; }
log "MISC-LIST=OK(count=41,proc==sysfs==golden)"
PF=""
for d in /dev/ashmem /dev/ion /dev/uhid /dev/alarm; do
	if probe_one "$d" >/dev/null 2>&1; then
		log "PROBE=OK $d"; PF="$PF $(basename "$d")=ok"
	else
		log "PROBE=FAIL $d"; PF="$PF $(basename "$d")=fail"
		log "MISC-CHECK=FAIL(probe:$d)"; rm -f "$GOLD" "$PROC" "$SYS"; exit 1
	fi
done
log "PROBES=$PF"

if [ "${SOAK:-0}" -gt 0 ] 2>/dev/null; then
	AEE0=$(wc -l < /data/vendor/aee_exp/db_history 2>/dev/null | tr -d ' ')
	U0=$(cut -d. -f1 /proc/uptime 2>/dev/null)
	i=0
	while [ "$i" -lt "$SOAK" ]; do
		for d in /dev/ashmem /dev/ion /dev/uhid /dev/alarm; do
			probe_one "$d" >/dev/null 2>&1 || { log "SOAK=FAIL(probe $d at ${i}s)"; log "MISC-CHECK=FAIL(soak-probe)"; rm -f "$GOLD" "$PROC" "$SYS"; exit 1; }
		done
		R=$(check_misc) || { log "SOAK=FAIL(misc-check ${R} at ${i}s)"; log "MISC-CHECK=FAIL(soak-list)"; rm -f "$GOLD" "$PROC" "$SYS"; exit 1; }
		sleep 2
		i=$((i + 2))
	done
	AEE1=$(wc -l < /data/vendor/aee_exp/db_history 2>/dev/null | tr -d ' ')
	U1=$(cut -d. -f1 /proc/uptime 2>/dev/null)
	if [ "${AEE1:-0}" -gt "${AEE0:-0}" ] 2>/dev/null; then
		log "SOAK=FAIL(new AEE lines $AEE0->$AEE1)"
		log "MISC-CHECK=FAIL(soak-aee)"; rm -f "$GOLD" "$PROC" "$SYS"; exit 1
	fi
	log "SOAK=OK seconds=$SOAK uptime=${U0}->${U1}"
fi
rm -f "$GOLD" "$PROC" "$SYS"
log "MISC-CHECK=OK mode=$MODE"
exit 0
