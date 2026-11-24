import struct, sys
b = open(sys.argv[1], "rb").read()
off = 8
chunks = {}
while off < len(b):
    cid, size = struct.unpack_from("<II", b, off)
    chunks[cid] = (off + 8, size)
    off += 8 + size
o, n = chunks[0x34148]
print("0x34148 points:", n // 0x18)
for i in range(min(n // 0x18, 12)):
    p = o + i * 0x18
    x, y = struct.unpack_from("<2f", b, p)
    h8, ha = struct.unpack_from("<HH", b, p + 8)
    hc, he, h10, h12 = struct.unpack_from("<4H", b, p + 0xC)
    w14, = struct.unpack_from("<I", b, p + 0x14)
    print(" %3d (%9.2f,%9.2f) u16@8=%5d @a=%04x @c=%5d @e=%5d @10=%5d @12=%04x u32@14=%08x" % (i, x, y, h8, ha, hc, he, h10, h12, w14))
o, n = chunks[0x34149]
print("0x34149 paths:", n // 0xDC)
for i in range(n // 0xDC):
    p = o + i * 0xDC
    r = b[p:p + 0xDC]
    print(" %2d" % i, r[:0x24].hex(), "| 22:", r[0x22], r[0x23], "| 88:", struct.unpack_from("<4f", r, 0x88), "98:", struct.unpack_from("<4f", r, 0x98), "ac/ad:", r[0xac], r[0xad], "bc:", struct.unpack_from("<h", r, 0xbc)[0])
o, n = chunks[0x3414C]
print("0x3414C recs:", n // 0x110)
for i in range(min(n // 0x110, 8)):
    p = o + i * 0x110
    h0, = struct.unpack_from("<H", b, p)
    c = struct.unpack_from("<b", b, p + 2)[0]
    print(" %2d h0=%5d cnt=%d b3=%d w4=%08x" % (i, h0, c, b[p + 3], struct.unpack_from("<I", b, p + 4)[0]), [tuple(round(v, 1) for v in struct.unpack_from("<2f", b, p + 8 + 8 * k)) for k in range(min(c, 4))])
