#!/system/bin/sh
# run_chain.sh —— 人工重放：设备内「按链自动执行」
#   用法（adb shell 里）： sh /data/local/tmp/replay/pack/run_chain.sh
#   链路：pslide3 取 slide → ghostlock_v5.73(S0) → 等 daemon spawn（不再挂载自建 su）
#         → 经 daemon(rd.req) 起 shx srv → 从本 shell(uid2000,caps0) 用 shx cli 验 root
#   每轮用唯一命名的日志/mnt 目录（旧日志可能因权限删不掉，避免假命中）。
set -u
BASE=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
[ -n "$BASE" ] || BASE=/data/local/tmp/replay/pack
RUNDIR=/data/local/tmp/replay
TS=$(date +%H%M%S)
LOG=$RUNDIR/selc_$TS.log
MNT=$RUNDIR/mnt_$TS
SHXLOG=$RUNDIR/shx_$TS.log
PSL="$BASE/pslide3"; [ -x "$PSL" ] || PSL=/data/local/tmp/pslide3

BID0=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)
UP0=$(cut -d. -f1 /proc/uptime 2>/dev/null)
echo "== CHAIN START $(date) log=$LOG mnt=$MNT boot_id=$BID0 uptime=${UP0}s"
rm -rf "$MNT" "$SHXLOG" 2>/dev/null
mkdir -p "$RUNDIR" 2>/dev/null

S=$("$PSL" 2>&1 | sed -n 's/.*best=\([0-9a-fA-Fx]*\).*/\1/p' | head -1)
if [ -z "$S" ]; then echo "CHAIN-RESULT=FAIL(no-slide)"; exit 1; fi
# slide=0 是有效结果（采样 IP == 编译地址），但 ghostlock 对 sl==0 会 KASLR-UNRESOLVED-ABORT
if [ "$S" = "0" ] || [ "$S" = "0x0" ]; then echo "CHAIN-RESULT=RETRY(slide-zero)"; exit 2; fi
echo "[chain] slide=$S"

# ---- ghostlock env: base + optional per-variant override (A/B) ----
ENVF="$BASE/ghost_env.base.sh"
[ -f "$ENVF" ] || { echo "CHAIN-RESULT=FAIL(no-env-base)"; exit 1; }
set -a
. "$ENVF"
OVR=""
if [ -f "$BASE/ghost_env.final.sh" ]; then . "$BASE/ghost_env.final.sh"; OVR="+final"; fi
if [ -f "$BASE/ghost_env.override" ]; then . "$BASE/ghost_env.override"; OVR="${OVR}+override"; fi
KS_SLIDE="$S"; KS_LOG="$LOG"; KS_MNTDIR="$MNT"; RD_DIR="$BASE"
set +a
echo "[chain] env: base$OVR"
chmod 666 "$LOG" 2>/dev/null
GHOST_BIN=${GHOST_BIN:-ghostlock_v5.82}
case "$GHOST_BIN" in */*) echo "CHAIN-RESULT=FAIL(bad-ghost-bin)"; exit 1;; esac
[ -x "$BASE/$GHOST_BIN" ] || { echo "CHAIN-RESULT=FAIL(no-ghost-bin:$GHOST_BIN)"; exit 1; }
GHOST_MD5=$(md5sum "$BASE/$GHOST_BIN" 2>/dev/null | cut -d' ' -f1)
echo "[chain] ghost_bin=$GHOST_BIN ghost_md5=${GHOST_MD5:-?}"

TRACEPID=""
if [ "${AB_TRACE:-0}" = "1" ]; then
  (
    j=0
    while [ "$j" -lt 180 ]; do
      printf '%s %s\n' "$(cut -d. -f1 /proc/uptime 2>/dev/null)" "$(tail -1 "$LOG" 2>/dev/null)"
      j=$((j+1)); sleep 0.5
    done
  ) > "$RUNDIR/selc_time_$TS.txt" 2>&1 < /dev/null &
  TRACEPID=$!
fi

GOREDIR=/dev/null
[ "${AB_GHOST_OUT:-0}" = "1" ] && GOREDIR="$RUNDIR/ghost_out_$TS.log"
(
  "$BASE/$GHOST_BIN" 0xFFFFFFE000000000 0xFFFFFFF000000000
) > "$GOREDIR" 2>&1 &

i=0
while [ "$i" -lt 90 ]; do
  grep -aq 'daemon spawn' "$LOG" 2>/dev/null && break
  if [ "$i" -ge 20 ] && ! pidof "$GHOST_BIN" >/dev/null 2>&1; then
    echo "[chain] ghostlock exited without daemon"; break
  fi
  i=$((i+1)); sleep 1
done
if ! grep -aq 'daemon spawn' "$LOG" 2>/dev/null; then
  echo "CHAIN-RESULT=FAIL(no-daemon)"
  echo "-- log tail:"; tail -6 "$LOG" 2>/dev/null
  exit 1
fi
DPID=$(grep -a 'daemon spawn' "$LOG" | sed -n 's/.*daemon spawn pid=\([0-9]*\).*/\1/p' | tail -1)
echo "[chain] daemon spawn pid=$DPID"

# start shx srv through the root daemon (rd.req)
printf '( %s/shx srv > %s 2>&1 & )\n' "$BASE" "$SHXLOG" > "$MNT/rd.req.tmp"
mv "$MNT/rd.req.tmp" "$MNT/rd.req"

# wait until the socket actually accepts (poll with a real client)
ok=0; i=0
while [ "$i" -lt 60 ]; do
  if "$BASE/shx" cli -c true >/dev/null 2>&1; then ok=1; break; fi
  i=$((i+1)); sleep 1
done
SHXP=$(ps -A 2>/dev/null | awk '$9=="shx"{print $2}' | head -1)
echo "[chain] shx ready=$ok pid=${SHXP:-none} (wait ${i}s)"
if [ "$ok" != "1" ]; then
  echo "CHAIN-RESULT=FAIL(no-shx) daemon=$DPID"
  tail -3 "$SHXLOG" 2>/dev/null
  exit 1
fi

# install the renamed shx client; no /product/bin overlay / self-mounted su anymore
cp "$BASE/su_ns" /data/local/tmp/su_ns 2>/dev/null; chmod 755 /data/local/tmp/su_ns 2>/dev/null
echo "[chain] su_ns: $(ls -l /data/local/tmp/su_ns 2>&1 | head -1)"

# verify through the socket from this adb-shell context (uid 2000, caps 0)
OUT=$("$BASE/shx" cli -c 'tty; id; echo REPLAY-OK' 2>&1)
echo "$OUT"
OUT2=$(/data/local/tmp/su_ns -c 'id' 2>&1 | head -1)
echo "[chain] su_ns id: $OUT2"
case "$OUT" in
  *"uid=0(root)"*"REPLAY-OK"*)
    case "$OUT2" in *"uid=0(root)"*) : ;;
      *) echo "CHAIN-RESULT=FAIL(su_ns) daemon=$DPID shx=$SHXP log=$LOG"; exit 1;; esac;;
  *) echo "CHAIN-RESULT=FAIL(verify) daemon=$DPID shx=$SHXP log=$LOG"; exit 1;;
esac

LFAIL() { echo "CHAIN-RESULT=FAIL(late-$1) daemon=$DPID shx=$SHXP log=$LOG"; exit 1; }

# A/B: stop sampler; optional post-root / pre-late misc validator (permissive, root via su_ns)
[ -n "${TRACEPID:-}" ] && kill "$TRACEPID" 2>/dev/null || true
if [ "${AB_MISC_M1:-0}" = "1" ] && [ -f "$BASE/misc_check.sh" ]; then
  echo "[ab] M1 misc check (post-root/pre-late)..."
  M1=$(/data/local/tmp/su_ns -c "sh $BASE/misc_check.sh --mode m1" 2>&1)
  echo "$M1" | tail -25
  M1RES=$(echo "$M1" | grep -a 'MISC-CHECK=' | tail -1 | sed 's/.*MISC-CHECK=//' | cut -d' ' -f1)
  echo "MISC-CHECK=${M1RES:-FAIL(no-output)}" > "$RUNDIR/ab_m1_$TS.txt" 2>/dev/null
  chmod 644 "$RUNDIR/ab_m1_$TS.txt" 2>/dev/null
  echo "[ab] M1=${M1RES:-FAIL(no-output)}"
  if [ "${M1RES:-FAIL(no-output)}" != "OK" ]; then
    echo "CHAIN-RESULT=FAIL(root-unsafe) m1=${M1RES:-FAIL(no-output)} daemon=$DPID shx=$SHXP log=$LOG"
    exit 1
  fi
else
  if [ "${AB_MISC_M1:-0}" = "1" ]; then
    echo "MISC-CHECK=FAIL(no-script)" > "$RUNDIR/ab_m1_$TS.txt" 2>/dev/null
    echo "[ab] M1=FAIL(no-script)"
    echo "CHAIN-RESULT=FAIL(root-unsafe) m1=FAIL(no-script) daemon=$DPID shx=$SHXP log=$LOG"
    exit 1
  fi
fi

# ---- official APD late-load: single entry apatch_start.sh (clean /data/adb) ----
echo "[late] apatch_start.sh (single entry): clean /data/adb + official apd late-load ..."
LP=$(/data/local/tmp/su_ns -c "sh $BASE/apatch_start.sh" 2>&1)
echo "$LP" | tail -10
echo "$LP" | grep -q 'APATCH-START=OK' || LFAIL apatch-start
[ -e /sys/module/kernelpatch ] || LFAIL no-lkm
cat /data/local/tmp/replay/apatch_start.log >> "$RUNDIR/apatch_start_$TS.log" 2>/dev/null

# su must be resolved through the official /system/bin/su path (LKM getname
# probe hook), NOT through any su file mounted by this chain.
SUPATH=$(command -v su 2>/dev/null)
echo "[late] command -v su -> ${SUPATH:-<none>}"
[ "$SUPATH" = "/system/bin/su" ] || LFAIL su-path

SUOUT=$(su -c 'id; cat /proc/self/attr/current; echo SU-INNER-OK' 2>&1)
echo "$SUOUT" | sed 's/^/[late] su: /'
case "$SUOUT" in
  *"uid=0(root)"*"SU-INNER-OK"*) : ;;
  *) LFAIL su;;
esac
case "$SUOUT" in
  *"u:r:magisk:s0"*) : ;;
  *"u:r:kernel:s0"*) echo "[late] WARN su domain is kernel (magisk translabel unavailable)";;
  *) echo "[late] WARN su domain is not magisk";;
esac
HELLO=$(su -c "$BASE/late/sctool" 2>&1 | tr -d '\r')
echo "[late] supercall: $HELLO"
echo "$HELLO" | grep -q "11581158" || LFAIL supercall

D1=$(su -c "dmesg 2>/dev/null | grep -a 'KernelPatch LKM ready' | tail -1" 2>&1)
echo "[late] $D1"
echo "$D1" | grep -q "KernelPatch LKM ready" || LFAIL lkm-ready
# previous-boot ram console (may be from a crash); readable via root/magisk
LK="$RUNDIR/last_kmsg_$TS.txt"
su -c 'cat /proc/last_kmsg' > "$LK" 2>/dev/null || true
[ -s "$LK" ] && echo "[late] last_kmsg saved: $LK ($(wc -c < "$LK") bytes)"

JBOUT=$(su -c 'test -f /data/adb/ap/jailbreak && echo JAILBREAK-OK; test -d /data/adb/ap && echo APDIR-OK; /data/adb/apd --version' 2>&1)
echo "$JBOUT" | sed 's/^/[late] apd: /'
case "$JBOUT" in *JAILBREAK-OK*) : ;; *) LFAIL jailbreak;; esac
case "$JBOUT" in *APDIR-OK*) : ;; *) LFAIL ap-dir;; esac

# apatch_start.sh installed the official busybox from the manager APK after late-load.
BBOUT=$(su -c 'test -x /data/adb/ap/bin/busybox && echo BUSYBOX-OK' 2>&1)
echo "$BBOUT" | sed 's/^/[late] busybox: /'
echo "$BBOUT" | grep -q BUSYBOX-OK || LFAIL busybox

# APatch module via official apd CLI + boot stages + uid-listener.
rm -f /data/local/tmp/replay/lateprobe.log 2>/dev/null
MI=$(su -c "/data/adb/apd module install $BASE/late/apatchprobe.zip" 2>&1)
echo "$MI" | tail -14 | sed 's/^/[late] module-install: /'
ML=$(su -c "/data/adb/apd module list" 2>&1)
echo "$ML" | grep -q "apatchprobe" || { echo "$ML" | tail -8 | sed 's/^/[late] module-list: /'; LFAIL module-install; }

# stdin from /dev/null: apd's uid-listener (spawned by boot-completed) and
# stage scripts must not inherit the adb-shell stdin socket, or adb shell will
# not return after the chain exits.
su -c "/data/adb/apd post-fs-data" < /dev/null > "$RUNDIR/late_postfs_$TS.log" 2>&1 || true
su -c "/data/adb/apd services" < /dev/null > "$RUNDIR/late_services_$TS.log" 2>&1 || true
su -c "/data/adb/apd boot-completed" < /dev/null > "$RUNDIR/late_boot_$TS.log" 2>&1 || true

i=0
while [ "$i" -lt 40 ]; do
  if [ -f /data/local/tmp/replay/lateprobe.log ]; then
    got=1
    for st in post-fs-data post-mount service boot-completed; do
      grep -q "^stage=$st " /data/local/tmp/replay/lateprobe.log 2>/dev/null || got=0
    done
    [ "$got" = "1" ] && break
  fi
  i=$((i + 1)); sleep 1
done
if [ -f /data/local/tmp/replay/lateprobe.log ]; then
  echo "[late] module markers:"
  sed 's/^/[late]  /' /data/local/tmp/replay/lateprobe.log
fi
got=1
for st in post-fs-data post-mount service boot-completed; do
  grep -q "^stage=$st " /data/local/tmp/replay/lateprobe.log 2>/dev/null || got=0
done
[ "$got" = "1" ] || LFAIL module-stage
grep -q "late=1" /data/local/tmp/replay/lateprobe.log 2>/dev/null || LFAIL module-late-env
grep -q "mod=apatchprobe" /data/local/tmp/replay/lateprobe.log 2>/dev/null || LFAIL module-id-env

i=0; apdok=0
while [ "$i" -lt 20 ]; do
  if su -c 'for p in $(pidof apd 2>/dev/null); do tr "\0" " " < /proc/$p/cmdline 2>/dev/null; echo; done' 2>/dev/null | grep -q "uid-listener"; then
    apdok=1; break
  fi
  i=$((i + 1)); sleep 1
done
if [ "$apdok" != "1" ]; then
  su -c 'ps -A 2>/dev/null | grep -E "apd|uid-listener"' 2>&1 | tail -5 | sed 's/^/[late] ps: /'
  LFAIL apd-listener
fi
APDL=$(su -c 'test -d /data/adb/ap/log && echo LOGDIR-OK; ls /data/adb/ap 2>/dev/null' 2>&1)
echo "$APDL" | sed 's/^/[late] ap: /'

# Start the manager once the APatch stages/module are done (uid2000 shell):
# a fresh instance with su_path=/system/bin/su + busybox + apd stages ready has
# a working libsu root service, so the superuser page loads first try.
am force-stop me.bmax.apatch >/dev/null 2>&1 || true
am start -n me.bmax.apatch/.ui.MainActivity >/dev/null 2>&1 || true
i=0; mg=0
while [ "$i" -lt 15 ]; do
  if pidof me.bmax.apatch >/dev/null 2>&1; then mg=1; break; fi
  i=$((i + 1)); sleep 1
done
echo "[late] manager start: pid=$(pidof me.bmax.apatch 2>/dev/null | head -1) ok=$mg"
[ "$mg" = "1" ] || LFAIL manager

# manager/APD connection evidence (captured for stats diagnostics)
APDPS=$(su -c 'for p in $(pidof apd 2>/dev/null); do tr "\0" " " < /proc/$p/cmdline 2>/dev/null; echo; done' 2>&1 | tr '\n' ';')
echo "[late] apd procs: $APDPS"
sleep 4
PSM=$(ps -A 2>/dev/null | grep -E 'me.bmax.apatch|app_process' | grep -v grep | head -8)
echo "$PSM" | sed 's/^/[late] ps: /'
MLOG=$(logcat -d 2>/dev/null | grep -aE 'SuperUserVM|Unable to connect|RootServices|libsu|me.bmax.apatch.*(FATAL|Exception)|APatchD' | tail -30)
echo "$MLOG" | sed 's/^/[late] manager-log: /'
APDLOG="$RUNDIR/apd_logs_$TS.txt"
{
  echo "== apd logs $TS $(date)"
  su -c 'ls -la /data/adb/ap/log 2>&1'
  su -c 'tail -300 /data/adb/ap/log/logcat.log 2>/dev/null'
  su -c 'tail -200 /data/adb/ap/log/dmesg.log 2>/dev/null'
  echo "== dmesg kernelpatch/module"
  su -c "dmesg 2>/dev/null | grep -aE 'kernelpatch|KernelPatch|module_layout|init_module'" 2>/dev/null | tail -40
  echo "== logcat APatchD"
  su -c 'logcat -d -s APatchD 2>/dev/null' 2>/dev/null | tail -120
  echo "== package_config"
  su -c 'cat /data/adb/ap/package_config 2>/dev/null'
} > "$APDLOG" 2>&1
chmod 666 "$APDLOG" 2>/dev/null
echo "[late] apd log tails: $APDLOG ($(wc -c < "$APDLOG") bytes)"

echo "[late] LATE-LOAD=OK"
echo "[late] SU=OK"
echo "[late] MODULE=OK"
echo "[late] APD=OK"

TRACE=$RUNDIR/trace_$TS.txt
{
  echo "== trace $TS $(date)"
  echo "slide=$S"
  grep -aE "ION-PTR|ION-ADD|REBUILD2|LINKCHK|UNLINKF fakechk|UNLINKF SKIP|WTEST|mlsave3" "$LOG" 2>/dev/null | tail -24
  echo "-- proc/misc"
  cat /proc/misc 2>/dev/null | head -40
  echo "-- enforce=$(getenforce 2>/dev/null) uptime=$(cut -d' ' -f1 /proc/uptime 2>/dev/null)"
  echo "-- late: module markers"
  cat /data/local/tmp/replay/lateprobe.log 2>/dev/null
} > "$TRACE" 2>&1
echo "[chain] trace=$TRACE"
UP1=$(cut -d. -f1 /proc/uptime 2>/dev/null)
echo "[chain] end uptime=${UP1}s (start boot_id=$BID0 uptime=${UP0}s; boot_id may change after ghostlock on this device)"
echo "CHAIN-RESULT=OK daemon=$DPID shx=$SHXP su_ns=ok late_load=ok su=ok module=ok apd=ok log=$LOG"
exit 0
