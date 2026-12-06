#!/usr/bin/env python3
"""Packs the NIS scenes' people -- the NISCrowd and NISFlagGirl WorldObjects -- into
GLOBAL/NISCROWD.BIN for the 3DS (TASKS.md #104; docs/retail_nis_crowd.md has the retail side).

Retail (SpeedPS.elf):
  - The people are WorldObjectInfo records (chunk 0x0003B300 of every Tracks/TRACKB*.lzc, 0xA0
    each) whose +0x0C cohort is a NIS scene's section (2301..2338): LaunchCohort 0x8017ffb4
    spawns them when ActivateNis loads the scene. Type +0 NISCrowd 0x4186BFA8 / NISFlagGirl
    0x59EEB6B1; +0x10 the placement (scene-relative); +0x50 the model per LOD; +0x8C the skinned
    anim, +0x90 the skeleton, +0x94 the anim speed, +0x98 flags, +0x9C CAnimCtrl +0x68.
  - Their solids (0x80134000) and `*_s` anims (0x00E34010) are in the scene's section of the
    region stream, the textures in section 2300 (W0); the skeletons Bip01..Bip07 are 0x00E34009
    in Global/INGAMEB.BUN.
  - AnimationMover (0x80181240) gives a skinned one CAnimCtrl speed = (info speed or 1) x 0.5,
    and flags 0x11 when the info's are 0 (else info | 1). AdvanceAnimTime 0x800856ac: frame +=
    dt x speed x 30; flag 0x10 loops to 0 past the end, 0x20 stops at it, 0x40 ping-pongs
    (holding +0x68 frames at the end), 0x80 is frozen.

The solids are the same skinned meshes NFSU2-3DS's crowd uses (60-byte vertex: pos, normal,
D3DCOLOR, uv, three weights, three palette slots as floats; a subset's bone palette at +0x21),
so its tools/crowd_pack.py's skinning table and baking are reused (tools/eagl/skel.py, nisanim).
UG1's skeletons differ in their numbers: centimetre bind translations and identity inverse
binds (metre_skeleton converts them).

NISCROWD.BIN (little endian, blocks 4-aligned):
  'NCRW', u32 version 1, u32 nScene, nScene x {u32 section, u32 offset, u32 bytes}
  scene: 'CRWD', u32 1, u32 nModel, nSkel, nAnim, nEnt
    model x nModel: u32 hash, u32 skel index, u32 nVerts, u32 nfscBytes, nfsc (lit, as
                    tools/car_pack.py's), pad, then nVerts x {u8 bone[3], u8 0, f32 w[3]}
    skel  x nSkel:  u32 hash, u32 nBones, nBones x {s32 parent, f32 ib[16], f32 q[4], f32 t[3]}
    anim  x nAnim:  u32 hash, u32 nBones, u32 nKeys (one an anim frame), nKeys x nBones x
                    {s16 q[4] (x 32767), f32 t[3]}
    ent   x nEnt:   u32 type hash, s32 model, s32 skel, s32 anim, u32 CAnimCtrl flags, f32 m[12]
                    (rows 0..3, xyz), f32 CAnimCtrl speed (x 0.5 applied), f32 +0x68

usage: python tools/crowd_pack.py [--pc "PC Files"] --out <gamedir> [--max-texture 64]
"""
import argparse
import glob
import os
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "eagl"))
import jdlz  # noqa: E402
import nis_pack as npk  # noqa: E402
import scene_pack as sp  # noqa: E402
import track_pack as tp  # noqa: E402
import nisanim as na  # noqa: E402
import skel as skelmod  # noqa: E402
from niself import chunks  # noqa: E402

WO_TAG = 0x0003B300
WO_SIZE = 0xA0
NISCROWD = 0x4186BFA8
NISFLAGGIRL = 0x59EEB6B1
PEOPLE = (NISCROWD, NISFLAGGIRL)
SKIN_SPEED = 0.5      # DAT_8028561c
SHADING_LIT = 0
W0 = 2300
BIND_UNITS = 100.0     # the skeletons' bind translations are centimetres


def norm_q(q):
    n = sum(c * c for c in q) ** 0.5 or 1.0
    return [c / n for c in q]


def _qmat(q):
    x, y, z, w = norm_q(q)
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)],
                     [2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)],
                     [2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)]])


def metre_skeleton(bones):
    """UG1's 0x00E34009 bones hold the bind pose's translations in centimetres and identity inverse
    binds (NFSU2's hold real ones); the solids and the `*_s` anims are in metres. The bind pose
    to metres, and each bone's inverse bind its global bind matrix's inverse (row vectors:
    global = local x parent's)."""
    out, glob_ = [], []
    for bn in bones:
        t = [c / BIND_UNITS for c in bn["t"][:3]] + [0.0]
        L = np.eye(4)
        L[:3, :3] = _qmat(bn["q"])
        L[3, :3] = t[:3]
        G = L @ glob_[bn["parent"]] if bn["parent"] >= 0 else L
        glob_.append(G)
        out.append(dict(bn, t=t, ib=np.linalg.inv(G)))
    return out


def world_objects(pc, trackb):
    """cohort -> [record bytes] for the people in a TRACKB: the NISCrowd / NISFlagGirl records, and
    any other skinned one (skinned anim +0x8C and skeleton +0x90 set) in a NIS cohort -- scene
    2325's girl is a plain WorldObject (the only one in all the TRACKBs; no NISdj / NISProp
    record exists)."""
    path = sp.find_ci(pc, "Tracks/%s" % trackb)
    b = open(path, "rb").read()
    if path.lower().endswith(".lzc"):
        b = jdlz.decompress(b)[0]
    out = []
    chunks(b, 0, len(b), 0, out)
    res = {}
    for _dp, cid, off, size in out:
        if cid != WO_TAG:
            continue
        q = (off + 8 + 15) & ~15
        for i in range((size - (q - (off + 8))) // WO_SIZE):
            r = b[q + i * WO_SIZE:q + (i + 1) * WO_SIZE]
            typ, coh = struct.unpack_from("<I", r, 0)[0], struct.unpack_from("<I", r, 0xC)[0]
            skinned = all(struct.unpack_from("<II", r, 0x8C))
            if (typ in PEOPLE or skinned) and npk.FIRST <= coh <= npk.LAST:
                res.setdefault(coh, []).append(r)
    return res


def skinned_solids(d):
    """hash -> dict(name, verts (60-byte tuples), indices, subsets [(first, count, texSlot,
    flags, matSlot, palette)], textures, materials) for the scene's solids."""
    res = {}
    for c0, p0, s0 in sp.kids(d, 0, len(d)):
        if c0 != 0x80134000:
            continue
        for c, p, s in sp.kids(d, p0, p0 + s0):
            if c != 0x80134010:
                continue
            solid = {"textures": [], "materials": []}
            mesh = {}
            for c2, p2, s2 in sp.kids(d, p, p + s):
                if c2 == 0x134011:
                    rp = sp.tail(p2, s2, sp.PART_RECORD_SIZE, "part record")
                    solid["hash"] = struct.unpack_from("<I", d, rp + 0x10)[0]
                    solid["name"] = d[rp + 0x94:rp + 0x94 + 28].split(b"\0")[0].decode("ascii")
                elif c2 == 0x134012:
                    q = p2 + s2 % 8
                    solid["textures"] = [struct.unpack_from("<I", d, q + i)[0] for i in range(0, s2 - s2 % 8, 8)]
                elif c2 == 0x134013:
                    q = p2 + s2 % 8
                    solid["materials"] = [struct.unpack_from("<I", d, q + i)[0] for i in range(0, s2 - s2 % 8, 8)]
                elif c2 == 0x80134100:
                    for c3, p3, s3 in sp.kids(d, p2, p2 + s2):
                        mesh[c3] = (p3, s3)
            if 0x134900 not in mesh or "hash" not in solid:
                continue
            hp = sp.tail(*mesh[0x134900], sp.MESH_HEADER_SIZE, "mesh header")
            nsub = struct.unpack_from("<I", d, hp + 0x10)[0]
            ntri = struct.unpack_from("<I", d, hp + 0x24)[0]
            nvert = struct.unpack_from("<I", d, hp + 0x34)[0]
            vp = sp.tail(*mesh[0x134B01], nvert * 60, "vertices")
            if (mesh[0x134B01][1] - (vp - mesh[0x134B01][0])) != nvert * 60:
                continue
            solid["verts"] = [struct.unpack_from("<6fI8f", d, vp + i * 60) for i in range(nvert)]
            q = sp.tail(*mesh[0x134B02], nsub * sp.SUBSET_STRIDE, "subsets")
            subs = []
            for i in range(nsub):
                r = d[q + i * sp.SUBSET_STRIDE:q + (i + 1) * sp.SUBSET_STRIDE]
                subs.append((struct.unpack_from("<I", r, 0x34)[0], struct.unpack_from("<I", r, 0x0C)[0],
                             struct.unpack_from("<I", r, 0x1C)[0], struct.unpack_from("<I", r, 0x38)[0],
                             r[0x20], list(r[0x21:0x21 + 19])))
            ip, isz = mesh[0x134B03]
            lead = 0
            while lead < isz - ntri * 6 and d[ip + lead] == 0x11:
                lead += 1
            solid["indices"] = list(struct.unpack_from("<%dH" % (ntri * 3), d, ip + lead))
            solid["subsets"] = subs
            res[solid["hash"]] = solid
    return res


def model_blob(s, textures, nbones, maxdim, log):
    V = s["verts"]
    skin = [None] * len(V)
    clash = bad = 0
    for first, cnt, _ts, _fl, _ms, pal in s["subsets"]:
        for vi in set(s["indices"][first:first + cnt]):
            v = V[vi]
            bi = []
            for k in range(3):
                slot = int(v[12 + k])
                b = pal[slot] if slot < len(pal) else 0
                if b >= nbones:
                    bad += 1
                    b = 0
                bi.append(b)
            w = [max(0.0, v[9 + k]) for k in range(3)]
            t = sum(w) or 1.0
            ent = (tuple(bi), tuple(x / t for x in w))
            if skin[vi] is not None and skin[vi][0] != ent[0]:
                clash += 1
            skin[vi] = ent
    skin = [e or ((0, 0, 0), (1.0, 0.0, 0.0)) for e in skin]
    verts = []
    bbmin, bbmax = [1e30] * 3, [-1e30] * 3
    for v in V:
        x, y, z, nx, ny, nz = v[0:6]
        verts.append((x, y, z, nx, ny, nz, v[7], -v[8]))
        for k, c in enumerate((x, y, z)):
            bbmin[k] = min(bbmin[k], c)
            bbmax[k] = max(bbmax[k], c)
    tex_order, tex_index, batches = [], {}, []
    for first, cnt, slot, flags, mslot, _pal in s["subsets"]:
        th = s["textures"][slot] if slot < len(s["textures"]) else 0
        ti = -1
        if th in textures:
            if th not in tex_index:
                tex_index[th] = len(tex_order)
                tex_order.append(th)
            ti = tex_index[th]
        else:
            log("    %s: texture 0x%08x missing -- its subset is not drawn" % (s["name"], th))
        mat = s["materials"][mslot] if mslot < len(s["materials"]) else 0
        packed = (ti & 0xFFFF) | ((flags & 0xFFFF) << 16)
        batches.append((first, cnt, packed - (1 << 32) if packed & 0x80000000 else packed, mat))
    entries, blob = [], bytearray()
    for th in tex_order:
        _n, _w, _h, img, rec = textures[th]
        img = sp.box_downscale(img, maxdim)
        fmt, px, maxlvl = sp.encode_texture_chain(img, rgba8=False)
        entries.append((th, img.shape[1], img.shape[0], fmt | (maxlvl << 8), len(blob), sp.texture_material(rec)))
        blob += px
    nfsc = sp.pack_nfsc(entries, bytes(blob), batches, verts, s["indices"], bbmin, bbmax, SHADING_LIT)
    return nfsc, skin, clash, bad


def bake_anim(d, m, bones):
    frames = na.u16(d, m + 0xA) if na.u16(d, m) == 0xF else 1
    keys = []
    for f in range(frames):
        pose = [0.0] * (12 * max(32, len(bones)))
        for i, bn in enumerate(bones):
            pose[i * 12:i * 12 + 12] = list(bn["scale"]) + [1.0] + list(bn["q"]) + list(bn["t"][:3]) + [0.0]
        na.eval_map(d, m, float(f), pose)
        keys.append([(norm_q(pose[i * 12 + 4:i * 12 + 8]), pose[i * 12 + 8:i * 12 + 11]) for i in range(len(bones))])
    return keys


def pad4(buf):
    while len(buf) % 4:
        buf.append(0)


def q16(c):
    return max(-32767, min(32767, int(round(c * 32767.0))))


def pack_scene(num, d, textures, sks, people, maxdim, log):
    solids = skinned_solids(d)
    an = npk.banks(d)
    anim_by_hash = {npk.bhash(k): k for k in an}
    skel_index = {npk.bhash(nm): i for i, (_o, nm, _h, _b) in enumerate(sks)}
    models, anims, ents, skels_used = [], [], [], []
    missing = set()
    for r in people:
        typ = struct.unpack_from("<I", r, 0)[0]
        mat = struct.unpack_from("<16f", r, 0x10)
        model_h = struct.unpack_from("<I", r, 0x50)[0]
        skin_h, skel_h = struct.unpack_from("<II", r, 0x8C)
        speed = struct.unpack_from("<f", r, 0x94)[0]
        flags, delay = struct.unpack_from("<II", r, 0x98)
        if model_h not in solids or skel_h not in skel_index:
            missing.add("model %08x skel %08x" % (model_h, skel_h))
            continue
        sk = skel_index[skel_h]
        if sk not in skels_used:
            skels_used.append(sk)
        mi = next((i for i, (h, s) in enumerate(models) if h == model_h and s == sk), -1)
        if mi < 0:
            models.append((model_h, sk))
            mi = len(models) - 1
        ai = -1
        aname = anim_by_hash.get(skin_h)
        if aname:
            key = (aname, sk)
            if key not in anims:
                anims.append(key)
            ai = anims.index(key)
        elif skin_h:
            missing.add("anim %08x" % skin_h)
        # AnimationMover's CAnimCtrl flags (0x80181240): skinned, flags 0 -> 0x11, else | 1.
        cflags = 0x11 if not (flags & 0xF0) else (flags & 0xF0) | 1
        ents.append((typ, mi, sk, ai, cflags, [mat[r_ * 4 + c] for r_ in range(4) for c in range(3)],
                     (speed or 1.0) * SKIN_SPEED, float(delay)))
    if not ents:
        return None
    remap = {sk: i for i, sk in enumerate(skels_used)}
    out = bytearray(b"CRWD" + struct.pack("<IIIII", 1, len(models), len(skels_used), len(anims), len(ents)))
    verts = 0
    for h, sk in models:
        s = solids[h]
        nfsc, skin, clash, bad = model_blob(s, textures, len(sks[sk][3]), maxdim, log)
        out += struct.pack("<IIII", h, remap[sk], len(skin), len(nfsc)) + nfsc
        pad4(out)
        for bi, w in skin:
            out += struct.pack("<BBBB3f", bi[0], bi[1], bi[2], 0, *w)
        verts += len(skin)
        if clash or bad:
            log("    %s: %d palette clashes, %d bones past the skeleton" % (s["name"], clash, bad))
    for sk in skels_used:
        _o, nm, _h, bones = sks[sk]
        out += struct.pack("<II", npk.bhash(nm), len(bones))
        for bn in bones:
            out += struct.pack("<i", bn["parent"]) + struct.pack("<16f", *bn["ib"].reshape(16).tolist())
            out += struct.pack("<4f", *norm_q(bn["q"])) + struct.pack("<3f", *bn["t"][:3])
    nkeys = 0
    for aname, sk in anims:
        bd, m = an[aname]
        bones = sks[sk][3]
        keys = bake_anim(bd, m, bones)
        nkeys += len(keys)
        out += struct.pack("<III", npk.bhash(aname), len(bones), len(keys))
        for row in keys:
            for q, t in row:
                out += struct.pack("<4h3f", *[q16(c) for c in q], *t)
    for e in ents:
        out += struct.pack("<IiiiI", e[0], e[1], remap[e[2]], e[3], e[4]) +struct.pack("<12f", *e[5]) + struct.pack("<ff", e[6], e[7])
    log("  %d: %d people (%d flag girls), %d models (%d verts), %d skeletons, %d anims (%d keys), %d bytes%s" % (
        num, len(ents), sum(1 for e in ents if e[0] == NISFLAGGIRL), len(models), verts, len(skels_used),
        len(anims), nkeys, len(out), ("; missing " + ", ".join(sorted(missing))) if missing else ""))
    return bytes(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pc", default=tp.PC)
    ap.add_argument("--out", required=True, help="the game folder: writes GLOBAL/NISCROWD.BIN")
    ap.add_argument("--stream", default="L1RA", help="the region stream to read W0..W38 from")
    ap.add_argument("--trackb", default="TRACKB1001.lzc", help="the TRACKB whose WorldObjects to use")
    ap.add_argument("--max-texture", type=int, default=64)
    ap.add_argument("--only", type=int, default=0, help="one scene (a test)")
    ap.add_argument("-q", action="store_true")
    a = ap.parse_args()
    log = (lambda s: None) if a.q else print
    region_path = sp.find_ci(a.pc, "Tracks/STREAM%s.BUN" % a.stream)
    races = tp.stream_races(a.pc, os.path.getsize(region_path))
    region = open(region_path, "rb").read()
    tab = tp.read_section_table(races[min(races)])
    secs = {num: region[off:off + ln] for _n, num, fi, off, ln in tab
            if fi == tp.FILE_REGION and W0 <= num <= npk.LAST}
    textures = {}
    if W0 in secs:
        sp.load_tpk(secs[W0], textures)
    sks = [(o, nm, h, metre_skeleton(bones))
           for o, nm, h, bones in skelmod.skeletons(open(sp.find_ci(a.pc, "Global/INGAMEB.BUN"), "rb").read())]
    wo = world_objects(a.pc, a.trackb)
    log("crowd: %d textures in W0, %d skeletons, %d scenes with people in %s" % (
        len(textures), len(sks), len(wo), a.trackb))
    scenes = []
    for num in sorted(secs):
        if num == W0 or num not in wo or (a.only and num != a.only):
            continue
        tex = dict(textures)
        sp.load_tpk(secs[num], tex)
        blob = pack_scene(num, secs[num], tex, sks, wo[num], a.max_texture, log)
        if blob:
            scenes.append((num, blob))
    out = bytearray(b"NCRW" + struct.pack("<II", 1, len(scenes)))
    off = len(out) + 12 * len(scenes)
    for num, blob in scenes:
        out += struct.pack("<III", num, off, len(blob))
        off += len(blob)
    for _num, blob in scenes:
        out += blob
    dst = os.path.join(a.out, "GLOBAL", "NISCROWD.BIN")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.isfile(dst) and open(dst, "rb").read() == bytes(out):
        log("%s is current (%d scenes, %d bytes)" % (dst, len(scenes), len(out)))
        return 0
    with open(dst + ".tmp", "wb") as f:
        f.write(out)
    os.replace(dst + ".tmp", dst)
    log("wrote %s: %d scenes, %d bytes" % (dst, len(scenes), len(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
