#!/usr/bin/env python3
"""The particle effects' textures -> GLOBAL/PARTICLES.NFSC for the 3DS (TASKS.md #100).

New for NFSUG-3DS. Retail's particle system (AcidFX, docs/retail_particles.md) reads its effect
definitions (chunk 0x35021, AcidEmitterData) and emitters (0x35020) from GLOBALB and each
TRACKB, which the port loads as they are (particles.c). Each definition names its texture by
hash (+0x0C); afxUpdateTextures 0x8001425c finds it with GetTextureInfo among the loaded packs:
InGameB's (the sheets SMOKE_CS, DUSTA_CS, SFX_RJBSPARKS, ...) and GLOBALB's (HEADLIGHTGLOW).
This packs every texture any definition in GLOBALB or a TRACKB names into one .nfsc (textures
only, no geometry), with its TPK render state (the blend comes from the texture: RenderEffects
0x80015fb4 calls eSetBlendMode(tex, 0)).

usage:
    python tools/particle_pack.py --out <gamedir> [--max-texture 128] [-v]
"""
import argparse
import glob
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import scene_pack as sp  # noqa: E402

DATA_CHUNK = 0x35021
DATA_SIZE = 0x220


def data_chunks(b, o, end, out):
    while o + 8 <= end:
        cid, sz = struct.unpack_from("<II", b, o)
        if cid == DATA_CHUNK:
            out.append(o + 8)
        if cid & 0x80000000 and sz:
            data_chunks(b, o + 8, o + 8 + sz, out)
        o += 8 + sz


def texture_hashes(pc, verbose):
    """hash -> name of every texture an AcidEmitterData names, in GLOBALB and every TRACKB."""
    need = {}
    files = [sp.find_ci(pc, "Global/GlobalB.lzc")] + sorted(glob.glob(os.path.join(pc, "Tracks", "TRACKB*.lzc")))
    for f in files:
        b = sp.load_lzc(f)
        offs = []
        data_chunks(b, 0, len(b), offs)
        for o in offs:
            h = (o + 15) & ~15
            ver, cnt = struct.unpack_from("<ii", b, h + 8)
            if ver != 4:
                print("  %s: AcidEmitterData version %d, not 4 -- skipped" % (os.path.basename(f), ver))
                continue
            for i in range(cnt):
                q = h + 16 + i * DATA_SIZE
                th, = struct.unpack_from("<I", b, q + 0x0C)
                need.setdefault(th, b[q + 0x1C0:q + 0x1F0].split(b"\0")[0].decode("ascii", "replace"))
    if verbose:
        print("  %d particle textures named" % len(need))
    return need


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pc", default=sp.PC)
    ap.add_argument("--out", required=True, help="the game directory (GLOBAL/PARTICLES.NFSC is written)")
    ap.add_argument("--max-texture", type=int, default=128)
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()

    need = texture_hashes(a.pc, a.verbose)
    textures = {}
    sp.load_tpk(sp.load_lzc(sp.find_ci(a.pc, "Global/GlobalB.lzc")), textures)
    ingame = {}
    sp.load_tpk(sp.load_lzc(sp.find_ci(a.pc, "Global/InGameB.lzc")), ingame)
    textures.update(ingame)  # InGameB's are the in-game ones
    entries, blob = [], bytearray()
    for th in sorted(need):
        if th not in textures:
            print("  particle texture %s (%08x) is in no pack -- its effects are not drawn" % (need[th], th))
            continue
        name, w, h, img, rec = textures[th]
        img = sp.box_downscale(img, a.max_texture)
        fmt, px, maxlvl = sp.encode_texture_chain(img, rgba8=True)
        entries.append((th, img.shape[1], img.shape[0], fmt | (maxlvl << 8), len(blob), sp.texture_material(rec)))
        blob += px
        if a.verbose:
            print("  %-18s %08x %dx%d -> %dx%d, blend %d" % (name, th, w, h, img.shape[1], img.shape[0], rec[0x56]))
    out = sp.pack_nfsc(entries, bytes(blob), [], [], [], [0, 0, 0], [0, 0, 0], sp.SHADING_BAKED)
    os.makedirs(os.path.join(a.out, "GLOBAL"), exist_ok=True)
    ch = sp.write_if_changed(os.path.join(a.out, "GLOBAL", "PARTICLES.NFSC"), out)
    print("%s GLOBAL/PARTICLES.NFSC: %d bytes, %d particle textures" % ("packed  " if ch else "same    ", len(out),
                                                                       len(entries)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
