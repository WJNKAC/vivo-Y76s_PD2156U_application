#!/bin/bash
# 读取最新 AEE 转储的异常位置（不需要 last_kmsg 捕获率）
S=${1:-3538956564001EV}
for n in 03 02 01 00; do
  z=$(timeout 15 adb -s $S shell "cat /data/vendor/aee_exp/db.fatal.$n.*/ZZ_INTERNAL 2>/dev/null" 2>/dev/null)
  if [ -n "$z" ]; then
    loc=$(echo "$z" | grep -oE 'KE at [^,]+' | head -1)
    ts=$(echo "$z" | grep -oE '[A-Z][a-z]{2} [A-Z][a-z]{2} +[0-9]+ [0-9:]+ CST [0-9]+' | head -1)
    echo "db.fatal.$n: ${loc:-（无异常位置，可能是 HWT）}  [$ts]"
  fi
done
