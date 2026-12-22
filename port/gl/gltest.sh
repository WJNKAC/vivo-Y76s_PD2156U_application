#!/bin/bash
# gltest.sh — 主机侧反复验证 ghostlock 完整链（每次自动取真实 slide）
#
# 用法：
#   ./gltest.sh            # 等设备 → 关 SELinux → 取 dmesg 真值 → 跑 cred
#   ./gltest.sh --push     # 先推送最新二进制
#   ./gltest.sh --keep     # 跑完不关 SELinux 恢复（默认也不恢复，保持 Permissive 便于下次）
#
# 判据（脚本会自己打印）：
#   ★★★ 命中 + uid=0(root) + CapEff=00000000102d30ff
set -u

DEV_DIR=/data/local/tmp/oppo_a5_root
BIN_LOCAL="$(cd "$(dirname "$0")" && pwd)/build/ghostlock"

say() { printf '%s\n' "$*"; }

wait_dev() {
    for _ in $(seq 1 30); do
        adb devices 2>/dev/null | grep -q "device$" && return 0
        sleep 5
    done
    say "!! 设备 150s 未就绪"; return 1
}

wait_dev || exit 1

if [ "${1:-}" = "--push" ]; then
    adb push "$BIN_LOCAL" "$DEV_DIR/bin/ghostlock" >/dev/null || { say "!! push 失败"; exit 1; }
    adb shell "chmod 755 $DEV_DIR/bin/ghostlock"
    L=$(md5sum "$BIN_LOCAL" | cut -d' ' -f1)
    R=$(adb shell "md5sum $DEV_DIR/bin/ghostlock" | cut -d' ' -f1 | tr -d '\r')
    say "== push md5  本地=$L  设备=$R"
    [ "$L" = "$R" ] || { say "!! md5 不一致（push 没生效）"; exit 1; }
fi

say "== 关 SELinux（顺带验证写原语）"
adb shell "cd $DEV_DIR && timeout 150 sh 00.selinux-set.sh 2>&1 | tail -3"
ENF=$(adb shell getenforce | tr -d '\r')
say "== getenforce=$ENF"
[ "$ENF" = "Permissive" ] || { say "!! 不是 Permissive，继续也行但可能 EPERM"; }

say "== 取 dmesg 真值算 slide"
TEXT=$(adb shell "dmesg 2>/dev/null | grep -m1 '\.text' | sed 's/.*\.text : 0x\\([0-9a-f]*\\).*/\\1/'" | tr -d '\r')
say "   .text=0x$TEXT"
SLIDE=$(python3 -c "
t=int('$TEXT',16) if '$TEXT' else 0
low=t & 0xffffffff
s=(low-0x80000) & 0xffffffff
print(f'0x{s:08x}')
")
say "   slide=$SLIDE"
case "$SLIDE" in
    0x00000000) say "!! slide 解析失败"; exit 1 ;;
esac

say "== 跑完整链（timeout 200）"
adb shell "cd $DEV_DIR/bin && rm -f gl.log && timeout 200 ./ghostlock cred $SLIDE -- /system/bin/sh -c 'id; grep -E \"^(Uid|CapEff):\" /proc/self/status'" 2>&1 | tail -18

say ""
say "== 设备状态"
adb shell "echo \"uptime=\$(cut -d' ' -f1 /proc/uptime) enforce=\$(getenforce)\"" 2>/dev/null || say "   （设备已重启 = 本轮 panic）"
