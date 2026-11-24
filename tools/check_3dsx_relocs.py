"""Check a .3dsx's relocations the way Azahar's 3DSX loader (src/core/loader/3dsx.cpp,
Load3DSXFile) applies them, and fail on one it refuses.

NFSUG-3DS: new (2026-11-14, TASKS.md #61). The loader refuses an absolute relocation (table 0)
whose word has a non-zero top nibble, and a relative one (table 1) with a sub-type above 1. It
then says only "Failed to load ROM (Error 1)" and Azahar stays on its game list. GCC can emit such
a word: a loop that indexes a table by a large biased counter becomes &table[-bias], an address
that wraps past 0x10000000 (main.c pause_open's labels did). 3dsxtool writes it without a warning.

usage: check_3dsx_relocs.py [file.3dsx]   (default: 3DS Files/NFSUG-3DS.3dsx)
"""
import os
import struct
import sys


def check(path):
    d = open(path, 'rb').read()
    magic, hsz, rsz, _ver, _flags, code, ro, data, bss = struct.unpack_from('<4sHHIIIIII', d, 0)
    if magic != b'3DSX':
        return ['not a 3DSX file']
    nrel = rsz // 4
    off = hsz
    rel = []
    for _s in range(3):
        rel.append(struct.unpack_from('<%dI' % nrel, d, off))
        off += rsz
    sizes = [(code + 0xfff) & ~0xfff, (ro + 0xfff) & ~0xfff, (data + 0xfff) & ~0xfff]
    segs = [d[off:off + code], d[off + code:off + code + ro], d[off + code + ro:off + code + ro + data - bss]]
    off += code + ro + data - bss
    base = [0, sizes[0], sizes[0] + sizes[1]]
    bad = []
    for s in range(3):
        img = segs[s] + b'\0' * (sizes[s] - len(segs[s]))
        for t in range(nrel):
            pos, end = 0, sizes[s] // 4
            for _i in range(rel[s][t]):
                skip, patch = struct.unpack_from('<HH', d, off)
                off += 4
                if t >= 2:  # the loader skips the tables it does not know
                    continue
                pos += skip
                while patch > 0 and pos < end:
                    w = struct.unpack_from('<I', img, pos * 4)[0]
                    sub = w >> 28
                    if (t == 0 and sub != 0) or (t == 1 and sub > 1):
                        bad.append('%s relocation at image offset 0x%x (address 0x%x): word 0x%08x' %
                                   ('absolute' if t == 0 else 'relative', base[s] + pos * 4,
                                    0x100000 + base[s] + pos * 4, w))
                    pos += 1
                    patch -= 1
    return bad


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, '3DS Files', 'NFSUG-3DS.3dsx')
    bad = check(path)
    for b in bad:
        print('check_3dsx_relocs: Azahar will refuse this .3dsx:', b)
    if bad:
        print('check_3dsx_relocs: find the word with arm-none-eabi-objdump -d at that address')
        return 1
    print('check_3dsx_relocs: relocations ok')
    return 0


if __name__ == '__main__':
    sys.exit(main())
