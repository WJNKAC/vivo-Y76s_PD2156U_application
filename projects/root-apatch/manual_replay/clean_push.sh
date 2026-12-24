#!/bin/sh
# clean_push.sh —— root-apatch 重放（主机侧）：清理设备 + push 链与 APD 资产。
#   pack/                根链（pslide3/ghostlock/shx/su_ns/rd_daemon2.sh）+ run_chain.sh + persist_chain.sh + apatch_start.sh（无自建 su）
#   ../src/late_load/    测试模块源码（module/）与 sctool 源码（sctool.c）
#   ../work/build/       kernelpatch.ko（4.14 CONFIG_KP_414_COMPAT=y，由 work/scripts 生成；不入库）
#   设备 APK             从已安装 *官方* APatch 管理器 APK 取 libapd.so / libbusybox.so
# 用法： ./clean_push.sh
# 之后： ./run.sh（自动 重启→push→链→校验），或手动：
#        adb -s <SERIAL> shell "sh /data/local/tmp/replay/pack/run_chain.sh < /dev/null"
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
HERE=$(cd "$(dirname "$0")" && pwd)
PACK="$HERE/pack"
SRC="$HERE/../src/late_load"
KO="$HERE/../work/build/kernelpatch.ko"
DST=/data/local/tmp/replay
# pack 默认自动加载 ghost_env.final.sh（当前 v5.82 基线）；可选 ENV_FILE=work/tools/env/*.sh
# （或 work/ab/*.env）→ push 为 pack/ghost_env.override，仅调试/A-B 使用。
ENV_FILE=${ENV_FILE:-}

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

# ---- late-load 资产：APD/busybox 取自设备上已安装的官方 APatch APK ----
echo "[*] prepare APD / busybox / kernelpatch.ko / test module / sctool ..."
LATE="$DST/pack/late"
"$ADB" -s "$SERIAL" shell "mkdir -p $LATE"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' 0
command -v unzip >/dev/null 2>&1 || { echo "[!] host unzip missing"; exit 1; }
command -v python3 >/dev/null 2>&1 || { echo "[!] host python3 missing"; exit 1; }
APK=$("$ADB" -s "$SERIAL" shell pm path me.bmax.apatch 2>/dev/null | sed 's/^package://' | tr -d '\r' | head -1)
[ -n "$APK" ] || { echo "[!] APatch manager (me.bmax.apatch) not installed"; exit 1; }
"$ADB" -s "$SERIAL" pull "$APK" "$TMP/base.apk" >/dev/null 2>&1 || true
if [ -s "$TMP/base.apk" ]; then
  unzip -p "$TMP/base.apk" lib/arm64-v8a/libapd.so > "$TMP/apd" 2>/dev/null || true
  unzip -p "$TMP/base.apk" lib/arm64-v8a/libbusybox.so > "$TMP/busybox" 2>/dev/null || true
fi
APKDIR=$(dirname "$APK")
if [ ! -s "$TMP/apd" ]; then "$ADB" -s "$SERIAL" pull "$APKDIR/lib/arm64/libapd.so" "$TMP/apd" >/dev/null 2>&1 || true; fi
if [ ! -s "$TMP/busybox" ]; then "$ADB" -s "$SERIAL" pull "$APKDIR/lib/arm64/libbusybox.so" "$TMP/busybox" >/dev/null 2>&1 || true; fi
[ -s "$TMP/apd" ] || { echo "[!] cannot extract libapd.so from $APK"; exit 1; }
[ -s "$TMP/busybox" ] || { echo "[!] cannot extract libbusybox.so from $APK"; exit 1; }
[ -f "$KO" ] || { echo "[!] missing $KO (build kernelpatch.ko first)"; exit 1; }
[ -d "$SRC/module" ] || { echo "[!] missing $SRC/module"; exit 1; }
[ -x "$PACK/sctool" ] || { echo "[!] missing $PACK/sctool"; exit 1; }
KO_MD5=$(md5sum "$KO" | cut -d' ' -f1)
KO_SHA=$(sha256sum "$KO" | cut -d' ' -f1)
KO_SIZE=$(stat -c %s "$KO")
python3 - "$SRC/module" "$TMP/apatchprobe.zip" <<'PYZIP'
import os, sys, zipfile
src, dst = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED) as z:
    for n in sorted(os.listdir(src)):
        p = os.path.join(src, n)
        if not os.path.isfile(p):
            continue
        zi = zipfile.ZipInfo(n)
        zi.external_attr = (0o100755 if n.endswith(".sh") else 0o100644) << 16
        with open(p, "rb") as f:
            z.writestr(zi, f.read())
PYZIP
"$ADB" -s "$SERIAL" push "$TMP/apd" "$LATE/apd" >/dev/null 2>&1
"$ADB" -s "$SERIAL" push "$TMP/busybox" "$LATE/busybox" >/dev/null 2>&1
# ghostlock 的 rd_daemon 由 $BASE/busybox 启动；pack 不再带 su，但仍需要 busybox。
# 从官方 APatch APK 提取的 busybox 同时放到设备侧 pack/busybox（不入库）。
"$ADB" -s "$SERIAL" push "$TMP/busybox" "$DST/pack/busybox" >/dev/null 2>&1
"$ADB" -s "$SERIAL" push "$TMP/apatchprobe.zip" "$LATE/apatchprobe.zip" >/dev/null 2>&1
"$ADB" -s "$SERIAL" push "$KO" "$LATE/kernelpatch.ko" >/dev/null 2>&1
"$ADB" -s "$SERIAL" push "$PACK/sctool" "$LATE/sctool" >/dev/null 2>&1
"$ADB" -s "$SERIAL" shell "chmod 755 $LATE/apd $LATE/busybox $DST/pack/busybox $LATE/sctool; chmod 644 $LATE/kernelpatch.ko $LATE/apatchprobe.zip"
{
  echo "ts=$(date '+%F %T')"
  echo "ko_md5=$KO_MD5"
  echo "ko_sha256=$KO_SHA"
  echo "ko_size=$KO_SIZE"
  echo "apd_md5=$(md5sum "$TMP/apd" | cut -d' ' -f1)"
  echo "apd_sha256=$(sha256sum "$TMP/apd" | cut -d' ' -f1)"
  echo "busybox_sha256=$(sha256sum "$TMP/busybox" | cut -d' ' -f1)"
  echo "apk=$APK"
} > "$TMP/push_info.txt"
"$ADB" -s "$SERIAL" push "$TMP/push_info.txt" "$DST/push_info.txt" >/dev/null 2>&1
DEV_KO_MD5=$("$ADB" -s "$SERIAL" shell "md5sum $LATE/kernelpatch.ko 2>/dev/null" | cut -d' ' -f1 | tr -d '\r')
echo "[*] apk=$APK"
echo "[*] apd_md5=$(md5sum "$TMP/apd" | cut -d' ' -f1) apd_sha256=$(sha256sum "$TMP/apd" | cut -d' ' -f1)"
echo "[*] busybox sha256=$(sha256sum "$TMP/busybox" | cut -d' ' -f1)"
echo "[*] ko_md5=$KO_MD5 ko_sha256=$KO_SHA ko_size=$KO_SIZE"
if [ "$DEV_KO_MD5" = "$KO_MD5" ]; then echo "[*] ko md5 verified on device: $DEV_KO_MD5"; else echo "[!] ko md5 MISMATCH device=${DEV_KO_MD5:-?} host=$KO_MD5"; fi
echo "[*] push_info -> $DST/push_info.txt"

if [ -n "${ENV_FILE:-}" ] && [ -f "$ENV_FILE" ]; then
	"$ADB" -s "$SERIAL" push "$ENV_FILE" "$DST/pack/ghost_env.override" >/dev/null 2>&1
	echo "[*] env override: $(basename "$ENV_FILE") -> $DST/pack/ghost_env.override"
elif [ -n "${ENV_FILE:-}" ]; then
	echo "[!] ENV_FILE not found: $ENV_FILE"
fi

echo "[*] ready"
echo "[*] next: $ADB -s $SERIAL shell \"sh $DST/pack/run_chain.sh < /dev/null\"   (or sh work/run.sh)"
