#!/system/bin/sh
exec > "$HOME/termux_setup.log" 2>&1
echo "setup_start ctx=$(cat /proc/self/attr/current)"
rm -rf "$HOME/replay_sd_pack"
cp -r /sdcard/Download/replay_sd_pack "$HOME/replay_sd_pack"
rc=$?
echo "copy_rc=$rc"
[ "$rc" = "0" ] || exit $rc
chmod 755 "$HOME"/replay_sd_pack/pack/* "$HOME"/replay_sd_pack/pack/late/* 2>/dev/null
echo "chmod_rc=$?"
echo "home_pack=$(ls "$HOME/replay_sd_pack/pack" | wc -l) files"
echo "pslide3=$(ls -l "$HOME/replay_sd_pack/pack/pslide3")"
