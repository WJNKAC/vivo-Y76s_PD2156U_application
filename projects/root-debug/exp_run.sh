#!/bin/sh
# exp_run.sh — 用户协议：一轮 boot 只做一件实验 → 做完主动重启 → 从持久文件读结果
# 用法：
#   EXP="KS_PERM=1 KS_NOUID=1 KS_INSTALL=1 KS_MNTTEST=1" ./exp_run.sh
# 流程：wait-for-device → push → 跑实验（ghostlock，写 /data/local/tmp/sel.log +
#       /data/local/tmp/rd_result.txt）→ 等 15s → adb reboot（主动）→ 等设备回来 →
#       读 /data/local/tmp/rd_result.txt 和 sel.log 的关键行。
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
HERE=$(cd "$(dirname "$0")" && pwd)
EXP=${EXP:-"KS_PERM=1 KS_NOUID=1 KS_INSTALL=1 KS_MNTTEST=1"}
RESULT=/data/local/tmp/rd_result.txt

"$ADB" -s "$SERIAL" wait-for-device
echo "[*] boot ready; push"
"$ADB" -s "$SERIAL" push "$HERE" /data/local/tmp/ 2>&1 | tail -1
"$ADB" -s "$SERIAL" shell "rm -f /data/local/tmp/sel.log $RESULT"
SLIDE=$("$ADB" -s "$SERIAL" shell "/data/local/tmp/pslide3 2>&1" 2>/dev/null | sed -n 's/.*best=0x\([0-9a-fA-F]*\).*/0x\1/p' | head -1)
if [ -z "$SLIDE" ]; then echo "!! no slide"; exit 1; fi
echo "[*] slide=$SLIDE  EXP=$EXP"
"$ADB" -s "$SERIAL" shell "cd /data/local/tmp/root-debug && KS_LIVE=1 KS_PARK=1 KS_RPT=1 KS_NOMO=1 KS_SLIDE=$SLIDE KS_CREDSTAMP=1 KS_CRED=1 KS_COMM=ghostloc KS_MISC1=1 KS_FIN_MIN=1 $EXP ./ghostlock 0xFFFFFFE000000000 0xFFFFFFF000000000 >/dev/null 2>&1 &"
sleep 90
echo "[*] rebooting (do not reuse the damaged kernel)"
"$ADB" -s "$SERIAL" reboot 2>/dev/null
for i in $(seq 1 90); do
  st=$("$ADB" devices 2>/dev/null | grep "$SERIAL" | awk '{print $2}')
  [ "$st" = "device" ] && break
  sleep 3
done
sleep 5
echo "===== persistent results (from previous boot) ====="
"$ADB" -s "$SERIAL" shell "cat $RESULT 2>/dev/null; echo ---; grep -aE 'FINM install|FINM readlog|FINM KS_NOUID|FINM heal' /data/local/tmp/sel.log 2>/dev/null | tail -12"
