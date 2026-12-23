#!/usr/bin/env python3
"""把 .ko 的 __versions 节大小置 0（让 check_version 查名 miss → 只警告，不拒绝）
用法: patch_versions_drop.py <in.ko> <out.ko>
"""
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
shoff = struct.unpack_from('<Q', d, 0x28)[0]
entsz = struct.unpack_from('<H', d, 0x3A)[0]
shnum = struct.unpack_from('<H', d, 0x3C)[0]
shstrndx = struct.unpack_from('<H', d, 0x3E)[0]
shstr = struct.unpack_from('<Q', d, shoff + shstrndx*entsz + 0x18)[0]
def cstr(o):
    return d[o:d.index(0, o)].decode()
for i in range(shnum):
    o = shoff + i*entsz
    name = struct.unpack_from('<I', d, o)[0]
    if cstr(shstr + name) == '__versions':
        old = struct.unpack_from('<Q', d, o+0x20)[0]
        struct.pack_into('<Q', d, o+0x20, 0)
        print("__versions size", old, "-> 0")
        break
else:
    sys.exit("no __versions")
open(dst, 'wb').write(d)
