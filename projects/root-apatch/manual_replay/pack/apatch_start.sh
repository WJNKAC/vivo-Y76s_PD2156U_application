#!/system/bin/sh
# apatch_start.sh —— 提权后启动 APatch 官方链路（**单入口**脚本）。
#   usage (as root): sh .../apatch_start.sh [--keep]
#     default : 清理 /data/adb（干净环境验收）
#     --keep  : 不删除 /data/adb（跨重启持久化测试）
#   steps: clean/keep -> 安装官方 APD（来自管理器 APK）-> 官方
#          `apd late-load --module kernelpatch.ko`（占位 --package-name，避免在 su 路径就绪前起管理器）
#          -> LKM 一出现就用官方 supercall 把 su 路径设为 /system/bin/su -> 等 Enforcing
#          -> 确保官方 busybox（来自 APK，模块命令/阶段脚本依赖）。
#   管理器由 driver（run_chain/persist_chain，uid2000）在 APD 阶段/模块完成后启动。
#   本机不再挂载/创建任何 su；su 由 APatch(LKM sucompat + /data/adb/apd) 提供。
set -u
BASE=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
[ -n "$BASE" ] || BASE=/data/local/tmp/replay/pack
LATE="$BASE/late"
MODE=${1:-clean}
CLEAN=1
[ "$MODE" = "--keep" ] && CLEAN=0
LOG=/data/local/tmp/replay/apatch_start.log
mkdir -p /data/local/tmp/replay 2>/dev/null
: > "$LOG" 2>/dev/null
log() { echo "$*"; echo "$*" >> "$LOG" 2>/dev/null; }
fail() { log "FAIL($1)"; echo "APATCH-START=FAIL($1)"; chmod 644 "$LOG" 2>/dev/null; exit 1; }

[ "$(id -u 2>/dev/null)" = "0" ] || fail "not-root"
[ -e /sys/module/kernelpatch ] && fail "lkm-preloaded"
[ -f "$LATE/apd" ] || fail "no-apd"
[ -f "$LATE/kernelpatch.ko" ] || fail "no-ko"
[ -x "$LATE/sctool" ] || fail "no-sctool"
[ -f "$LATE/busybox" ] || fail "no-busybox"

if [ "$CLEAN" = "1" ]; then
	for pid in $(pidof apd 2>/dev/null); do kill -9 "$pid" 2>/dev/null; done
	rm -f /data/adb/apd 2>/dev/null
	rm -rf /data/adb/ap /data/adb/modules /data/adb/modules_update 2>/dev/null
	if [ -e /data/adb/ap ] || [ -e /data/adb/apd ]; then fail "dirty-data-adb"; fi
	log "clean /data/adb:"
	ls -la /data/adb >> "$LOG" 2>&1
fi

# Install only the official APD binary (taken from the APatch manager APK).
if [ "$CLEAN" = "1" ] || [ ! -x /data/adb/apd ]; then
	cp -f "$LATE/apd" /data/adb/apd || fail "cp-apd"
	chmod 755 /data/adb/apd || fail "chmod-apd"
	if command -v restorecon >/dev/null 2>&1; then restorecon /data/adb/apd 2>/dev/null; fi
fi
log "apd: $(ls -l /data/adb/apd 2>&1 | head -1)"

# Official late-load.  --package-name is a dummy on purpose: the manager must
# not start before su_path is /system/bin/su, otherwise its libsu root service
# fails and the superuser page reports "Unable to connect to the root service".
/data/adb/apd late-load --module "$LATE/kernelpatch.ko" --package-name apd-no-manager
log "late-load launch rc=$?"

i=0
while [ "$i" -lt 300 ]; do
	[ -e /sys/module/kernelpatch ] && break
	i=$((i + 1)); sleep 0.1
done
if [ ! -e /sys/module/kernelpatch ]; then
	log "--- logcat APatchD ---"
	logcat -d -s APatchD 2>/dev/null | tail -40 >> "$LOG" 2>&1
	fail "no-lkm"
fi
log "lkm present (poll $i)"

# Set the LKM su path as soon as the LKM exists (retry until the supercall works).
i=0
while [ "$i" -lt 30 ]; do
	R=$("$LATE/sctool" reset /system/bin/su 2>&1)
	echo "$R" >> "$LOG" 2>&1
	echo "$R" | grep -q "RC 0x0000000000000000" && break
	i=$((i + 1)); sleep 0.1
done
log "sctool reset tries=$((i + 1))"

i=0
while [ "$i" -lt 20 ]; do
	[ "$(getenforce 2>/dev/null)" = "Enforcing" ] && break
	i=$((i + 1)); sleep 1
done
if [ "$(getenforce 2>/dev/null)" != "Enforcing" ]; then
	log "--- logcat APatchD ---"
	logcat -d -s APatchD 2>/dev/null | tail -20 >> "$LOG" 2>&1
	log "--- dmesg tail ---"
	dmesg 2>/dev/null | tail -8 >> "$LOG" 2>&1
	fail "not-enforcing"
fi
log "enforcing (poll $i)"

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

chmod 644 "$LOG" 2>/dev/null
if [ "$CLEAN" = "1" ]; then echo "APATCH-START=OK mode=clean"; else echo "APATCH-START=OK mode=keep"; fi
exit 0
