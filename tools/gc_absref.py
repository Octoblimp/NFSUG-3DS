#!/usr/bin/env python3
"""Find code in `Gamecube Files/Speed.elf` that builds an absolute address with a
`lis rX, hi` + `addi/ori rY, rX, lo` pair (strings, tables, non-small-data globals).
gc_xref.py covers r13/r2 small-data; this covers the rest.

usage: gc_absref.py <addr> [<addr> ...]       (hex)
"""
import bisect
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ELF = os.path.join(ROOT, "Gamecube Files", "Speed.elf")


def main():
    targets = {int(a, 16) for a in sys.argv[1:]}
    if not targets:
        raise SystemExit(__doc__)
    b = open(ELF, "rb").read()
    shoff, = struct.unpack_from(">I", b, 0x20)
    shentsize, shnum, _ = struct.unpack_from(">HHH", b, 0x2E)
    secs = [struct.unpack_from(">IIIIIIIIII", b, shoff + i * shentsize) for i in range(shnum)]
    funcs = []
    for s in secs:
        if s[1] != 2:
            continue
        stroff = secs[s[6]][4]
        for o in range(s[4], s[4] + s[5], 16):
            nm, val, size, info, _, _ = struct.unpack_from(">IIIBBH", b, o)
            if (info & 0xF) == 2 and val:
                funcs.append((val, b[stroff + nm:b.index(b"\0", stroff + nm)].decode("latin-1")))
    funcs.sort()
    fa = [a for a, _ in funcs]
    for s in secs:
        if not (s[2] & 4) or not s[3]:  # SHF_EXECINSTR with an address
            continue
        base, off, size = s[3], s[4], s[5]
        words = struct.unpack_from(">%dI" % (size // 4), b, off)
        hi = {}
        for i, w in enumerate(words):
            op = w >> 26
            rd, ra = (w >> 21) & 31, (w >> 16) & 31
            if op == 15 and ra == 0:          # lis
                hi[rd] = ((w & 0xFFFF) << 16, i)
            elif op in (14, 24) and ra in hi and i - hi[ra][1] <= 12:  # addi / ori
                imm = w & 0xFFFF
                if op == 14 and imm & 0x8000:
                    imm -= 0x10000
                v = (hi[ra][0] + imm) & 0xFFFFFFFF
                if v in targets:
                    va = base + 4 * i
                    k = bisect.bisect_right(fa, va) - 1
                    print("%08x  -> %08x  in %s" % (va, v, funcs[k][1] if k >= 0 else "?"))


if __name__ == "__main__":
    main()
