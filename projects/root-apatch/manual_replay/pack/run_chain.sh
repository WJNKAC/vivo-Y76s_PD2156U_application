#!/system/bin/sh
# run_chain.sh —— 人工重放：设备内「按链自动执行」
#   用法（adb shell 里）： sh /data/local/tmp/replay/pack/run_chain.sh
#   链路：pslide3 取 slide → ghostlock_v5.73(S0+KS_PROD) → 等 daemon spawn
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

echo "== CHAIN START $(date) log=$LOG mnt=$MNT"
rm -rf "$MNT" "$SHXLOG" 2>/dev/null
mkdir -p "$RUNDIR" 2>/dev/null

S=$("$PSL" 2>&1 | sed -n 's/.*best=\([0-9a-fA-Fx]*\).*/\1/p' | head -1)
if [ -z "$S" ]; then echo "CHAIN-RESULT=FAIL(no-slide)"; exit 1; fi
# slide=0 是有效结果（采样 IP == 编译地址），但 ghostlock 对 sl==0 会 KASLR-UNRESOLVED-ABORT
if [ "$S" = "0" ] || [ "$S" = "0x0" ]; then echo "CHAIN-RESULT=RETRY(slide-zero)"; exit 2; fi
echo "[chain] slide=$S"

(
  KS_LIVE=1 KS_PARK=1 KS_NOMO=1 KS_SLIDE="$S" KS_CREDSTAMP=1 KS_CRED=1 KS_COMM=ghostloc \
  KS_MISC1=1 KS_NOCREDOVR=1 KS_NOHEAL1=1 KS_RESTORE=1 KS_SNAP=1 KS_FDS=1 KS_EARLYSELF=1 \
  KS_TRAPFIRST=1 KS_FIN_MIN=1 KS_PERM=1 KS_EARLYBR=1 KS_WSTAMP=1 KS_YIELD=1 KS_FASTYIELD=1 \
  KS_NOSLEEP=1 KS_NOPRINT=1 KS_EARLYFOPS2=1 KS_EARLYMEM=1 KS_SCHED_SELF=1 KS_SCHED_NORMAL=1 \
  KS_IP4STAMP=1 KS_COFF=0x70 KS_WOFF=0x70 KS_V3=1 KS_PRESTAMP=1 KS_PRESTAMP2=1 \
  KS_T_OPEN_SIMPLE=1 KS_PSTAMP_OFF=0x48 KS_NOPAUSED=1 KS_EARLYHEAL=1 KS_QUIET=1 KS_TEXTREAD=1 \
  KS_G1STAMP=1 KS_NOATTR=1 KS_NOSTATUS=1 KS_NOWRITES=1 KS_NOOOPSPANIC=1 KS_APATCH=1 \
  KS_APSKIP=01239: KS_FLUSH0=1 KS_PARK_AFTER_EVIDENCE=1 KS_FOPNULL=1 KS_RL_LIGHT=1 \
  KS_HEAL_NOSNAP=1 KS_NOSIDW=1 KS_MLSAVE=1 KS_MLRESTORE_EARLY=1 KS_PREFORK=1 KS_SKIP_LKM=1 \
  KS_EUIDONLY=1 KS_NOELECT=1 KS_MLSAVE3=1 KS_UNLINKF=1 KS_REBUILD2=1 KS_ADD_ION=1 KS_WALKORIG=1 KS_WRITETEST=1 KS_INSTALL=1 \
  KS_MNTTEST=1 KS_MNTDIR="$MNT" KS_PROD=1 RD_DIR="$BASE" KS_DAEMON=1 KS_FORKCAP=1 \
  KS_FOPNULL_PREINSTALL=1 KS_LOGSYNC=1 KS_LONGSTAMP=1 KS_RETRYSTAMP=1 KS_LOG="$LOG" \
  "$BASE/ghostlock_v5.73" 0xFFFFFFE000000000 0xFFFFFFF000000000
) >/dev/null 2>&1 &

i=0
while [ "$i" -lt 90 ]; do
  grep -aq 'daemon spawn' "$LOG" 2>/dev/null && break
  if [ "$i" -ge 20 ] && ! pidof ghostlock_v5.73 >/dev/null 2>&1; then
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

# install the renamed client as su_ns into the /product/bin overlay (+ /data/local/tmp)
cp "$BASE/su_ns" /product/bin/su_ns 2>/dev/null && chmod 755 /product/bin/su_ns 2>/dev/null
cp "$BASE/su_ns" /data/local/tmp/su_ns 2>/dev/null; chmod 755 /data/local/tmp/su_ns 2>/dev/null
echo "[chain] su_ns: $(ls -l /product/bin/su_ns 2>&1 | head -1)"

# verify through the socket from this adb-shell context (uid 2000, caps 0)
OUT=$("$BASE/shx" cli -c 'tty; id; echo REPLAY-OK' 2>&1)
echo "$OUT"
OUT2=$(/product/bin/su_ns -c 'id' 2>&1 | head -1)
echo "[chain] su_ns id: $OUT2"
case "$OUT" in
  *"uid=0(root)"*"REPLAY-OK"*)
    case "$OUT2" in *"uid=0(root)"*) : ;;
      *) echo "CHAIN-RESULT=FAIL(su_ns) daemon=$DPID shx=$SHXP log=$LOG"; exit 1;; esac;;
  *) echo "CHAIN-RESULT=FAIL(verify) daemon=$DPID shx=$SHXP log=$LOG"; exit 1;;
esac

LFAIL() { echo "CHAIN-RESULT=FAIL(late-$1) daemon=$DPID shx=$SHXP log=$LOG"; exit 1; }

# ---- official APD late-load (no kmload) ----
echo "[late] late_prepare: clean /data/adb + official apd late-load ..."
LP=$(/product/bin/su_ns -c "sh $BASE/late_prepare.sh" 2>&1)
echo "$LP" | tail -10
echo "$LP" | grep -q 'LATE-PREP=OK' || LFAIL prepare
[ -e /sys/module/kernelpatch ] || LFAIL no-lkm
cat /data/local/tmp/replay/late_prepare.log >> "$RUNDIR/late_prepare_$TS.log" 2>/dev/null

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

JBOUT=$(su -c 'test -f /data/adb/ap/jailbreak && echo JAILBREAK-OK; test -d /data/adb/ap && echo APDIR-OK; /data/adb/apd --version' 2>&1)
echo "$JBOUT" | sed 's/^/[late] apd: /'
case "$JBOUT" in *JAILBREAK-OK*) : ;; *) LFAIL jailbreak;; esac
case "$JBOUT" in *APDIR-OK*) : ;; *) LFAIL ap-dir;; esac

# Official busybox from the manager APK (needed for apd module install/stages).
# Installed only after late-load; /data/adb/ap itself is created by APD.
BBOUT=$(su -c "if [ ! -x /data/adb/ap/bin/busybox ]; then mkdir -p /data/adb/ap/bin; cp -f $BASE/late/busybox /data/adb/ap/bin/busybox; chmod 755 /data/adb/ap/bin/busybox; ln -sf /data/adb/apd /data/adb/ap/bin/apd; ln -sf /data/adb/apd /data/adb/ap/bin/magiskpolicy; ln -sf /data/adb/apd /data/adb/ap/bin/resetprop; fi; test -x /data/adb/ap/bin/busybox && echo BUSYBOX-OK" 2>&1)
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

# late-load was given a dummy manager package so it does not start the manager
# before su_path is /system/bin/su.  Start it now: this first instance sees a
# complete /data/adb environment (su path, busybox, module stages) and its
# libsu root service starts cleanly, so the superuser page loads first try.
am force-stop me.bmax.apatch >/dev/null 2>&1 || true
am start -n me.bmax.apatch/.ui.MainActivity >/dev/null 2>&1 || true
i=0; mgrok=0
while [ "$i" -lt 15 ]; do
  if pidof me.bmax.apatch >/dev/null 2>&1; then mgrok=1; break; fi
  i=$((i + 1)); sleep 1
done
echo "[late] manager start: pid=$(pidof me.bmax.apatch 2>/dev/null | head -1) ok=$mgrok"
[ "$mgrok" = "1" ] || echo "[late] WARN manager did not start"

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
echo "CHAIN-RESULT=OK daemon=$DPID shx=$SHXP su_ns=ok late_load=ok su=ok module=ok apd=ok log=$LOG"
exit 0
