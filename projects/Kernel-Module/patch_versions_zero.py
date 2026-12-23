#!/usr/bin/env python3
"""把 .ko 的 __versions 条目 CRC 清零（对齐外部模块导出符号的 kcrctab=0）。
用法: patch_versions_zero.py <in.ko> <out.ko>
"""
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
shoff = struct.unpack_from('<Q', d, 0x28)[0]
shentsize = struct.unpack_from('<H', d, 0x3A)[0]
shnum = struct.unpack_from('<H', d, 0x3C)[0]
shstrndx = struct.unpack_from('<H', d, 0x3E)[0]
shstr = struct.unpack_from('<Q', d, shoff + shstrndx*shentsize + 0x18)[0]
def cstr(o):
    return d[o:d.index(0, o)].decode()
n = 0
for i in range(shnum):
    o = shoff + i*shentsize
    name, typ = struct.unpack_from('<II', d, o)
    off, size = struct.unpack_from('<QQ', d, o+0x18)
    if cstr(shstr + name) == '__versions':
        for k in range(0, size, 64):
            struct.pack_into('<Q', d, off+k, 0)
            n += 1
        print("zeroed", size//64, "version entries")
assert n, "no __versions"
open(dst, 'wb').write(d)
