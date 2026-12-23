#!/usr/bin/env python3
"""Generic vermagic rewrite: patch_vermagic2.py <in.ko> <out.ko> [new-vermagic]
默认目标：4.14.186+ SMP preempt mod_unload modversions aarch64"""
import sys
src, dst = sys.argv[1], sys.argv[2]
new = (sys.argv[3] if len(sys.argv) > 3 else
       "4.14.186+ SMP preempt mod_unload modversions aarch64").encode()
d = bytearray(open(src, 'rb').read())
key = b"vermagic="
i = d.find(key)
assert i >= 0, "no vermagic"
start = i + len(key)
end = d.index(0, start)
old = bytes(d[start:end])
assert len(new) <= len(old), (len(new), len(old), old)
d[start:start+len(new)] = new
d[start+len(new):end] = b'\x00' * (len(old)-len(new))
open(dst, 'wb').write(d)
print("vermagic:", old.decode(), "->", new.decode())
