#!/system/bin/sh
exec > "$HOME/devprobe.log" 2>&1
for d in /dev/uhid /dev/ashmem /dev/ion /dev/null /dev/uinput /dev/alarm /dev/urandom; do
  if [ -r "$d" ]; then r=read; else r=no; fi
  if [ -w "$d" ]; then w=write; else w=no; fi
  echo "$d r=$r w=$w"
  (exec 3<>"$d") 2>&1; echo "  open_rw_rc=$?"
done
