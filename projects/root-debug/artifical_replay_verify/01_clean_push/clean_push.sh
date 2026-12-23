#!/bin/sh
# clean_push.sh —— 人工重放测试：主机侧「清理 + push」
# 用法： ./01_clean_push/clean_push.sh
# 之后： adb -s <SERIAL> shell "sh /data/local/tmp/replay/pack/run_chain.sh"
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
HERE=$(cd "$(dirname "$0")/.." && pwd)
PACK="$HERE/pack"
DST=/data/local/tmp/replay

"$ADB" -s "$SERIAL" wait-for-device 2>/dev/null || { echo "[!] no device"; exit 1; }

# 等 boot_completed
i=0; bc=""
while [ "$i" -lt 40 ]; do
  bc=$("$ADB" -s "$SERIAL" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r\n')
  [ "$bc" = "1" ] && break
  i=$((i+1)); sleep 3
done
[ "$bc" = "1" ] || { echo "[!] boot_completed != 1"; exit 1; }

# 等设备稳定：uptime >= 60s（首次重放时 ~30s 就起链曾在 install: mounting... 处掉电重启，60s 后未复现）
i=0; up=0
while [ "$i" -lt 40 ]; do
  up=$("$ADB" -s "$SERIAL" shell "cut -d. -f1 /proc/uptime" 2>/dev/null | tr -d '\r\n')
  case "$up" in ''|*[!0-9]*) up=0;; esac
  [ "$up" -ge 60 ] && break
  i=$((i+1)); sleep 3
done
echo "[*] uptime=${up}s (settle >=60s)"

echo "[*] clean device state (fresh-boot replay) ..."
"$ADB" -s "$SERIAL" shell "rm -rf $DST /data/local/tmp/mnt* /data/local/tmp/rd-upper /data/local/tmp/prod-* /data/local/tmp/selc*.log /data/local/tmp/ctx.log /data/local/tmp/su_ns /data/local/tmp/shx 2>/dev/null; true"

# 上一轮的 root 拥有文件可能删不掉（Permission denied）→ 改名挪开，确保 $DST 全新
"$ADB" -s "$SERIAL" shell "if [ -e $DST ]; then mv $DST $DST.old.\$\$ 2>/dev/null; fi; rm -rf $DST.old.* 2>/dev/null; true"

echo "[*] push pack -> $DST/pack"
"$ADB" -s "$SERIAL" shell "mkdir -p $DST"
"$ADB" -s "$SERIAL" push "$PACK" "$DST/" 2>&1 | tail -1
"$ADB" -s "$SERIAL" shell "chmod 755 $DST/pack/*"

echo "[*] ready"
echo "[*] next: $ADB -s $SERIAL shell \"sh $DST/pack/run_chain.sh\""
