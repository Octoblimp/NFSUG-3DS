"""Resolve Speed.elf small-data references (`r13 - 0xNNNN`) to their symbols.

Ghidra's decompiles of this image print every .sdata/.sbss access as
`unaff_r13 + -0x1234`, because r13 is set once at boot and never in the
function. The base is the ELF's `_SDA_BASE_` (0x803C86C0 in UG1's Speed.elf; the
0x80474DE0 this script used before came from another game's image and was wrong).

usage:
    r13.py -0x53b8 -0x5404 ...     # offsets, with or without the sign/0x
    r13.py --base                  # print the base
"""
import bisect
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import gc_disasm as g  # noqa: E402

data, secs = g.load()
syms = g.symbols(data, secs)
R13 = syms["_SDA_BASE_"][0]
byaddr = sorted((v, n) for n, (v, _s) in syms.items())
addrs = [v for v, _n in byaddr]


def sym_at(va):
    i = bisect.bisect_right(addrs, va) - 1
    return byaddr[i] if i >= 0 else (0, "?")


def main(argv):
    if not argv or argv[0] == "--base":
        print("r13 = 0x%08X" % R13)
        return 0
    for a in argv:
        off = int(a, 16) if a.lower().startswith(("0x", "-0x")) else int(a, 0)
        va = (R13 + off) & 0xFFFFFFFF
        v, n = sym_at(va)
        o = g.va_to_off(secs, va)
        extra = ""
        if o is not None:
            w, = struct.unpack_from(">I", data, o)
            f, = struct.unpack_from(">f", data, o)
            extra = "  word=0x%08x float=%g" % (w, f)
        print("r13%+#x -> %08x  %s+0x%x%s" % (off, va, n, va - v, extra))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
