#!/system/bin/sh
exec > "$HOME/sysprobe2.log" 2>&1
cp /sdcard/Download/sysprobe2 "$HOME/sysprobe2"; chmod +x "$HOME/sysprobe2"
for x in setresgid setgroups sched_setattr init_module capset; do echo "=== $x"; "$HOME/sysprobe2" "$x"; echo "rc=$?"; done
