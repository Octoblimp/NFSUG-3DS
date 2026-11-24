"""Every load/store/addi in Speed.elf .text that uses r13 + d, for the given d values:
who reads or writes an .sdata/.sbss global (r13.py names the offsets).
  usage (from the repo root): python tools/re/r13refs.py -0x7204 -0x7210"""
import sys, os, struct, bisect
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import gc_disasm
data, secs = gc_disasm.load()
syms = gc_disasm.symbols(data, secs)
lst = sorted((a, n) for n, (a, s) in syms.items() if a)
addrs = [a for a, n in lst]
want = set(int(x, 16) & 0xFFFF for x in sys.argv[1:])
text = [s for s in secs if s['sname'] == '.text'][0]
va, off, size = text['addr'], text['off'], text['size']
ops = {32: "lwz", 36: "stw", 34: "lbz", 38: "stb", 40: "lhz", 44: "sth", 14: "addi", 48: "lfs", 52: "stfs"}
for i in range(0, size - 3, 4):
    w = struct.unpack_from(">I", data, off + i)[0]
    op = w >> 26
    ra = (w >> 16) & 31
    d = w & 0xFFFF
    if ra == 13 and d in want and op in ops:
        k = bisect.bisect_right(addrs, va + i) - 1
        print("%08x  %-5s d=-0x%04x  %s" % (va + i, ops[op], 0x10000 - d, lst[k][1] if k >= 0 else "?"))
