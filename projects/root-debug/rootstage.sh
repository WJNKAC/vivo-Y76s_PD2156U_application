#!/system/bin/sh
# rootstage.sh — 以 root 身份运行（由 su -c 拉起）
#   busybox overlay/tmpfs 挂到 /system/xbin；可选 insmod
set -u
DIR=/data/local/tmp/root-debug

# overlayfs 优先，失败就 tmpfs + 复制
if mount -t overlay overlay -o lowerdir=/system/xbin,upperdir=$DIR/ovl-upper,workdir=$DIR/ovl-work /system/xbin 2>/dev/null; then
    echo "rootstage: overlayfs on /system/xbin"
else
    mkdir -p "$DIR/ovl-upper" "$DIR/ovl-work"
    mount -t tmpfs tmpfs /system/xbin 2>/dev/null && echo "rootstage: tmpfs on /system/xbin" \
        || echo "rootstage: mount /system/xbin failed"
fi
cp "$DIR/busybox" /system/xbin/busybox 2>/dev/null
chmod 755 /system/xbin/busybox 2>/dev/null
for a in $(/system/xbin/busybox --list 2>/dev/null); do
    ln -sf busybox "/system/xbin/$a" 2>/dev/null
done
cp "$DIR/su" /system/xbin/su 2>/dev/null
chown 0:0 /system/xbin/su 2>/dev/null
chmod 4755 /system/xbin/su 2>/dev/null
echo "rootstage: busybox=$(ls -l /system/xbin/busybox 2>/dev/null) su=$(ls -l /system/xbin/su 2>/dev/null)"
# 验一下 setuid su
/system/xbin/su -c "id" 2>&1 | head -2

# 可选：测试 insmod（存在 test.ko 才做）
if [ -f "$DIR/test.ko" ]; then
    insmod "$DIR/test.ko" && echo "rootstage: insmod ok" || echo "rootstage: insmod failed rc=$?"
fi
