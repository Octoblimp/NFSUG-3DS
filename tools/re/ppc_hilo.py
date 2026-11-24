"""Every lis/addi (or lis/ori, lis + d(reg)) pair forming ADDR in Speed.elf's text: python ppc_hilo.py <repo> 0xADDR"""
import struct, sys
sys.path.insert(0, sys.argv[1] + '/tools')
import gc_disasm as g
data, secs = g.load()
target = int(sys.argv[2], 16)
hi = (target >> 16) + (1 if target & 0x8000 else 0)
lo = target & 0xffff
for s in secs:
    va, off, size = s["addr"], s["off"], s["size"]
    if s["sname"] != ".text":
        continue
    if size <= 0:
        continue
    words = len(data[off:off + size]) // 4
    lis = {}
    for i in range(words):
        w = struct.unpack_from('>I', data, off + i * 4)[0]
        op = w >> 26
        rd = (w >> 21) & 31; ra = (w >> 16) & 31; imm = w & 0xffff
        if op == 15 and ra == 0 and imm == hi:
            lis[rd] = i
            continue
        if op in (14, 32, 34, 36, 38, 48, 52, 40, 44, 42, 50, 54) and ra in lis and i - lis[ra] < 12 and imm == lo:
            print(hex(va + i * 4), 'op', op)
