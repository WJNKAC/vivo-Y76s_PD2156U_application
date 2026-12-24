#!/system/bin/sh
# root_payload.sh —— ghostlock 取得 root 后由 rd_daemon 直接执行。
# 不再启动 shx 服务/socket；这里执行 APatch 官方 late-load 脚本。
set -u
BASE=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
: "${RUNDIR:=/data/local/tmp/replay}"
: "${TS:=$(date +%H%M%S)}"
: "${APATCH_MODE:=keep}"
RESULT="$RUNDIR/root_payload.result"

echo "ROOT-PAYLOAD begin date=$(date) uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null)"
echo "ROOT-PAYLOAD base=$BASE rundir=$RUNDIR ts=$TS mode=$APATCH_MODE"

sh "$BASE/apatch_start.sh" "$APATCH_MODE"
rc=$?
echo "ROOT-PAYLOAD apatch_start rc=$rc"
if [ "$rc" = "0" ] && [ -e /sys/module/kernelpatch ]; then
  echo "ROOT-PAYLOAD lkm=OK"
  /system/bin/su -c 'id; cat /proc/self/attr/current' 2>&1 | sed 's/^/ROOT-PAYLOAD su: /'
  echo "ROOT-PAYLOAD=OK" > "$RESULT"
  chmod 666 "$RESULT" 2>/dev/null
  chmod 666 "$RUNDIR/root_payload_$TS.log" 2>/dev/null
  echo "ROOT-PAYLOAD=OK"
else
  echo "ROOT-PAYLOAD=FAIL(apatch rc=$rc lkm=$(ls -d /sys/module/kernelpatch 2>/dev/null | head -1))" > "$RESULT"
  chmod 666 "$RESULT" 2>/dev/null
  chmod 666 "$RUNDIR/root_payload_$TS.log" 2>/dev/null
  echo "ROOT-PAYLOAD=FAIL"
  exit 1
fi
