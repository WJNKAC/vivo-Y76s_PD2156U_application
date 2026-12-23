#!/system/bin/sh
# late_prepare.sh — root stage of the APatch official late-load path.
#  Run via:  /product/bin/su_ns -c "sh /data/local/tmp/replay/pack/late_prepare.sh"
#  Starts from an empty /data/adb: removes stale APatch state, installs ONLY the
#  official APD binary extracted from the manager APK, then runs
#  `apd late-load --module <kernelpatch.ko>` (official jailbreak flow).
#  Does NOT create /data/adb/ap, su_path, package_config, jailbreak or modules;
#  those must be created by APD (late-load / module install / events).
set -u
BASE=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
[ -n "$BASE" ] || BASE=/data/local/tmp/replay/pack
LATE="$BASE/late"
LOG=/data/local/tmp/replay/late_prepare.log
mkdir -p /data/local/tmp/replay 2>/dev/null
: > "$LOG" 2>/dev/null
log() { echo "$*"; echo "$*" >> "$LOG" 2>/dev/null; }
fail() { log "FAIL($1)"; echo "LATE-PREP=FAIL($1)"; chmod 644 "$LOG" 2>/dev/null; exit 1; }

[ "$(id -u 2>/dev/null)" = "0" ] || fail "not-root"
[ -e /sys/module/kernelpatch ] && fail "lkm-preloaded"
[ -f "$LATE/apd" ] || fail "no-apd"
[ -f "$LATE/kernelpatch.ko" ] || fail "no-ko"

# Our old chain-mounted Superuser su is no longer used: remove it so that the
# official su path (/system/bin/su, resolved through the LKM getname probe hook
# and redirected to APD by sucompat) is what the shell resolves.  su_ns (the
# root bridge) stays.
if [ -e /product/bin/su ]; then
	rm -f /product/bin/su 2>/dev/null || mv -f /product/bin/su /product/bin/su.legacy 2>/dev/null
	log "removed own mounted su: $(ls -l /product/bin/su 2>&1 | head -1)"
fi

# Stop any leftover APD daemon and purge APatch state (clean-env requirement).
for pid in $(pidof apd 2>/dev/null); do kill -9 "$pid" 2>/dev/null; done
rm -f /data/adb/apd 2>/dev/null
rm -rf /data/adb/ap /data/adb/modules /data/adb/modules_update 2>/dev/null
if [ -e /data/adb/ap ] || [ -e /data/adb/apd ]; then fail "dirty-data-adb"; fi
log "clean /data/adb:"
ls -la /data/adb >> "$LOG" 2>&1

# Install only the official APD binary (taken from the APatch manager APK).
cp -f "$LATE/apd" /data/adb/apd || fail "cp-apd"
chmod 755 /data/adb/apd || fail "chmod-apd"
if command -v restorecon >/dev/null 2>&1; then restorecon /data/adb/apd 2>/dev/null; fi
log "apd installed: $(ls -l /data/adb/apd 2>&1 | head -1)"

# Official late-load.  It daemonizes, loads the module through its own insmod,
# applies the Magisk policy, creates /data/adb/ap/jailbreak and sets enforcing.
/data/adb/apd late-load --module "$LATE/kernelpatch.ko" --package-name me.bmax.apatch
log "late-load launch rc=$?"

i=0
while [ "$i" -lt 30 ]; do
	[ -e /sys/module/kernelpatch ] && break
	i=$((i + 1)); sleep 1
done
if [ ! -e /sys/module/kernelpatch ]; then
	log "--- logcat APatchD ---"
	logcat -d -s APatchD 2>/dev/null | tail -40 >> "$LOG" 2>&1
	fail "no-lkm"
fi
log "lkm present after ${i}s"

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
log "enforcing after ${i}s"

# Su path: the APatch manager normally calls nativeResetSuPath("/system/bin/su")
# after it starts.  If that has not happened yet, do the same official supercall
# here (runtime kernel state only; no file under /data/adb is written).
dmesg 2>/dev/null | grep -a "su path reset" | tail -2 >> "$LOG" 2>&1
if ! dmesg 2>/dev/null | grep -aq "su path reset to /system/bin/su"; then
	"$LATE/sctool" reset /system/bin/su >> "$LOG" 2>&1
	log "sctool reset rc=$?"
fi
dmesg 2>/dev/null | grep -aE "su path reset|secctx_to_secid" | tail -4 >> "$LOG" 2>&1

log "late_prepare done"
chmod 644 "$LOG" 2>/dev/null
echo "LATE-PREP=OK"
exit 0
