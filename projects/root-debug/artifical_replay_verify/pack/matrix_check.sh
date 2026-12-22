#!/system/bin/sh
# matrix_check.sh — 每轮验收的 key=value 输出（含延迟退出检测）
P=/data/local/tmp/replay/pack
echo "uptime=$(cut -d' ' -f1 /proc/uptime 2>/dev/null)"
echo "enforce=$(getenforce 2>/dev/null)"
echo "misc_count=$(cat /proc/misc 2>/dev/null | wc -l)"
echo "misc_ashmem=$(cat /proc/misc 2>/dev/null | grep -c '107 ashmem')"
echo "misc_ion=$(cat /proc/misc 2>/dev/null | grep -c '127 ion')"
echo "misc_mali=$(cat /proc/misc 2>/dev/null | grep -c '120 mali0')"
logcat -c 2>/dev/null
am force-stop com.termux 2>/dev/null
am start -n com.termux/.app.TermuxActivity >/dev/null 2>&1
sleep 6
echo "termux_top=$(am start -n com.termux/.app.TermuxActivity 2>&1 | grep -c 'top-most')"
echo "termux_resumed=$(dumpsys activity activities 2>/dev/null | grep -m1 'ResumedActivity' | grep -c 'com.termux')"
echo "termux_sig=$(logcat -d 2>/dev/null | grep -cE '>>> com.termux|Process: com.termux')"
echo "render_crash=$(logcat -d 2>/dev/null | grep -cE 'RenderThread|Fatal signal')"
echo "ion_enodev=$(logcat -d 2>/dev/null | grep -c 'ion.*No such device')"
am start -a android.settings.SETTINGS >/dev/null 2>&1
sleep 6
echo "settings_top=$(am start -a android.settings.SETTINGS 2>&1 | grep -c 'top-most')"
echo "settings_resumed=$(dumpsys activity activities 2>/dev/null | grep -m1 'ResumedActivity' | grep -c 'com.android.settings')"
echo "settings_sig=$(logcat -d 2>/dev/null | grep -cE '>>> com.android.settings|Process: com.android.settings')"
echo "ss=$(ps -A 2>/dev/null | grep -cE 'system_server|systemui')"
echo "services=$(service list 2>/dev/null | wc -l)"
echo "daemon=$(ps -A 2>/dev/null | awk '$9=="busybox"{print $2}' | head -1)"
echo "shx=$(ps -A 2>/dev/null | awk '$9=="shx"{print $2}' | head -1)"
SHXID=$("$P/shx" cli -c 'id; echo FOK' 2>&1 | head -1)
echo "shxid=$(echo "$SHXID" | cut -c1-60)"
"$P/shx" cli -c 'exit 7' >/dev/null 2>&1; echo "shxrc=$?"
DP=$(ps -A 2>/dev/null | awk '$9=="busybox"{print $2}' | head -1)
FDN=$(/product/bin/su_ns -c "ls /proc/$DP/fd 2>/dev/null | wc -l" 2>/dev/null | tr -d "\r\n")
echo "fd_daemon=$FDN"
echo "logcat_fatal=$(logcat -d 2>/dev/null | grep -c 'Fatal signal')"
echo "dmesg_tail=$(dmesg 2>/dev/null | tail -1 | cut -c1-100)"
