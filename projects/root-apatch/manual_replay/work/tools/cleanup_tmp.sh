#!/bin/sh
# cleanup_tmp.sh —— 清掉 /data/local/tmp 下 root 产生的测试临时目录/文件，
# 并把 replay 日志设为可读写；不删除 replay/pack 和已归档结果。
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}

sh_clean() {
  "$ADB" -s "$SERIAL" shell '
    rm -rf /data/local/tmp/del_me /data/local/tmp/prod-* \
           /data/local/tmp/rd-upper /data/local/tmp/rd-work \
           /data/local/tmp/rdbusy /data/local/tmp/rd_result.txt \
           /data/local/tmp/forkcap.txt /data/local/tmp/child_alive \
           /data/local/tmp/cs_dbg.log /data/local/tmp/ghchild_alive \
           /data/local/tmp/replay/mnt_* 2>/dev/null
    chmod 666 /data/local/tmp/replay/*.log /data/local/tmp/replay/*/*.log 2>/dev/null
    true' 2>/dev/null
}

sh_clean

if "$ADB" -s "$SERIAL" shell 'su -c id' 2>/dev/null | grep -q 'uid=0(root)'; then
  "$ADB" -s "$SERIAL" shell 'su -c "
    rm -rf /data/local/tmp/del_me /data/local/tmp/prod-* \
           /data/local/tmp/rd-upper /data/local/tmp/rd-work \
           /data/local/tmp/rdbusy /data/local/tmp/rd_result.txt \
           /data/local/tmp/forkcap.txt /data/local/tmp/child_alive \
           /data/local/tmp/cs_dbg.log /data/local/tmp/ghchild_alive \
           /data/local/tmp/replay/mnt_* 2>/dev/null
    chmod -R a+rwX /data/local/tmp/replay 2>/dev/null
    chmod 666 /data/local/tmp/replay/*.log /data/local/tmp/replay/*/*.log 2>/dev/null
    echo CLEANED"' 2>/dev/null
fi
