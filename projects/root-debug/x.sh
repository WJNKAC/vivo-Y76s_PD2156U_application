#!/system/bin/sh
id > /data/local/tmp/xid 2>&1
ls -l /proc/self 2>/dev/null | head -2 >> /data/local/tmp/xid
