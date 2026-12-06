#!/usr/bin/env python3
"""Packs a world stream's world objects -- the cohort-0 WorldObjectInfo records of its races'
TRACKBs: spinning signs, the trolleys, track 1004's plane, the drag tracks' train -- into
TRACKS/<stream>/PROPS.BIN for the 3DS (TASKS.md #106; docs/retail_world_objects.md).

Retail (SpeedPS.elf):
  - The records are chunk 0x0003B300 of Tracks/TRACKB<race>.lzc (0xA0 each, WorldObjectInfo):
    +0 TypeHash (WorldObject, Trolley, TrainEngine, TrainCar), +0x0C Cohort (0 = spawned with
    the race; 2301..2338 are the NIS scenes' people, tools/crowd_pack.py), +0x10 the placement,
    +0x50 LODNameHash[4], +0x80 AnimInfo {NameHash[3] (t, q, s), AnimSkeletalName,
    AnimSkeletalSkel, AnimSpeed, AnimPlayControl, AnimDelayTime}.
  - Their solids (0x80134000) are in the stream's library section X0 (2400); track_pack.py bakes
    only the scenery, so nothing drew them. Their rigid anims (0x00E34010) are in
    Global/INGAMEB.BUN: Rotate_360_q, XOu_TrolleyA_01_t/_q, XO_PlaneA_1b_01_t/_q,
    XO_Train_FlatbedA_1b_3001_t/_q, ... (one channel each, on the anim's bone 1).
  - The placement is read at run time from the race's TRACKB (worldobj.c), so this file holds
    only what the TRACKB lacks: the models and the anims, by hash.

PROPS.BIN (little endian, blocks 4-aligned):
  'WOBJ', u32 version 1, u32 nModel, u32 nAnim
  model x nModel: u32 hash, u32 nfscBytes, nfsc (baked, as tools/scene_pack.py's), pad
  anim  x nAnim:  u32 hash, u32 channel (0 t, 1 q, 2 s), u32 nFrames, nFrames x f32[4]
                  (t / s: xyz 0; q: xyzw) -- one an anim frame (30 a second)

usage: python tools/worldobj_pack.py [--pc "PC Files"] --out-dir <game>/TRACKS/<stream> --stream L1RA
"""
import argparse
import glob
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "eagl"))
import jdlz  # noqa: E402
import nis_pack as npk  # noqa: E402
import nisanim as na  # noqa: E402
import scene_pack as sp  # noqa: E402
import track_pack as tp  # noqa: E402
from niself import chunks  # noqa: E402

MAGIC = b"WOBJ"
VERSION = 1
WO_TAG = 0x0003B300
WO_SIZE = 0xA0


def bhash(s):
    h = 0xFFFFFFFF
    for c in s.encode():
        h = (h * 33 + c) & 0xFFFFFFFF
    return h


# The record types WorldEntity's factory spawns for cohort 0 (CreateWorldEntity's table).
TYPES = {bhash(n): n for n in ("WorldObject", "Trolley", "TrainEngine", "TrainCar")}


def records(pc, race):
    """TRACKB<race>'s cohort-0 world objects (record bytes)."""
    path = sp.find_ci(pc, "Tracks/TRACKB%d.lzc" % race)
    b = jdlz.decompress(open(path, "rb").read())[0]
    out = []
    chunks(b, 0, len(b), 0, out)
    res = []
    for _dp, cid, off, size in out:
        if cid != WO_TAG:
            continue
        q = (off + 8 + 15) & ~15
        for i in range((size - (q - (off + 8))) // WO_SIZE):
            r = b[q + i * WO_SIZE:q + (i + 1) * WO_SIZE]
            typ, coh = struct.unpack_from("<I", r, 0)[0], struct.unpack_from("<I", r, 0xC)[0]
            if coh == 0 and typ in TYPES:
                res.append(r)
    return res


def sample_anim(d, m, channel):
    """The anim's bone-1 channel at each whole frame."""
    frames = na.u16(d, m + 0xA) if na.u16(d, m) == 0xF else 1
    out = []
    for f in range(frames):
        pose = [0.0] * (12 * 32)
        for i in range(32):
            pose[i * 12:i * 12 + 12] = [1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0]
        na.eval_map(d, m, float(f), pose)
        b = pose[12:24]
        if channel == 0:
            out.append(b[8:11] + [0.0])
        elif channel == 1:
            q = b[4:8]
            n = sum(c * c for c in q) ** 0.5 or 1.0
            out.append([c / n for c in q])
        else:
            out.append(b[0:3] + [0.0])
    return out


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
    recs = {r: records(a.pc, r) for r in sorted(races)}
    want_models, want_anims = [], []
    for r in sorted(recs):
        for rec in recs[r]:
            mh = struct.unpack_from("<I", rec, 0x50)[0]
            if mh and mh not in want_models:
                want_models.append(mh)
            for k, ah in enumerate(struct.unpack_from("<3I", rec, 0x80)):
                if ah and (ah, k) not in want_anims:
                    want_anims.append((ah, k))
    dst = os.path.join(a.out_dir, "PROPS.BIN")
    if not want_models:
        if os.path.isfile(dst):
            os.remove(dst)
        print("%s: no world objects" % a.stream)
        return 0

    # The solids: the region's sections, then each race's own (track_pack.py's order).
    region = open(region_path, "rb").read()
    sections = [region[off:off + ln] for _n, _num, fi, off, ln in tp.read_section_table(races[min(races)])
                if fi == tp.FILE_REGION]
    for r in sorted(races):
        mine = [t for t in tp.read_section_table(races[r]) if t[2] == tp.FILE_TRACK]
        if mine:
            tr = open(sp.find_ci(a.pc, "Tracks/STREAM%s_%d.BUN" % (a.stream, r)), "rb").read()
            sections += [tr[off:off + ln] for _n, _num, _fi, off, ln in mine]
    solids = {}
    for d in sections:
        for h, so in sp.parse_solids(d, by_hash=True).items():
            solids.setdefault(h, so)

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
    for mh in want_models:
        s = solids.get(mh)
        if s:
            need.update(th for th in s["textures"] if th)
    tex.index(need)

    out = bytearray()
    nm = 0
    for mh in want_models:
        if mh not in solids:
            print("  model %08x not in the stream -- left out" % mh)
            continue
        blob, (nv, nt, nb, ntex, _bmin, _bmax) = sp.build({mh: solids[mh]}, [mh], tex.have, a.max_texture, False)
        out += struct.pack("<II", mh, len(blob)) + blob
        out += b"\0" * (-len(out) % 4)
        nm += 1
        if a.verbose:
            print("  %08x %-28s v=%d tri=%d batches=%d tex=%d" % (mh, solids[mh].get("name", "?"), nv, nt, nb, ntex))
    banks = npk.banks(open(sp.find_ci(a.pc, "Global/INGAMEB.BUN"), "rb").read())
    by_hash = {bhash(k): k for k in banks}
    nanim = 0
    for ah, k in want_anims:
        name = by_hash.get(ah)
        if not name:
            print("  anim %08x not in INGAMEB -- left out (CreateFnAnimFromNamehash finds nothing either)" % ah)
            continue
        d, m = banks[name]
        keys = sample_anim(d, m, k)
        out += struct.pack("<III", ah, k, len(keys))
        for v in keys:
            out += struct.pack("<4f", *v)
        nanim += 1
        if a.verbose:
            print("  anim %08x %-30s channel %d, %d frames" % (ah, name, k, len(keys)))
    blob = MAGIC + struct.pack("<III", VERSION, nm, nanim) + bytes(out)
    os.makedirs(a.out_dir, exist_ok=True)
    nrec = sum(len(v) for v in recs.values())
    if os.path.isfile(dst) and open(dst, "rb").read() == blob:
        print("%s: PROPS.BIN is current (%d models, %d anims, %d records)" % (a.stream, nm, nanim, nrec))
        return 0
    with open(dst + ".tmp", "wb") as f:
        f.write(blob)
    os.replace(dst + ".tmp", dst)
    print("%s: wrote PROPS.BIN: %d models, %d anims for %d records in %d races, %d bytes" % (
        a.stream, nm, nanim, nrec, len(races), len(blob)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
