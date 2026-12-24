#!/system/bin/sh
exec > "$HOME/moreprobe.log" 2>&1
echo "kallsyms=$(head -1 /proc/kallsyms 2>&1)"
echo "kptr_restrict=$(cat /proc/sys/kernel/kptr_restrict 2>&1)"
echo "modules=$(head -1 /proc/modules 2>&1)"
echo "uptime=$(cat /proc/uptime 2>&1)"
echo "meminfo=$(head -1 /proc/meminfo 2>&1)"
echo "stat_self=$(head -1 /proc/self/stat 2>&1)"
echo "syscall_self=$(cat /proc/self/syscall 2>&1)"
echo "seccomp=$(grep -E '^Seccomp|^NoNewPrivs' /proc/self/status 2>&1)"
echo "shizuku=$(pidof moe.shizuku.privileged.api 2>&1)"
