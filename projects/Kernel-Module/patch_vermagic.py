#!/usr/bin/env python3
"""把 donor 4.9 树编出的 .ko 的 vermagic 改成目标 4.14.186+（原地、保持文件大小）。
用法: patch_vermagic.py <in.ko> <out.ko>
"""
import sys
OLD = b"vermagic=4.9.82-perf+ SMP preempt mod_unload modversions aarch64\x00"
NEW = b"vermagic=4.14.186+ SMP preempt mod_unload modversions aarch64\x00"
src, dst = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
i = d.find(OLD)
if i < 0:
    sys.exit("old vermagic not found")
fill = len(OLD) - len(NEW)
d[i:i+len(NEW)] = NEW
d[i+len(NEW):i+len(OLD)] = b'\x00' * fill
open(dst, 'wb').write(d)
print("patched at", i, "fill", fill)
