#!/system/bin/sh
exec > "$HOME/termux_probe.log" 2>&1
echo "id=$(id)"
echo "ctx=$(cat /proc/self/attr/current)"
echo "proc_misc=$(head -1 /proc/misc 2>&1)"
echo "modprobe=$(cat /proc/sys/kernel/modprobe 2>&1)"
echo "bootid=$(cat /proc/sys/kernel/random/boot_id 2>&1)"
echo "perf_par=$(cat /proc/sys/kernel/perf_event_paranoid 2>&1)"
echo "sdcard_touch=$(touch /sdcard/Download/termux_app_test 2>&1; echo rc=$?)"
echo "tmp_touch=$(touch /data/local/tmp/app_test 2>&1; echo rc=$?)"
echo "tmp_replay_touch=$(touch /data/local/tmp/replay/app_test 2>&1; echo rc=$?)"
echo "home_touch=$(touch $HOME/app_test 2>&1; echo rc=$?)"
echo "uhid=$(exec 3<>/dev/uhid 2>&1; echo rc=$?)"
echo "ashmem=$(exec 3<>/dev/ashmem 2>&1; echo rc=$?)"
echo "ion=$(exec 3<>/dev/ion 2>&1; echo rc=$?)"
echo "pslide3:"
"$HOME/replay_sd_pack/pack/pslide3" 2>&1 | head -5
echo "pslide3_rc=$?"
