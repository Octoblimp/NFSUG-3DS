"""Packs the retail car light materials for the 3DS port (TASKS.md #93 stage 2).

    python tools/lightmat_pack.py --out <GameDir> [--pc "PC Files"] [-v]

writes <GameDir>/GLOBAL/LIGHTMATS.nfsl from PC Files/Global/GlobalB.lzc.

Copied from NFSU2-3DS tools/lightmat_pack.py. NFSUG-3DS changes: the input is UG1's
GlobalB.lzc (JDLZ-compressed, read with scene_pack.load_lzc) instead of UG2's GLOBALB.BUN, the
options are named, and the addresses below are UG1's Speed.elf.

What they are: an eLightMaterial per surface kind -- the paints, CHROME, the glasses, the window
tints, DEFAULT -- each one chunk 0x135200 of GlobalB (0xa0 bytes). UG1's DWARF has the layout
(struct eLightMaterial: +0x0c NameHash, +0x14 Name[28], +0x30 eLightMaterialData, 28 floats),
the same as UG2's. The per-vertex pass that lights a car (epCalculateSphericalHarmonics,
Speed.elf 0x8000bb08) reads the values UpdatePlatInfo (0x8000c830) derives from the 28 floats;
3DS Files/source/lightmat.c does that derivation, so the floats go through untouched.

Record (0xa0 bytes):
    0x0c u32 nameHash (bStringHash of the name)     0x14 char name[28]
    0x30 f32 v[28]:
        v[0]  DiffuseMinScale    v[1..3]   DiffuseMin rgb
        v[4]  DiffuseMaxScale    v[5..7]   DiffuseMax rgb
        v[8]  DiffuseMinA        v[9]      DiffuseMaxA
        v[10] SpecularPower
        v[11] SpecularMinScale   v[12..14] SpecularMin rgb
        v[15] SpecularMaxScale   v[16..18] SpecularMax rgb
        v[19] EnvmapPower
        v[20] EnvmapMinScale     v[21..23] EnvmapMin rgb
        v[24] EnvmapMaxScale     v[25..27] EnvmapMax rgb

LIGHTMATS.nfsl, little-endian:
    0x00 char magic[4] "NFSL"   0x04 u32 version = 1
    0x08 u32 count              0x0c u32 entriesOffset (0x10)
    Entry[count], sorted by nameHash, 144 bytes:
        u32 nameHash; char name[28] (NUL-padded); f32 v[28]
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scene_pack as sp  # noqa: E402

CHUNK_LIGHT_MATERIAL = 0x135200
RECORD = 0xa0
NAME_LEN = 28
VERSION = 1


def read_materials(data):
    mats = {}

    def walk(p, q):
        for cid, pp, size in sp.kids(data, p, q):
            if cid & 0x80000000:
                walk(pp, pp + size)
            elif cid == CHUNK_LIGHT_MATERIAL:
                if size < RECORD:
                    raise SystemExit("light material chunk at 0x%x is %d bytes" % (pp - 8, size))
                h = struct.unpack_from("<I", data, pp + 0x0c)[0]
                name = data[pp + 0x14:pp + 0x30].split(b"\0")[0]
                vals = struct.unpack_from("<28f", data, pp + 0x30)
                if h in mats:
                    raise SystemExit("light material 0x%08x twice" % h)
                mats[h] = (name, vals)

    walk(0, len(data))
    return mats


def pack(mats):
    out = bytearray(b"NFSL" + struct.pack("<III", VERSION, len(mats), 0x10))
    for h in sorted(mats):
        name, vals = mats[h]
        out += struct.pack("<I", h) + name[:NAME_LEN - 1].ljust(NAME_LEN, b"\0")
        out += struct.pack("<28f", *vals)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--pc", default=sp.PC)
    ap.add_argument("--out", required=True, help="the game data root to write GLOBAL/ under")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()
    mats = read_materials(sp.load_lzc(sp.find_ci(args.pc, "Global/GlobalB.lzc")))
    blob = pack(mats)
    dst = os.path.join(args.out, "GLOBAL", "LIGHTMATS.nfsl")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    old = open(dst, "rb").read() if os.path.isfile(dst) else None
    if old != blob:
        with open(dst + ".tmp", "wb") as f:
            f.write(blob)
        os.replace(dst + ".tmp", dst)
    print("%s GLOBAL/LIGHTMATS.nfsl: %d bytes, %d light materials" % (
        "packed  " if old != blob else "same    ", len(blob), len(mats)))
    if args.verbose:
        for h in sorted(mats, key=lambda k: mats[k][0]):
            print("  0x%08x %s" % (h, mats[h][0].decode("latin-1")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
