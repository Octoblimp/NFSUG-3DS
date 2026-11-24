"""List every `bl <target>` in Speed.elf .text with its enclosing symbol.  usage: callers.py <hexva>"""
import sys, os, struct, bisect
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import gc_disasm
data, secs = gc_disasm.load()
syms = gc_disasm.symbols(data, secs)
lst = sorted((a, n) for n, (a, s) in syms.items() if a)
addrs = [a for a, n in lst]
target = int(sys.argv[1], 16)
text = [s for s in secs if s['sname'] == '.text'][0]
va, off, size = text['addr'], text['off'], text['size']
for i in range(0, size - 3, 4):
    w = struct.unpack_from(">I", data, off + i)[0]
    if (w >> 26) == 18 and (w & 3) == 1:
        li = w & 0x03FFFFFC
        if li & 0x02000000:
            li -= 0x04000000
        if va + i + li == target:
            k = bisect.bisect_right(addrs, va + i) - 1
            print("%08x  %s" % (va + i, lst[k][1] if k >= 0 else "?"))
