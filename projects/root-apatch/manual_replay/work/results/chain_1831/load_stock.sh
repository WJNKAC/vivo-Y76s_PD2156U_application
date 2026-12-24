#!/system/bin/sh
while [ ! -f /data/local/tmp/go ]; do sleep 1; done
cat /data/local/tmp/stock.policy > /sys/fs/selinux/load
echo $? > /data/local/tmp/stock_load_rc
sleep 600
