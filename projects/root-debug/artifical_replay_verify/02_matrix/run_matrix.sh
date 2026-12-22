#!/bin/sh
# run_matrix.sh — 稳定矩阵：A=连续 N 轮（fresh boot→clean_push→run_chain→验收）；B=每轮验收后主动重启并复验
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
A_ROUNDS=${A_ROUNDS:-5}
B_ROUNDS=${B_ROUNDS:-5}
HERE=$(cd "$(dirname "$0")/.." && pwd)
RES="$HERE/RESULTS_matrix.md"
PACK=/data/local/tmp/replay/pack
say(){ echo "[matrix] $*"; }

wait_boot(){
  "$ADB" -s "$SERIAL" wait-for-device >/dev/null 2>&1
  _wb=0; bc=""
  while [ "$_wb" -lt 40 ]; do
    bc=$("$ADB" -s "$SERIAL" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r\n')
    [ "$bc" = "1" ] && break
    _wb=$((_wb+1)); sleep 3
  done
  [ "$bc" = "1" ]
}

reboot_dev(){
  "$ADB" -s "$SERIAL" reboot >/dev/null 2>&1
  sleep 3
  if timeout 6 "$ADB" -s "$SERIAL" shell true >/dev/null 2>&1; then
    timeout 6 "$ADB" -s "$SERIAL" shell "/product/bin/su_ns -c 'echo b > /proc/sysrq-trigger'" >/dev/null 2>&1
  fi
  wait_boot
}

record(){
  tag=$1; shift
  { echo "## $tag ($(date))"; echo '```'; cat; echo '```'; } >> "$RES"
}

one_round(){
  tag=$1; attempt=1; ok=0; O=""
  while [ "$attempt" -le 2 ]; do
    reboot_dev
    "$HERE/01_clean_push/clean_push.sh" >/dev/null 2>&1
    O=$("$ADB" -s "$SERIAL" shell "sh $PACK/run_chain.sh" 2>&1 | tail -3)
    if echo "$O" | grep -q 'CHAIN-RESULT=OK'; then ok=1; break; fi
    attempt=$((attempt+1)); sleep 3
  done
  C=$("$ADB" -s "$SERIAL" shell "sh $PACK/matrix_check.sh" 2>&1)
  TR=$("$ADB" -s "$SERIAL" shell "ls -t /data/local/tmp/replay/trace_*.txt 2>/dev/null | head -1 | xargs cat 2>/dev/null" 2>&1)
  {
    echo "chain_ok=$ok attempts=$attempt"
    echo "$O"
    echo "$C"
    echo "---- trace ----"
    echo "$TR"
  } | record "$tag"
  say "$tag chain_ok=$ok attempt=$attempt"
}

b_round(){
  tag=$1
  reboot_dev
  C=$("$ADB" -s "$SERIAL" shell 'echo boot=$(getprop sys.boot_completed); echo uptime=$(cut -d" " -f1 /proc/uptime); echo enforce=$(getenforce); echo ss=$(ps -A 2>/dev/null|grep -cE "system_server|systemui"); echo svc=$(service list 2>/dev/null|wc -l); echo crash=$(logcat -d -b crash 2>/dev/null|wc -l)' 2>&1)
  echo "$C" | record "$tag-reboot"
  say "$tag reboot-check done"
}

: > "$RES"
echo "# 稳定矩阵结果（$(date)）" >> "$RES"
echo "基线: ghostlock_v5.60 (KS_ADD_ION=1, KS_REBUILD2=1, KS_UNLINKF=1->fake-guard, KS_WRITETEST=1)" >> "$RES"

say "A_ROUNDS=$A_ROUNDS B_ROUNDS=$B_ROUNDS"
ai=1
while [ "$ai" -le "$A_ROUNDS" ]; do one_round "A$ai"; ai=$((ai+1)); done
bi=1
while [ "$bi" -le "$B_ROUNDS" ]; do b_round "B$bi"; bi=$((bi+1)); done
say "matrix done"
