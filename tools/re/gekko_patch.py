"""Write a copy of Speed.elf whose Gekko paired-single opcodes are rewritten as
their nearest scalar PowerPC FPU equivalents, so Ghidra's stock PowerPC
language (no Gekko variant installed) decompiles functions that use them.

The result is for READING control flow, calls and field offsets. A paired op
becomes a one-lane op: psq_l/psq_st become lfd/stfd at the same offset (the
offset is right, the width is not), ps_merge*/ps_sum*/ps_muls* keep only the
lane-0 shape. Never take float maths from it without checking gc_disasm.py.

usage: gekko_patch.py <in.elf> <out.elf>
"""
import struct, sys

src, dst = sys.argv[1], sys.argv[2]
data = bytearray(open(src, "rb").read())

e_shoff, = struct.unpack_from(">I", data, 0x20)
e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(">HHH", data, 0x2e)
secs = []
for i in range(e_shnum):
    o = e_shoff + i * e_shentsize
    name, typ, flags, addr, off, size = struct.unpack_from(">IIIIII", data, o)
    secs.append((name, typ, flags, addr, off, size))
SHF_EXECINSTR = 4


def sext(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


counts = {}


def note(k):
    counts[k] = counts.get(k, 0) + 1


def patch(w):
    op = w >> 26
    if op in (56, 57, 60, 61):  # psq_l, psq_lu, psq_st, psq_stu
        frs = (w >> 21) & 31
        ra = (w >> 16) & 31
        d = sext(w & 0xFFF, 12) & 0xFFFF
        new = {56: 50, 57: 51, 60: 54, 61: 55}[op]  # lfd, lfdu, stfd, stfdu
        note("psq_%d" % op)
        return (new << 26) | (frs << 21) | (ra << 16) | d
    if op != 4:
        return None
    frd = (w >> 21) & 31
    fra = (w >> 16) & 31
    frb = (w >> 11) & 31
    frc = (w >> 6) & 31
    rc = w & 1
    xo5 = (w >> 1) & 31
    xo6 = (w >> 1) & 63
    xo10 = (w >> 1) & 1023
    # A-form arithmetic whose XO is the same on opcode 63.
    if xo5 in (18, 20, 21, 23, 25, 26, 28, 29, 30, 31):
        note("ps_a%d" % xo5)
        return (63 << 26) | (w & 0x03FFFFFF)
    if xo5 == 24:  # ps_res -> fres (opcode 59)
        note("ps_res")
        return (59 << 26) | (w & 0x03FFFFFF)
    if xo5 in (10, 11):  # ps_sum0/1 -> fadd frD, frA, frB
        note("ps_sum")
        return (63 << 26) | (frd << 21) | (fra << 16) | (frb << 11) | (21 << 1) | rc
    if xo5 in (12, 13):  # ps_muls0/1 -> fmul frD, frA, frC
        note("ps_muls")
        return (63 << 26) | (frd << 21) | (fra << 16) | (frc << 6) | (25 << 1) | rc
    if xo5 in (14, 15):  # ps_madds0/1 -> fmadd
        note("ps_madds")
        return (63 << 26) | (w & 0x03FFFFC1) | (29 << 1)
    if xo6 in (6, 7, 38, 39):  # psq_lx/stx/lux/stux -> lfdx/stfdx/lfdux/stfdux
        note("psq_x%d" % xo6)
        new = {6: 599, 7: 727, 38: 631, 39: 759}[xo6]
        return (31 << 26) | (frd << 21) | (fra << 16) | (frb << 11) | (new << 1)
    if xo10 in (40, 72, 136, 264):  # ps_neg/mr/nabs/abs: same XO on 63
        note("ps_x%d" % xo10)
        return (63 << 26) | (w & 0x03FFFFFF)
    if xo10 in (528, 560):  # ps_merge00/01 -> fmr frD, frA
        note("ps_merge")
        return (63 << 26) | (frd << 21) | (fra << 11) | (72 << 1) | rc
    if xo10 in (592, 624):  # ps_merge10/11 -> fmr frD, frB
        note("ps_merge")
        return (63 << 26) | (frd << 21) | (frb << 11) | (72 << 1) | rc
    if xo10 in (0, 64):  # ps_cmpu0/1 -> fcmpu
        note("ps_cmpu")
        return (63 << 26) | (w & 0x03FFF800)
    if xo10 in (32, 96):  # ps_cmpo0/1 -> fcmpo
        note("ps_cmpo")
        return (63 << 26) | (w & 0x03FFF800) | (32 << 1)
    if xo10 == 1014:  # dcbz_l -> dcbz
        note("dcbz_l")
        return (31 << 26) | (w & 0x03FFFFFF)
    return None


for name, typ, flags, addr, off, size in secs:
    if not (flags & SHF_EXECINSTR) or typ != 1:
        continue
    for i in range(off, off + size - 3, 4):
        w, = struct.unpack_from(">I", data, i)
        n = patch(w)
        if n is not None:
            struct.pack_into(">I", data, i, n)

open(dst, "wb").write(data)
print(sorted(counts.items()))
