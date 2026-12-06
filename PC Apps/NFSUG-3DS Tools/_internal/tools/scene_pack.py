#!/usr/bin/env python3
"""FrontB's front-end solids -> .nfsc scene models for the 3DS (TASKS.md #93).

New for NFSUG-3DS. The output is NFSU2-3DS's .nfsc v3 container (the texture, batch and vertex
layout its tools/car_pack.py pack_nfsc writes, and 3DS Files/source/model3d.h reads), so the
texture encoders and pack_nfsc below are copied from NFSU2-3DS tools/car_pack.py and the DXT
decode from NFSU2-3DS tools/dxt_transcode.py (rewritten over numpy for speed). The UG1 reader
is new: UG1's SolidList differs from UG2's in its record sizes.

What retail draws behind the main menu (Speed.elf; TASKS.md #93 has the addresses):
- MiniWorld::Init 0x800bae3c loads two sets of ten road pieces, "TRFE_ROAD02" and
  "TRFE_ROAD02_01".."_09", each with the suffixes "_A" (main view), "_Z" and "_Y" (the
  reflection and envmap views). Render 0x800bb828 draws the "_A" models of each piece with an
  identity matrix moved to (-x, PositionY, PositionZ). So FE_ROAD.nfsc is the "_A" pieces, in
  solid space (no part matrix is applied: eModel renders the solid with the matrix it is given).
  TRFE_ROAD02_01_A is not in FrontB, so retail draws nothing for piece 1 either.
- StuffSky 0x801772c0 draws "SKYDOME" with SkydomeLocalWorld, which SkyInitModel 0x80177054
  leaves at identity when no scenery instance names it (none does in the front end). That is
  FE_SKYDOME.nfsc.
- GarageMainScreen::HandleRender 0x800bee60 draws "PLATFORM" only when MiniWorldEnabled is 0;
  it is 1, so the platform is not packed.

UG1 SolidList (FrontB.lzc, chunk 0x80134000; checked against the data 2026-11-12):
- 0x80134010 one solid:
  - 0x134011 the part record, 176 bytes, at the END of the payload (0x11 filler leads):
    +0x10 bStringHash(name), +0x14 polygon count, +0x20/+0x30 bbox, +0x40 matrix, +0x94 name.
  - 0x134012 texture hashes, 8-byte records {hash, 0}, after size%8 filler.
  - 0x80134100 the mesh: 0x134900 header (64 bytes at the end: numSubsets +0x10, numTris
    +0x24, numVerts +0x34), 0x134B01 vertices (24 bytes: pos3, D3DCOLOR, uv2), 0x134B02
    subsets (60 bytes: indexCount +0x0c, texSlot +0x1c, firstIndex +0x34, flags +0x38),
    0x134B03 u16 triangle-list indices. Each leaf's data sits at its end, after 0x11 filler.
Textures: FRONTEND/ROAD_SEGMENT.BIN (an uncompressed TPK) and GLOBAL/GLOBALB.LZC.

The D3DCOLOR RGB is the baked lighting; it goes into the vertex's second float3 (the
SHADING_BAKED convention NFSU2-3DS's scene_pack.py set up). Retail's value 0x80 is "1.0" (the
GameCube TEV and the PC's MODULATE2X both double it), so the runtime doubles it too.

usage:
    python tools/scene_pack.py --out-dir <gamedir>/FRONTEND [--max-texture 128] [-v]
    python tools/scene_pack.py --list          # every solid in FrontB, and its texture hashes
"""
import argparse
import os
import struct
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import jdlz  # noqa: E402

PC = os.path.join(ROOT, "PC Files")

# ------------------------------------------------------------------ chunks


def kids(buf, p, q):
    while p + 8 <= q:
        c, s = struct.unpack_from("<II", buf, p)
        yield c, p + 8, s
        p += 8 + s


def bstring_hash(s):
    """bStringHash (Speed.elf): h = h*33 + c from 0xFFFFFFFF."""
    h = 0xFFFFFFFF
    for ch in s.encode("ascii"):
        h = (h * 33 + ch) & 0xFFFFFFFF
    return h


def jdlz_block(b):
    r = jdlz.decompress(b)
    if isinstance(r, tuple):
        r = next(x for x in r if isinstance(x, (bytes, bytearray)))
    return bytes(r)


def load_lzc(path):
    return jdlz_block(open(path, "rb").read())


def find_ci(base, rel):
    cur = base
    for part in rel.split("/"):
        hit = next((n for n in os.listdir(cur) if n.lower() == part.lower()), None)
        if hit is None:
            raise SystemExit("missing: " + rel)
        cur = os.path.join(cur, hit)
    return cur


# ------------------------------------------------------------------ solids

PART_RECORD_SIZE = 176
MESH_HEADER_SIZE = 64
VERTEX_STRIDE = 24
SUBSET_STRIDE = 60


def tail(p, s, n, what):
    """A leaf's data: its last n bytes, after 0x11 filler."""
    if n > s:
        raise SystemExit("%s: %d bytes wanted, leaf is %d" % (what, n, s))
    return p + s - n


def mesh_fits(d, mesh, nsub, ntri, nvert, stride):
    """carbuild.c parse_solid()'s checks: the three leaves are there and hold what the mesh
    header gives, and no index is past the vertex count."""
    if 0x134B01 not in mesh or 0x134B02 not in mesh or 0x134B03 not in mesh or nvert > 65535:
        return False
    if nvert * stride > mesh[0x134B01][1] or nsub * SUBSET_STRIDE > mesh[0x134B02][1]:
        return False
    ip, isz = mesh[0x134B03]
    if ntri * 6 > isz:
        return False
    lead = 0
    while lead < isz - ntri * 6 and d[ip + lead] == 0x11:
        lead += 1
    idx = struct.unpack_from("<%dH" % (ntri * 3), d, ip + lead)
    return not idx or max(idx) < nvert


def parse_solids(d, stride=VERTEX_STRIDE, by_hash=False, bad=None):
    """name -> dict(hash, matrix, bbmin, bbmax, textures, materials, markers, verts, indices,
    subsets).

    `stride` 24 is the scenery's vertex (pos3, D3DCOLOR, uv2): verts are (x, y, z, colour, u, v).
    36 is a car's (pos3, normal3, D3DCOLOR, uv2; tools/car_pack.py): verts are
    (x, y, z, nx, ny, nz, u, v). Subsets are (firstIndex, indexCount, texSlot, flags,
    lightMaterialSlot); `materials` is the 0x134013 list of light material hashes.

    `by_hash` keys the dict by the solid's hash instead (NFSUG-3DS: a car's names are cut to 28
    characters, so the LODs of SKYLINE_KIT00_LEFT_SIDE_MIRROR_A..D all read "..._LEFT_SIDE_MIR").

    `bad` (NFSUG-3DS), when a list, collects the solids whose mesh does not fit its leaves and
    leaves them out instead of stopping: carbuild.c parse_solid() refuses those and the part is
    then looked for in the next GEOMETRY.BIN. Three of the SUPRA's LOD C headlights
    (SUPRA_STYLE02..04_HEADLIGHT_C) give more vertices than their vertex leaf holds."""
    out = {}
    for c0, p0, s0 in kids(d, 0, len(d)):
        if c0 != 0x80134000:
            continue
        for c, p, s in kids(d, p0, p0 + s0):
            if c != 0x80134010:
                continue
            solid = {"textures": [], "materials": []}
            mesh = {}
            for c2, p2, s2 in kids(d, p, p + s):
                if c2 == 0x134011:
                    rp = tail(p2, s2, PART_RECORD_SIZE, "part record")
                    solid["hash"] = struct.unpack_from("<I", d, rp + 0x10)[0]
                    # +0x0c: the solid's flags (NFSUG-3DS; 0x00400000 is GC eSolid flag 0x40, the
                    # wet road that takes the reflection: tools/track_pack.py ROAD_FLAG).
                    solid["flags"] = struct.unpack_from("<I", d, rp + 0x0c)[0]
                    solid["matrix"] = struct.unpack_from("<16f", d, rp + 0x40)
                    solid["bbmin"] = struct.unpack_from("<3f", d, rp + 0x20)
                    solid["bbmax"] = struct.unpack_from("<3f", d, rp + 0x30)
                    solid["name"] = d[rp + 0x94:rp + 0x94 + 28].split(b"\0")[0].decode("ascii")
                elif c2 == 0x13401A:
                    # Position markers, 0x50 bytes each: u32 name hash, the 4x4 at +0x10.
                    solid["markers"] = [(struct.unpack_from("<I", d, r)[0],
                                         struct.unpack_from("<16f", d, r + 0x10))
                                        for r in range(p2 + s2 % 0x50, p2 + s2, 0x50)]
                elif c2 == 0x134012:
                    tp = p2 + s2 % 8
                    solid["textures"] = [struct.unpack_from("<I", d, tp + i)[0]
                                         for i in range(0, s2 - s2 % 8, 8)]
                elif c2 == 0x134013:
                    tp = p2 + s2 % 8
                    solid["materials"] = [struct.unpack_from("<I", d, tp + i)[0]
                                          for i in range(0, s2 - s2 % 8, 8)]
                elif c2 == 0x80134100:
                    for c3, p3, s3 in kids(d, p2, p2 + s2):
                        mesh[c3] = (p3, s3)
            if 0x134900 in mesh:
                hp = tail(*mesh[0x134900], MESH_HEADER_SIZE, "mesh header")
                nsub = struct.unpack_from("<I", d, hp + 0x10)[0]
                ntri = struct.unpack_from("<I", d, hp + 0x24)[0]
                nvert = struct.unpack_from("<I", d, hp + 0x34)[0]
                if bad is not None and not mesh_fits(d, mesh, nsub, ntri, nvert, stride):
                    bad.append(solid)
                    continue
                vp = tail(*mesh[0x134B01], nvert * stride, "vertices")
                verts = []
                for i in range(nvert):
                    b = vp + i * stride
                    if stride == 36:
                        x, y, z, nx, ny, nz, _col, u, v = struct.unpack_from("<6fI2f", d, b)
                        verts.append((x, y, z, nx, ny, nz, u, v))
                    else:
                        x, y, z, col, u, v = struct.unpack_from("<3fI2f", d, b)
                        verts.append((x, y, z, col, u, v))
                sp = tail(*mesh[0x134B02], nsub * SUBSET_STRIDE, "subsets")
                subsets = []
                for i in range(nsub):
                    b = sp + i * SUBSET_STRIDE
                    subsets.append((struct.unpack_from("<I", d, b + 0x34)[0],
                                    struct.unpack_from("<I", d, b + 0x0c)[0],
                                    struct.unpack_from("<I", d, b + 0x1c)[0],
                                    struct.unpack_from("<I", d, b + 0x38)[0],
                                    struct.unpack_from("<I", d, b + 0x20)[0]))
                ip, isz = mesh[0x134B03]
                # The index leaf may end in alignment padding, so it is located from its
                # filler, not its end: 0x11 bytes then the indices.
                ipad = isz - ntri * 6
                lead = 0
                while lead < ipad and d[ip + lead] == 0x11:
                    lead += 1
                indices = list(struct.unpack_from("<%dH" % (ntri * 3), d, ip + lead))
                if indices and max(indices) >= nvert:
                    raise SystemExit("%s: index past the vertex count" % solid.get("name"))
                solid.update(verts=verts, indices=indices, subsets=subsets)
            out[solid.get("hash") if by_hash else solid.get("name")] = solid
    return out


# ------------------------------------------------------------------ textures

INFO_RECORD_SIZE = 0x7C
FORMAT_RECORD_SIZE = 0x20
PIXEL_LEAF_ALIGN = 16


def leaf_filler(d, p, s):
    """texpack.c leaf_filler(): the 0x11 run before the pixels, backed off to the last
    16-aligned position inside it."""
    pad = 0
    while pad < s and d[p + pad] == 0x11:
        pad += 1
    back = (p + pad) % PIXEL_LEAF_ALIGN
    if back <= pad:
        pad -= back
    return pad


def unpack565(c):
    r = (c >> 11) & 0x1F
    g = (c >> 5) & 0x3F
    b = c & 0x1F
    return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], -1)


def decode_dxt(px, w, h, dxt3):
    """DXT1/DXT3 -> RGBA8 (NFSU2-3DS dxt_transcode.py decode_dxt, over numpy)."""
    bw, bh = (w + 3) // 4, (h + 3) // 4
    bs = 16 if dxt3 else 8
    blk = np.frombuffer(px, np.uint8, bw * bh * bs).reshape(bw * bh, bs)
    col = blk[:, 8:] if dxt3 else blk
    c0 = col[:, 0].astype(np.uint32) | (col[:, 1].astype(np.uint32) << 8)
    c1 = col[:, 2].astype(np.uint32) | (col[:, 3].astype(np.uint32) << 8)
    bits = (col[:, 4].astype(np.uint32) | (col[:, 5].astype(np.uint32) << 8)
            | (col[:, 6].astype(np.uint32) << 16) | (col[:, 7].astype(np.uint32) << 24))
    p0, p1 = unpack565(c0).astype(np.int32), unpack565(c1).astype(np.int32)
    four = (c0 > c1) | dxt3   # DXT3's colour block always uses the 4-colour mode
    p2 = np.where(four[:, None], (2 * p0 + p1) // 3, (p0 + p1) // 2)
    p3 = np.where(four[:, None], (p0 + 2 * p1) // 3, 0)
    pal = np.stack([p0, p1, p2, p3], 1)                         # n,4,3
    alpha_pal = np.stack([np.full(len(c0), 255), np.full(len(c0), 255),
                          np.full(len(c0), 255), np.where(four, 255, 0)], 1)
    idx = (bits[:, None] >> (2 * np.arange(16, dtype=np.uint32))) & 3   # n,16
    rgb = np.take_along_axis(pal, idx[:, :, None].astype(np.int64), 1)  # n,16,3
    if dxt3:
        ab = blk[:, :8]
        a4 = np.stack([ab & 0xF, ab >> 4], -1).reshape(-1, 16).astype(np.int32)
        a = (a4 << 4) | a4
    else:
        a = np.take_along_axis(alpha_pal, idx.astype(np.int64), 1)
    rgba = np.concatenate([rgb, a[:, :, None]], -1).astype(np.uint8)  # n,16,4
    img = rgba.reshape(bh, bw, 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(bh * 4, bw * 4, 4)
    return img[:h, :w].copy()


COMPRESSED_RECORD_SIZE = 20


def load_tpk(d, out):
    """hash -> (name, w, h, rgba ndarray, record) for every texture in every TPK in d.

    A compressed TPK (the car TEXTURES.BINs) adds table 0x33310003: 20-byte records
    {hash, offset, compressed size, 0x100, 0}, one per texture, each pointing at a JDLZ
    block that holds that texture's pixels (and nothing else; the TextureInfo stays in
    0x33310004). The offset counts from the TPK chunk's header."""
    for c, p, s in kids(d, 0, len(d)):
        if c != 0xB3300000:
            continue
        info = fmt = None
        leaf = None
        packed = {}
        for c2, p2, s2 in kids(d, p, p + s):
            if c2 == 0xB3310000:
                for c3, p3, s3 in kids(d, p2, p2 + s2):
                    if c3 == 0x33310004:
                        info = (p3, s3 // INFO_RECORD_SIZE)
                    elif c3 == 0x33310005:
                        fmt = p3
                    elif c3 == 0x33310003:
                        for r in range(p3, p3 + s3 - COMPRESSED_RECORD_SIZE + 1, COMPRESSED_RECORD_SIZE):
                            th, off, csize = struct.unpack_from("<III", d, r)
                            off += p - 8
                            if d[off:off + 4] != b"JDLZ":
                                raise SystemExit("compressed TPK: no JDLZ block at 0x%x" % off)
                            packed[th] = (off, csize)
            elif c2 == 0xB3320000:
                for c3, p3, s3 in kids(d, p2, p2 + s2):
                    if c3 == 0x33320002:
                        leaf = p3 + leaf_filler(d, p3, s3)
        if info is None or (leaf is None and not packed):
            continue
        pal_cursor = 0
        for i in range(info[1]):
            r = info[0] + i * INFO_RECORD_SIZE
            rec = d[r:r + INFO_RECORD_SIZE]
            hsh, = struct.unpack_from("<I", rec, 0x24)
            place, = struct.unpack_from("<I", rec, 0x30)
            isize, = struct.unpack_from("<I", rec, 0x38)
            psize, = struct.unpack_from("<I", rec, 0x3C)
            w, h = struct.unpack_from("<HH", rec, 0x44)
            f = d[fmt + i * FORMAT_RECORD_SIZE + 0x14:fmt + i * FORMAT_RECORD_SIZE + 0x18] \
                if fmt is not None else b"DXT1"
            code = struct.unpack("<I", f)[0]
            pal_off = None
            if code == 0x29 and psize:
                pal_off = pal_cursor
                pal_cursor += psize
            if not isize or not w or not h:
                continue
            if packed:
                if hsh not in packed:
                    continue
                off, csize = packed[hsh]
                px = jdlz_block(d[off:off + csize])
                if code == 0x29:
                    # A packed P8 block (the VINYLS.BINs): the indices (isize: level 0 first,
                    # w x h, row-major, then the mips), 64 zero bytes, then the 256-entry BGRA
                    # palette at isize + 64 (the record's PalettePlacement - ImagePlacement).
                    if len(px) < isize + 64 + 1024:
                        continue
                    pal = np.frombuffer(px, np.uint8, 1024, isize + 64).reshape(256, 4)[:, [2, 1, 0, 3]]
                    img = pal[np.frombuffer(px, np.uint8, w * h)].reshape(h, w, 4)
                    name = rec[0x0C:0x24].split(b"\0")[0].decode("ascii", "replace")
                    out.setdefault(hsh, (name, w, h, img, rec))
                    continue
            else:
                px = d[leaf + place:leaf + place + isize]
            if len(px) < isize:
                continue
            if f in (b"DXT1", b"DXT3"):
                img = decode_dxt(px, w, h, f == b"DXT3")
            elif code == 0x15:
                img = np.frombuffer(px, np.uint8, w * h * 4).reshape(h, w, 4)[:, :, [2, 1, 0, 3]].copy()
            elif code == 0x29 and pal_off is not None:
                pal = np.frombuffer(d, np.uint8, 1024, leaf + pal_off).reshape(256, 4)[:, [2, 1, 0, 3]]
                img = pal[np.frombuffer(px, np.uint8, w * h)].reshape(h, w, 4)
            else:
                continue
            name = rec[0x0C:0x24].split(b"\0")[0].decode("ascii", "replace")
            out.setdefault(hsh, (name, w, h, img, rec))
    return out


def texture_material(rec):
    """NFSU2-3DS car_pack.texture_material(): the TPK render state as the .nfsc TexEntry
    `mat` (blend | usage<<2 | depth<<4 | order<<5). UG1's TextureInfo has the same fields
    (Speed.elf DWARF): RenderingOrder +0x51, AlphaUsageType +0x55, AlphaBlendType +0x56,
    bWriteZ +0x57."""
    order, usage, blend, wz = rec[0x51], rec[0x55], rec[0x56], rec[0x57]
    if blend not in (0, 1, 2):
        blend = 1
    usage = usage if usage in (0, 1, 2) else 2
    return (blend & 3) | ((usage & 3) << 2) | ((1 if wz else 0) << 4) | ((min(order, 7) & 7) << 5)


# ----------------------------------------------- encoders (NFSU2-3DS car_pack.py)

FMT_RGB565 = 0
FMT_RGBA4 = 1
FMT_RGBA8 = 2   # NFSUG-3DS
NFSC_VERSION = 3
SHADING_BAKED = 1


def box_downscale(img, maxdim):
    """car_pack.box_downscale: halve with a 2x2 box until both sides fit maxdim."""
    while img.shape[0] > maxdim or img.shape[1] > maxdim:
        h, w = img.shape[:2]
        nh, nw = max(1, h // 2), max(1, w // 2)
        if h == 1 or w == 1:
            ys = np.minimum(np.arange(nh * 2), h - 1)
            xs = np.minimum(np.arange(nw * 2), w - 1)
            img = img[ys][:, xs]
        a = img[:nh * 2, :nw * 2].astype(np.uint32).reshape(nh, 2, nw, 2, 4).sum((1, 3)) // 4
        img = a.astype(np.uint8)
    return img


def _morton_xy(i):
    x = (i & 1) | ((i >> 1) & 2) | ((i >> 2) & 4)
    y = ((i >> 1) & 1) | ((i >> 2) & 2) | ((i >> 3) & 4)
    return x, y


_TILE = np.zeros(64, np.int64)
for _i in range(64):
    _x, _y = _morton_xy(_i)
    _TILE[_y * 8 + _x] = _i


def encode_texture(img, opaque, rgba8=False):
    """car_pack.encode_texture: RGB565 when opaque, else RGBA4444 (RGBA8 with `rgba8`; NFSUG-3DS:
    a lit car texture's alpha scales its shine, tools/car_pack.py), PICA200-swizzled."""
    h, w = img.shape[:2]
    p = img.astype(np.uint16)
    if rgba8 and not opaque:
        q = img.astype(np.uint32)
        px32 = (q[..., 0] << 24) | (q[..., 1] << 16) | (q[..., 2] << 8) | q[..., 3]
        ys, xs = np.mgrid[0:h, 0:w]
        dst = ((ys >> 3) * (w // 8) + (xs >> 3)) * 64 + _TILE[(ys & 7) * 8 + (xs & 7)]
        out = np.zeros(w * h, np.uint32)
        out[dst.ravel()] = px32.ravel()
        return FMT_RGBA8, out.astype("<u4").tobytes()
    if opaque:
        px = ((p[..., 0] >> 3) << 11) | ((p[..., 1] >> 2) << 5) | (p[..., 2] >> 3)
        fmt = FMT_RGB565
    else:
        px = ((p[..., 0] >> 4) << 12) | ((p[..., 1] >> 4) << 8) | ((p[..., 2] >> 4) << 4) | (p[..., 3] >> 4)
        fmt = FMT_RGBA4
    ys, xs = np.mgrid[0:h, 0:w]
    dst = ((ys >> 3) * (w // 8) + (xs >> 3)) * 64 + _TILE[(ys & 7) * 8 + (xs & 7)]
    out = np.zeros(w * h, np.uint16)
    out[dst.ravel()] = px.ravel()
    return fmt, out.astype("<u2").tobytes()


def mip_max_level(w, h):
    m, lvl = min(w, h), 0
    while m > 8:
        m >>= 1
        lvl += 1
    return lvl


def encode_texture_chain(img, rgba8=False):
    """car_pack.encode_texture_chain: level 0 and every mip to 8x8, one format for all."""
    opaque = bool((img[..., 3] == 255).all())
    fmt, blob = encode_texture(img, opaque, rgba8)
    blob = bytearray(blob)
    h, w = img.shape[:2]
    maxlvl = mip_max_level(w, h)
    cur = img
    for _ in range(maxlvl):
        cur = box_downscale(cur, max(cur.shape[:2]) // 2)
        blob += encode_texture(cur, opaque, rgba8)[1]
    return fmt, bytes(blob), maxlvl


def pack_nfsc(tex_entries, tex_blob, batches, verts, indices, bbmin, bbmax, shading):
    """car_pack.pack_nfsc (no LOD split, no extra block)."""
    body = bytearray()
    for th, w, h, fmt, off, mat in tex_entries:
        body += struct.pack("<IHHHHI", th, w, h, fmt, mat, off)
    for (fi, ic, ti, fl) in batches:
        body += struct.pack("<IIiI", fi, ic, ti, fl)
    for v in verts:
        body += struct.pack("<8f", *v)
    ib = struct.pack("<%dH" % len(indices), *indices)
    body += ib + b"\0" * (-len(ib) % 4)
    tex_off = 0x40 + len(body)
    body += tex_blob
    hdr = struct.pack("<4sIIIII3f3fIIII", b"NFSC", NFSC_VERSION, len(tex_entries), len(batches),
                      len(verts), len(indices), *bbmin, *bbmax, tex_off, len(tex_blob), shading, 0)
    assert len(hdr) == 0x40
    return hdr + bytes(body)


# ------------------------------------------------------------------ build


def build(solids, names, textures, maxdim, verbose):
    verts, indices, batches = [], [], []
    tex_order, tex_index, unresolved = [], {}, {}
    bbmin, bbmax = [1e30] * 3, [-1e30] * 3
    for n in names:
        if n not in solids:
            if verbose:
                print("  %-22s not in FrontB (retail draws nothing for it)" % n)
            continue
        s = solids[n]
        base = len(verts)
        for (x, y, z, col, u, v) in s["verts"]:
            for i, c in enumerate((x, y, z)):
                bbmin[i] = min(bbmin[i], c)
                bbmax[i] = max(bbmax[i], c)
            r, g, b = ((col >> 16) & 0xFF) / 255.0, ((col >> 8) & 0xFF) / 255.0, (col & 0xFF) / 255.0
            verts.append((x, y, z, r, g, b, u, -v))   # V negated for the PICA200 (car_pack)
        ibase = len(indices)
        indices.extend(i + base for i in s["indices"])
        for (first, count, slot, flags, _mat) in s["subsets"]:
            th = s["textures"][slot] if slot < len(s["textures"]) else 0
            ti = -1
            if th in textures:
                if th not in tex_index:
                    tex_index[th] = len(tex_order)
                    tex_order.append(th)
                ti = tex_index[th]
            elif th:
                unresolved[th] = unresolved.get(th, 0) + 1
            batches.append((ibase + first, count, ti, flags))
        if verbose:
            print("  %-22s v=%-5d tri=%-5d subsets=%d" % (n, len(s["verts"]), len(s["indices"]) // 3,
                                                       len(s["subsets"])))
    if len(verts) > 65535:
        raise SystemExit("too many vertices for u16 indices: %d" % len(verts))
    entries, blob = [], bytearray()
    for th in tex_order:
        name, w, h, img, rec = textures[th]
        img = box_downscale(img, maxdim)
        if rec[0x56] == 0 and rec[0x55] != 1:
            # Opaque blend and no punch-through: the alpha is not coverage (the road art's
            # is a mask with AlphaUsageType 2), so it is dropped and the texture goes as
            # RGB565, as NFSU2-3DS does for its Showroom road (SHRM_ROAD).
            img = img.copy()
            img[..., 3] = 255
        fmt, px, maxlvl = encode_texture_chain(img)
        entries.append((th, img.shape[1], img.shape[0], fmt | (maxlvl << 8), len(blob),
                        texture_material(rec)))
        blob += px
        if verbose:
            print("  tex %08x %-24s %4dx%-4d -> %dx%d %s mips %d, mat 0x%02x" % (
                th, name, w, h, img.shape[1], img.shape[0],
                "RGB565" if fmt == FMT_RGB565 else "RGBA4444", maxlvl, texture_material(rec)))
    for th, k in unresolved.items():
        print("  texture %08x not found (%d batch(es); model3d.c draws them as nothing)" % (th, k))
    return pack_nfsc(entries, bytes(blob), batches, verts, indices, bbmin, bbmax, SHADING_BAKED), \
        (len(verts), len(indices) // 3, len(batches), len(entries), bbmin, bbmax)


# MiniWorld::Init 0x800bae3c: "TRFE_ROAD02", then "TRFE_ROAD02_%02d" 1..9, suffix "_A".
ROAD_PIECES = ["TRFE_ROAD02_A"] + ["TRFE_ROAD02_%02d_A" % i for i in range(1, 10)]
# The env map's faces (views 10-15) draw the "_Y" models: SetupRenderParameters 0x800bb6b4 picks
# model variant 2 for them (variant 0 "_A" for the main view, 1 "_Z" for views 4-5). Only
# TRFE_ROAD02_Y is in FrontB, so the faces see piece 0 and nothing of pieces 1-9.
ROAD_PIECES_Y = ["TRFE_ROAD02_Y"] + ["TRFE_ROAD02_%02d_Y" % i for i in range(1, 10)]
OUTPUTS = [("FE_ROAD.NFSC", ROAD_PIECES), ("FE_ROAD_Y.NFSC", ROAD_PIECES_Y),
           ("FE_SKYDOME.NFSC", ["SKYDOME"])]

# ------------------------------------------------------------------ light flares (#93 stage 3)
# The front end's road flares are not a light-flare chunk (0x80135100 is in the tracks only, and
# eRenderWorldLightFlares 0x801634dc draws only in game state 6): MiniWorld::Init 0x800bae3c
# makes one eLightFlare per ePositionMarker named bStringHash(piece + "_FLARE") in each piece's
# "_A" solid -- Type 9, Enabled, Flags 0, Position = the marker's row 3, Direction its row 2.
# In FrontB only TRFE_ROAD02_A has any (4, TRFE_ROAD02_FLARE 0x41c64b20). FE_ROAD.FLR holds them
# ("NFSF" v1: u32 count, u32 0, then 36-byte records {u32 type, u32 flags, f32 intensity,
# f32 pos[3], f32 dir[3]}; tools/car_pack.py writes the car's in the same layout).
# eLightFlareTextureNameHashes (0x802c2c84): HEADLIGHTFLAREINNER, HEADLIGHTFLAREOUTER,
# HEADLIGHTGLOW (GLOBALB's P8 textures, additive), in that order in FE_FLARES.NFSC (no geometry).
# NFSUG-3DS (Cars): SHADOWRAMP 0xbadb4475 (GLOBALB, 128x8) rides along for the race's car shadow
# (carshadow.c; CarRenderInfo::Render 0x80171cdc draws the fancy shadow with it), and INGAMEB's
# SKID_ROAD, SKID_DIRT and SKID_GRASS (64x32, alpha) for the race's skids (skids.c; InitSkids
# 0x80197b20 takes them from TerrainTypeInfoTable +0x10).
FLARE_MAGIC = b"NFSF"
FLARE_VERSION = 1
FLARE_TYPE_ROAD = 9
SKID_TEXTURES = (0x9076f58f, 0x906f30fc, 0x9e904149)
# NFSUG-3DS (#100, HEADLIGHTS): GLOBALB's HEADLIGHTS 0x28eefa9c (128x64), the player's headlight
# beam on the world (racescene.c headlight_set; the GC's eFixUpTablesPlat takes HEADLIGHTS2).
HEADLIGHT_TEXTURE = 0x28eefa9c
FLARE_TEXTURES = (0x8868656f, 0x88d8e8a2, 0x3394fe62, 0xbadb4475) + SKID_TEXTURES + (HEADLIGHT_TEXTURE,)
ROAD_FLARE_PIECES = ["TRFE_ROAD02"] + ["TRFE_ROAD02_%02d" % i for i in range(1, 10)]


def pack_flares(flares):
    """[(type, flags, intensity, pos3, dir3)] -> an NFSF v1 file."""
    out = bytearray(FLARE_MAGIC + struct.pack("<III", FLARE_VERSION, len(flares), 0))
    for t, fl, inten, pos, dr in flares:
        out += struct.pack("<IIf3f3f", t, fl, inten, *pos, *dr)
    return bytes(out)


def road_flares(solids, verbose):
    out = []
    for piece in ROAD_FLARE_PIECES:
        s = solids.get(piece + "_A")
        if s is None:
            continue
        want = bstring_hash(piece + "_FLARE")
        for mh, m in s.get("markers", ()):
            if mh == want:
                out.append((FLARE_TYPE_ROAD, 0, 1.0, m[12:15], m[8:11]))
                if verbose:
                    print("  flare %s: pos (%.3f %.3f %.3f) dir (%.2f %.2f %.2f)" % (
                        (piece,) + tuple(m[12:15]) + tuple(m[8:11])))
    return out


def flare_textures(textures, maxdim):
    entries, blob = [], bytearray()
    for th in FLARE_TEXTURES:
        if th not in textures:
            print("  flare texture %08x not in GLOBALB -- its flares are not drawn" % th)
            continue
        name, w, h, img, rec = textures[th]
        img = box_downscale(img, maxdim)
        fmt, px, maxlvl = encode_texture_chain(img, rgba8=True)
        entries.append((th, img.shape[1], img.shape[0], fmt | (maxlvl << 8), len(blob),
                        texture_material(rec)))
        blob += px
    return pack_nfsc(entries, bytes(blob), [], [], [], [0, 0, 0], [0, 0, 0], SHADING_BAKED)


def write_if_changed(path, blob):
    old = open(path, "rb").read() if os.path.isfile(path) else None
    if old != blob:
        with open(path, "wb") as f:
            f.write(blob)
    return old != blob


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pc", default=PC)
    ap.add_argument("--out-dir")
    ap.add_argument("--max-texture", type=int, default=128)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()

    frontb = load_lzc(find_ci(a.pc, "FrontEnd/FrontB.lzc"))
    solids = parse_solids(frontb)
    if a.list:
        for n, s in solids.items():
            bmin = np.min([v[:3] for v in s.get("verts", [(0, 0, 0)])], 0)
            bmax = np.max([v[:3] for v in s.get("verts", [(0, 0, 0)])], 0)
            print("%-22s %08x v=%-5d sub=%-3d t=%s min=%s max=%s mtx_t=%s" % (
                n, s.get("hash", 0), len(s.get("verts", [])), len(s.get("subsets", [])),
                " ".join("%08x" % t for t in s["textures"]), np.round(bmin, 2), np.round(bmax, 2),
                np.round(s["matrix"][12:15], 2)))
        return 0
    if not a.out_dir:
        ap.error("--out-dir is required")
    textures = {}
    load_tpk(open(find_ci(a.pc, "FrontEnd/Road_Segment.bin"), "rb").read(), textures)
    load_tpk(load_lzc(find_ci(a.pc, "Global/GlobalB.lzc")), textures)
    ingame = {}
    load_tpk(load_lzc(find_ci(a.pc, "Global/InGameB.lzc")), ingame)
    for th in SKID_TEXTURES:  # only these: the front end's own names stay GLOBALB's
        if th in ingame:
            textures[th] = ingame[th]
    os.makedirs(a.out_dir, exist_ok=True)
    for fn, names in OUTPUTS:
        blob, (nv, nt, nb, ntex, bmin, bmax) = build(solids, names, textures, a.max_texture, a.verbose)
        path = os.path.join(a.out_dir, fn)
        old = open(path, "rb").read() if os.path.isfile(path) else None
        if old != blob:
            with open(path, "wb") as f:
                f.write(blob)
        print("%s %s: %d bytes, %d verts, %d tris, %d batches, %d textures, bbox %s..%s" % (
            "packed  " if old != blob else "same    ", fn, len(blob), nv, nt, nb, ntex,
            [round(c, 2) for c in bmin], [round(c, 2) for c in bmax]))
    flares = road_flares(solids, a.verbose)
    ch = write_if_changed(os.path.join(a.out_dir, "FE_ROAD.FLR"), pack_flares(flares))
    print("%s FE_ROAD.FLR: %d road flares" % ("packed  " if ch else "same    ", len(flares)))
    blob = flare_textures(textures, a.max_texture)
    ch = write_if_changed(os.path.join(a.out_dir, "FE_FLARES.NFSC"), blob)
    print("%s FE_FLARES.NFSC: %d bytes, the flare textures" % ("packed  " if ch else "same    ", len(blob)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
