#!/system/bin/sh
# rd_daemon.sh — 常驻请求 daemon（不依赖 LKM；由 root 通道启动）
# 协议：shell 侧把请求写进 $RD/rd.req.tmp 再 mv 成 $RD/rd.req（原子提交）；
#       daemon 把 rd.req 改名 rd.run（原子领取）→ sh rd.run → 追加到 $RD/rd.log
#       → 删 rd.run。$RD 是 overlay/bind 挂载点（默认 /data/local/tmp/mnttest）。
RD=${RD:-/data/local/tmp/mnttest}
LOG=$RD/rd.log
mkdir -p "$RD" 2>/dev/null
{
  echo "=== rd_daemon start $(date) up=$(cut -d' ' -f1 /proc/uptime)"
  id; grep -E '^(Uid|CapEff|CapPrm|NoNewPrivs|Seccomp):' /proc/self/status 2>/dev/null
} >> "$LOG" 2>&1
chmod 666 "$LOG" 2>/dev/null
while true; do
  if [ -s "$RD/rd.req" ]; then
    mv "$RD/rd.req" "$RD/rd.run" 2>/dev/null
    if [ -s "$RD/rd.run" ]; then
      (
        echo "### start $(date) up=$(cut -d' ' -f1 /proc/uptime)" >> "$LOG"
        sh "$RD/rd.run" >> "$LOG" 2>&1
        echo "### rc=$? end" >> "$LOG"
        rm -f "$RD/rd.run"
        chmod 666 "$LOG" 2>/dev/null
      ) &
    fi
  fi
  sleep 2
done
