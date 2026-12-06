#!/usr/bin/env python3
"""Packs a world stream's smokeables -- the road signs, lamp posts, barrels, benches and boxes a
car can knock over -- into TRACKS/<stream>/SMOKE.BIN for the 3DS (TASKS.md #107;
docs/retail_smokeables.md).

Retail (SpeedPS.elf):
  - Each race's TRACKB holds its SmokeableInfos (chunk 0x34026, 0x100 each: the rigid body, the
    hull, the anchor) and SmokeableSpawners (chunk 0x34027, 0x70 each: +0 the info's type hash,
    +4 s16 section, +6 s16 scenery instance, +8 the model's name hash, +0x10 / +0x20 the box,
    +0x30 the placement). SpawnSmokeables 0x801a82e4 makes a VirginSmokeable for each spawner;
    the virgin keeps its scenery instance drawn until a car touches it, ConvertToSmokeable
    0x801a8c6c then hides the instance and the Smokeable draws the model itself.
  - The infos and spawners are read at run time from the race's TRACKB (smokeable.c); this file
    holds what the TRACKB lacks: the models, and the instances track_pack.py leaves out of the
    sections (every instance that is a spawner in any race of the stream), which smokeable.c
    draws as plain scenery in the races that do not spawn them.

SMOKE.BIN (little endian, blocks 4-aligned):
  'SMOK', u32 version 1, u32 nModel, u32 nInst
  inst  x nInst:  s16 section, s16 instance, u32 model hash, u16 ExcludeFlags, u16 pad,
                  f32 Position[3], s16 Rotation[9] (1/8192, track_pack.py's), u16 pad,
                  f32 far (DrawAScenery's LOD 0 distance: P >= FarClipSize[0]) -- 0x30 bytes
  model x nModel: u32 hash, u32 nfscBytes, nfsc (baked, as tools/scene_pack.py's), pad

usage: python tools/smoke_pack.py [--pc "PC Files"] --out-dir <game>/TRACKS/<stream> --stream L1RA
"""
import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import scene_pack as sp  # noqa: E402
import track_pack as tp  # noqa: E402

MAGIC = b"SMOK"
VERSION = 1
INST_SIZE = 0x30


def lod0_far(info):
    """DrawAScenery 0x800458bc: model 0 while P = R * H / (d - R) >= FarClipSize[0], R the radius
    + 4 (track_pack.py's LOD notes)."""
    r = info.radius + tp.LOD_RADIUS_PAD
    clip = max(info.clip[0], tp.LOD_MIN_PIXELS)
    return r + r * tp.LOD_H / clip


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pc", default=tp.PC)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--stream", default="L1RA")
    ap.add_argument("--max-texture", type=int, default=64)
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()

    region_path = sp.find_ci(a.pc, "Tracks/STREAM%s.BUN" % a.stream)
    races = tp.stream_races(a.pc, os.path.getsize(region_path))
    if not races:
        raise SystemExit("no TRACKB addresses STREAM%s.BUN" % a.stream)
    dst = os.path.join(a.out_dir, "SMOKE.BIN")
    want = {}   # (section, instance) -> model hash
    for r in sorted(races):
        for sec, idx, rec in tp.smokeable_spawners(races[r]):
            want.setdefault((sec, idx), struct.unpack_from("<I", rec, 8)[0])
    if not want:
        if os.path.isfile(dst):
            os.remove(dst)
        print("%s: no smokeables" % a.stream)
        return 0

    # The sections (the region's, then each race's own: track_pack.py's order) and their scenery
    # groups by header number (LoaderScenery files each group by its own +0xc).
    region = open(region_path, "rb").read()
    sections = [region[off:off + ln] for _n, _num, fi, off, ln in tp.read_section_table(races[min(races)])
                if fi == tp.FILE_REGION]
    for r in sorted(races):
        mine = [t for t in tp.read_section_table(races[r]) if t[2] == tp.FILE_TRACK]
        if mine:
            tr = open(sp.find_ci(a.pc, "Tracks/STREAM%s_%d.BUN" % (a.stream, r)), "rb").read()
            sections += [tr[off:off + ln] for _n, _num, _fi, off, ln in mine]
    solids, groups = {}, {}
    for d in sections:
        for h, so in sp.parse_solids(d, by_hash=True).items():
            solids.setdefault(h, so)
        nums = []
        for grp, hn in zip(tp.read_scenery(d, nums), nums):
            groups.setdefault(hn, []).append(grp)

    insts = []
    models = []
    for (sec, idx), mh in sorted(want.items()):
        g = groups.get(sec)
        if not g or len(g) != 1 or not 0 <= idx < len(g[0][1]):
            print("  spawner (%d, %d): no such scenery instance -- left out" % (sec, idx))
            continue
        infos, ilist = g[0]
        info_n, fl, pos, rot, _ctr = ilist[idx]
        if not 0 <= info_n < len(infos):
            continue
        insts.append(struct.pack("<hhIHH3f9hHf", sec, idx, mh, fl, 0, *pos, *rot, 0, lod0_far(infos[info_n])))
        if mh not in models:
            models.append(mh)

    tex = tp.TextureSource(a.max_texture)
    for d in sections:
        tex.sources.append(lambda d=d: d)
    for rel in ["Tracks/TEX%dTRACK.BIN" % r for r in sorted(races)] + ["Global/GLOBALB.lzc", "Global/InGameB.lzc"]:
        def get(rel=rel):
            try:
                path = sp.find_ci(a.pc, rel)
            except SystemExit:
                return b""
            raw = open(path, "rb").read()
            return sp.jdlz_block(raw) if path.lower().endswith(".lzc") else raw
        tex.sources.append(get)
    need = set()
    for mh in models:
        s = solids.get(mh)
        if s:
            need.update(th for th in s["textures"] if th)
    tex.index(need)

    out = bytearray()
    nm = 0
    for mh in models:
        so = solids.get(mh)
        if not so or not so.get("verts"):
            print("  model %08x not in the stream -- its smokeables draw nothing" % mh)
            continue
        blob, (nv, nt, nb, ntex, _bmin, _bmax) = sp.build({mh: so}, [mh], tex.have, a.max_texture, False)
        out += struct.pack("<II", mh, len(blob)) + blob
        out += b"\0" * (-len(out) % 4)
        nm += 1
        if a.verbose:
            print("  %08x %-28s v=%d tri=%d batches=%d tex=%d" % (mh, so.get("name", "?"), nv, nt, nb, ntex))
    blob = MAGIC + struct.pack("<III", VERSION, nm, len(insts)) + b"".join(insts) + bytes(out)
    os.makedirs(a.out_dir, exist_ok=True)
    if os.path.isfile(dst) and open(dst, "rb").read() == blob:
        print("%s: SMOKE.BIN is current (%d models, %d instances)" % (a.stream, nm, len(insts)))
        return 0
    with open(dst + ".tmp", "wb") as f:
        f.write(blob)
    os.replace(dst + ".tmp", dst)
    print("%s: wrote SMOKE.BIN: %d models, %d instances in %d races, %d bytes" % (
        a.stream, nm, len(insts), len(races), len(blob)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
