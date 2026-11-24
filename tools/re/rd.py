"""Read strings / floats / words out of Speed.elf by VA.  usage: s:VA f:VA d:VA x:VA w:VA"""
import sys, os, struct
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import gc_disasm

data, secs = gc_disasm.load()


def at(va, n):
    o = gc_disasm.va_to_off(secs, va)
    return None if o is None else data[o:o + n]


for arg in sys.argv[1:]:
    kind, _, rest = arg.partition(":")
    va = int(rest, 16)
    if kind == "f":
        d = at(va, 4)
        print("%08x  float %r" % (va, struct.unpack(">f", d)[0]))
    elif kind == "d":
        d = at(va, 8)
        print("%08x  double %r" % (va, struct.unpack(">d", d)[0]))
    elif kind == "x":
        d = at(va, 64)
        print("%08x  %s" % (va, d.hex()))
    elif kind == "w":
        d = at(va, 4)
        print("%08x  0x%08x" % (va, struct.unpack(">I", d)[0]))
    else:
        d = at(va, 160)
        if d is None:
            print("%08x  <unmapped>" % va)
            continue
        z = d.find(b"\0")
        print("%08x  %r" % (va, d[:z if z >= 0 else 160]))
