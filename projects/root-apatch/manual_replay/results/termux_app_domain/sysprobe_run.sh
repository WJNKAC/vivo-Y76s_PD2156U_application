#!/system/bin/sh
exec > "$HOME/sysprobe.log" 2>&1
cp /sdcard/Download/sysprobe "$HOME/sysprobe" || exit 1
chmod +x "$HOME/sysprobe"
for x in perf mount unshare finit_module setresuid; do
  echo "=== $x"
  "$HOME/sysprobe" "$x"
  echo "rc=$?"
done
