#!/bin/sh
# post_chain_traverse.sh —— 链完整跑完后手动触发 misc 列表遍历（调试用）
#   用法（manual_replay 根目录，链已完成且 LKM/APatch 处于 late 后）：
#     SERIAL=3538956564001EV sh work/post_chain_traverse.sh
#   说明：late 后必须用官方 su（magisk 域）；su_ns 是 pre-late 的 shell 域 root，
#   SELinux enforcing 下读 /proc/misc/临时文件会失败（proc-count=0），不代表列表损坏。
set -u
SERIAL=${SERIAL:-3538956564001EV}
ADB=${ADB:-adb}
"$ADB" -s "$SERIAL" shell "su -c 'echo === /proc/misc; cat /proc/misc | wc -l; cat /proc/misc | md5sum; echo === misc_check_m2; sh /data/local/tmp/replay/pack/misc_check.sh --mode m2'"
