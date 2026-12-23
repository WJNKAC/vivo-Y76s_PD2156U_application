#!/system/bin/sh
echo "stage=boot-completed late=${APATCH_LATE_LOAD:-0} mod=${AP_MODULE:-none} uid=$(id -u 2>/dev/null) ctx=$(cat /proc/self/attr/current 2>/dev/null)" >> /data/local/tmp/replay/lateprobe.log
