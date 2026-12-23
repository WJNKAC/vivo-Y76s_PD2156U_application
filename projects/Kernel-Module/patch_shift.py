#!/usr/bin/env python3
"""把 donor 4.9 树编出的 .ko 里 .gnu.linkonce.this_module 的 init/exit 重定位 +0x10
（内核 4.14+CFI 的 struct module 在 cfi_check 插入后整体后移 0x10：
 donor init@0x158 -> kernel init@0x168；donor exit@0x2B8 -> kernel exit@0x2C8）
用法: patch_shift.py <in.ko> <out.ko>
"""
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
# ELF64 section headers
e_shoff = struct.unpack_from('<Q', d, 0x28)[0]
e_shentsize = struct.unpack_from('<H', d, 0x3A)[0]
e_shnum = struct.unpack_from('<H', d, 0x3C)[0]
e_shstrndx = struct.unpack_from('<H', d, 0x3E)[0]
shstr_off = struct.unpack_from('<Q', d, e_shoff + e_shstrndx*e_shentsize + 0x18)[0]
def sh(i):
    o = e_shoff + i*e_shentsize
    name, typ = struct.unpack_from('<II', d, o)
    off, size = struct.unpack_from('<QQ', d, o+0x18)
    return name, typ, off, size
def cstr(o):
    e = d.index(0, o); return d[o:e].decode()
n = 0
for i in range(e_shnum):
    name, typ, off, size = sh(i)
    if cstr(shstr_off + name) == '.rela.gnu.linkonce.this_module':
        nent = size // 24
        for k in range(nent):
            p = off + k*24
            r_off = struct.unpack_from('<Q', d, p)[0]
            assert r_off in (0x158, 0x2B8), hex(r_off)
            struct.pack_into('<Q', d, p, r_off + 0x10)
            print("reloc", hex(r_off), "->", hex(r_off+0x10))
        n += 1
assert n == 1, n
open(dst, 'wb').write(d)
