#!/bin/bash
# crash_report.sh — 自动提取 Y76s 最近一次崩溃现场
S=${S:-3538956564001EV}
for d in $(adb -s $S shell "ls -d /data/debuglogger/mobilelog/APLog_* 2>/dev/null" | tr -d '\r' | tail -6 | tac); do
  hits=$(adb -s $S shell "grep -ac 'Unable to handle\|Internal error' $d/last_kmsg 2>/dev/null" | tr -d '\r')
  if [ "$hits" != "0" ] && [ -n "$hits" ]; then
    echo "=== $d (hits=$hits)"
    adb -s $S shell "grep -aE 'Comm:|Unable to handle|Internal error|pc :|lr :|sp :|x[0-9]+ :|Call trace|Kernel Offset|PHYS_OFFSET' $d/last_kmsg 2>/dev/null | sed -n '1,40p'"
    exit 0
  fi
done
echo "no crash found in recent 6 APLogs"
