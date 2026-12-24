#!/system/bin/sh
# apatch_start.sh —— 提权后启动 APatch 官方链路（**单入口**脚本）。
#   usage (as root): sh .../apatch_start.sh [--keep|--fresh|--clean]
#     default : 保留 /data/adb（不删除授权/模块/APD 状态；缺少 APD 时补装）
#     --fresh : 清理 /data/adb 后重放（旧“全新重放”行为，显式选项）
#     --keep  : 与默认相同，兼容旧调用
#   steps: clean/keep -> 安装官方 APD（来自管理器 APK）-> 官方
#          `apd late-load --module kernelpatch.ko`（占位 --package-name，避免在 su 路径就绪前起管理器）
#          -> LKM 出现即用官方 supercall 设 su 路径 /system/bin/su -> 等 Enforcing
#          -> 确保官方 busybox（来自 APK，模块命令/阶段脚本依赖）。
#   管理器由 driver（run_chain/persist_chain，uid2000）在 APD 阶段/模块完成后启动。
#   本机不再挂载/创建任何 su；su 由 APatch(LKM sucompat + /data/adb/apd) 提供。
#   诊断：LOG（0644，逐步骤写入）含 boot_id/uptime、ko md5/sha/size、模块加载 dmesg/APatchD、
#         supercall HELLO/reset、/data/adb/ap/log 尾部；失败时额外 dump dmesg/APatchD/ps。
set -u
BASE=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
[ -n "$BASE" ] || BASE=/data/local/tmp/replay/pack
LATE="$BASE/late"
MODE=${1:-keep}
CLEAN=0
case "$MODE" in
	--fresh|--clean|fresh|clean) CLEAN=1;;
	--keep|keep) CLEAN=0;;
	*) echo "APATCH-START=FAIL(bad-mode:$MODE)"; exit 2;;
esac
LOG=/data/local/tmp/replay/apatch_start.log
mkdir -p /data/local/tmp/replay 2>/dev/null
: > "$LOG" 2>/dev/null
chmod 666 "$LOG" 2>/dev/null
log() { echo "$*"; echo "$*" >> "$LOG" 2>/dev/null; }
logf() { echo "$*" >> "$LOG" 2>/dev/null; }
dump_ap_logs() {
	logf "--- /data/adb/ap/log ---"
	if su -c id >/dev/null 2>&1; then
		su -c 'ls -la /data/adb/ap/log; tail -80 /data/adb/ap/log/logcat.log 2>/dev/null; tail -80 /data/adb/ap/log/dmesg.log 2>/dev/null' >> "$LOG" 2>&1
	else
		ls -la /data/adb/ap/log >> "$LOG" 2>&1
		for f in /data/adb/ap/log/logcat.log /data/adb/ap/log/dmesg.log; do
			[ -f "$f" ] || continue
			logf "tail $f:"
			tail -80 "$f" >> "$LOG" 2>&1
		done
	fi
}
dump_diag() {
	logf "--- diag $(date) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null) boot_id=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null) ---"
	logf "--- dmesg module/exception grep ---"
	if su -c id >/dev/null 2>&1; then
		su -c "dmesg | grep -aE 'kernelpatch|KernelPatch|init_module|finit_module|Unknown symbol|disagrees|module verification|taint|Oops|panic|Unable to handle|CFI|cfi'" 2>/dev/null | tail -60 >> "$LOG" 2>&1
	else
		dmesg 2>/dev/null | grep -aE 'kernelpatch|KernelPatch|init_module|finit_module|Unknown symbol|disagrees|module verification|taint|Oops|panic|Unable to handle|CFI|cfi' | tail -60 >> "$LOG" 2>&1
	fi
	logf "--- APatchD tail ---"
	logcat -d -s APatchD 2>/dev/null | tail -80 >> "$LOG" 2>&1
	dump_ap_logs
	logf "--- ps apd/manager ---"
	ps -A 2>/dev/null | grep -E 'apd|me.bmax.apatch' | head -10 >> "$LOG" 2>&1
}
fail() { log "FAIL($1)"; dump_diag; echo "APATCH-START=FAIL($1)"; chmod 666 "$LOG" 2>/dev/null; exit 1; }

log "== apatch_start begin date=$(date) mode=$MODE boot_id=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null) bootreason=$(getprop ro.boot.bootreason 2>/dev/null) enforce=$(getenforce 2>/dev/null)"
[ "$(id -u 2>/dev/null)" = "0" ] || fail "not-root"
[ -e /sys/module/kernelpatch ] && fail "lkm-preloaded"
[ -f "$LATE/apd" ] || fail "no-apd"
[ -f "$LATE/kernelpatch.ko" ] || fail "no-ko"
[ -x "$LATE/sctool" ] || fail "no-sctool"
[ -f "$LATE/busybox" ] || fail "no-busybox"

KO="$LATE/kernelpatch.ko"
KOMD5=$(md5sum "$KO" 2>/dev/null | cut -d' ' -f1)
KOSHA=$(sha256sum "$KO" 2>/dev/null | cut -d' ' -f1)
KOSZ=$(stat -c %s "$KO" 2>/dev/null)
log "ko path=$KO size=${KOSZ:-?} md5=${KOMD5:-?} sha256=${KOSHA:-?}"
if [ -f /data/local/tmp/replay/push_info.txt ]; then
	logf "push_info: $(tr '\n' ' ' < /data/local/tmp/replay/push_info.txt 2>/dev/null)"
fi

if [ "$CLEAN" = "1" ]; then
	for pid in $(pidof apd 2>/dev/null); do kill -9 "$pid" 2>/dev/null; done
	rm -f /data/adb/apd 2>/dev/null
	rm -rf /data/adb/ap /data/adb/modules /data/adb/modules_update 2>/dev/null
	if [ -e /data/adb/ap ] || [ -e /data/adb/apd ]; then fail "dirty-data-adb"; fi
	log "clean /data/adb:"
	ls -la /data/adb >> "$LOG" 2>&1
fi

# 默认 keep 模式也必须能从“全新 /data/adb”启动：目录不存在时创建，
# 不删除已有授权信息；随后若 APD 不存在则从 APK 提取物补装。
if [ ! -d /data/adb ]; then
	mkdir -p /data/adb || fail "mkdir-data-adb"
	chmod 755 /data/adb 2>/dev/null
	if command -v restorecon >/dev/null 2>&1; then restorecon /data/adb 2>/dev/null; fi
	log "created fresh /data/adb"
fi

# Install only the official APD binary (taken from the APatch manager APK).
if [ "$CLEAN" = "1" ] || [ ! -x /data/adb/apd ]; then
	cp -f "$LATE/apd" /data/adb/apd || fail "cp-apd"
	chmod 755 /data/adb/apd || fail "chmod-apd"
	if command -v restorecon >/dev/null 2>&1; then restorecon /data/adb/apd 2>/dev/null; fi
fi
log "apd: $(ls -l /data/adb/apd 2>&1 | head -1) version=$(/data/adb/apd --version 2>&1 | head -1)"

# Official late-load.  --package-name is a dummy on purpose: the manager must
# not start before su_path is /system/bin/su, otherwise its libsu root service
# fails and the superuser page reports "Unable to connect to the root service".
LE_BEFORE=$(logcat -d -s APatchD 2>/dev/null | wc -l)
log "== before late-load date=$(date) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null) lkm=$(ls -ld /sys/module/kernelpatch 2>&1 | head -1)"
echo "APATCH_START_BEGIN mode=$MODE ko_md5=${KOMD5:-?} ko_size=${KOSZ:-?}" > /dev/kmsg 2>/dev/null || true
/data/adb/apd late-load --module "$KO" --package-name apd-no-manager
LLRC=$?
log "late-load launch rc=$LLRC date=$(date) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null)"

i=0
while [ "$i" -lt 300 ]; do
	[ -e /sys/module/kernelpatch ] && break
	i=$((i + 1)); sleep 0.1
done
if [ ! -e /sys/module/kernelpatch ]; then
	log "lkm absent after poll=$i date=$(date) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null)"
	logf "--- APatchD new lines since before late-load (before=$LE_BEFORE) ---"
	logcat -d -s APatchD 2>/dev/null | tail -n +"$((LE_BEFORE + 1))" | tail -80 >> "$LOG" 2>&1
	log "--- probe: apd insmod (synchronous, diagnostics only) ---"
	PI=$(/data/adb/apd insmod "$KO" 2>&1); PRC=$?
	log "apd insmod rc=$PRC"
	echo "$PI" | tail -20 >> "$LOG" 2>&1
	fail "no-lkm"
fi
log "lkm present poll=$i date=$(date) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null) lkm=$(ls -ld /sys/module/kernelpatch 2>&1 | head -1)"
logf "--- dmesg kernelpatch/module lines ---"
dmesg 2>/dev/null | grep -aE 'kernelpatch|KernelPatch|init_module|finit_module|Unknown symbol|disagrees|module verification|taint' | tail -50 >> "$LOG" 2>&1
logf "--- APatchD tail after lkm ---"
logcat -d -s APatchD 2>/dev/null | tail -80 >> "$LOG" 2>&1

# Supercall HELLO + set the LKM su path as soon as the LKM exists.
H=$("$LATE/sctool" 2>&1 | tr '\n' ' ')
log "sctool HELLO: $H"
i=0
while [ "$i" -lt 30 ]; do
	R=$("$LATE/sctool" reset /system/bin/su 2>&1)
	echo "$R" >> "$LOG" 2>&1
	echo "$R" | grep -q "RC 0x0000000000000000" && break
	i=$((i + 1)); sleep 0.1
done
log "sctool reset tries=$((i + 1)) last=$(echo "$R" | tr '\n' ' ')"

i=0
while [ "$i" -lt 20 ]; do
	[ "$(getenforce 2>/dev/null)" = "Enforcing" ] && break
	i=$((i + 1)); sleep 1
done
if [ "$(getenforce 2>/dev/null)" != "Enforcing" ]; then
	fail "not-enforcing"
fi
log "enforcing poll=$i date=$(date) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null)"
logf "--- APatchD tail after enforce ---"
logcat -d -s APatchD 2>/dev/null | tail -80 >> "$LOG" 2>&1

# Official busybox from the manager APK (needed by apd module install/stages).
# Under Enforcing the shell domain cannot write /data/adb; install via APD's
# root shell (su -> /data/adb/apd) which runs in the magisk domain, like before.
BB=$(su -c "if [ ! -x /data/adb/ap/bin/busybox ]; then mkdir -p /data/adb/ap/bin; cp -f $LATE/busybox /data/adb/ap/bin/busybox; chmod 755 /data/adb/ap/bin/busybox; ln -sf /data/adb/apd /data/adb/ap/bin/apd; ln -sf /data/adb/apd /data/adb/ap/bin/magiskpolicy; ln -sf /data/adb/apd /data/adb/ap/bin/resetprop; fi; test -x /data/adb/ap/bin/busybox && echo BUSYBOX-OK" 2>&1)
echo "$BB" >> "$LOG" 2>&1
echo "$BB" | grep -q BUSYBOX-OK || fail "busybox"
log "busybox ok"

# NOTE: the manager is started by the driver after the APatch stages/module
# setup (see run_chain.sh / persist_chain.sh).  Starting it from this root
# shell instance early made its libsu root service fail on Y76s; starting it
# from the uid2000 chain shell after the stages (validated sequence) works.

logf "--- dmesg kernelpatch/module lines (end; via su when enforcing) ---"
if su -c id >/dev/null 2>&1; then
	su -c "dmesg" 2>/dev/null | grep -aE 'kernelpatch|KernelPatch|init_module|finit_module|module_layout' | tail -40 >> "$LOG" 2>&1
else
	dmesg 2>/dev/null | grep -aE 'kernelpatch|KernelPatch|init_module|finit_module|module_layout' | tail -40 >> "$LOG" 2>&1
fi
dump_ap_logs
log "== apatch_start end date=$(date) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null) boot_id=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)"
chmod 666 "$LOG" 2>/dev/null
if [ "$CLEAN" = "1" ]; then echo "APATCH-START=OK mode=clean"; else echo "APATCH-START=OK mode=keep"; fi
exit 0
