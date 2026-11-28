#!/usr/bin/env python3
"""A front-end preset car -> its lit .nfsc models, shadow, flares and wheel table (TASKS.md #93).

New for NFSUG-3DS. The host twin of 3DS Files/source/carbuild.c, which builds the same files at
run time from a RideInfo: the two follow the same retail rules in the same order with the same
arithmetic, and tools/carbuild_check.py checks that they give the same bytes. A rule changed in
one is changed in the other.

Outputs (in --out-dir, the game's FRONTEND):
  <preset>.NFSC         the enabled part models, the exhausts, the plate and the brakes
  <preset>_WHEEL.NFSC   the wheel model, its width scale baked in
  <preset>_SHADOW.NFSC  the %s_SHADOWFE grid (not written when retail draws none)
  <preset>.FLR          the light flares (scene_pack.py's NFSF v1)
  <preset>.WHL          the wheel table (NFSW v1, wheel_table below)
The .nfsc is the v3 container scene_pack.py writes, with shading 0 (lit): each vertex carries its
normal where a scene vertex carries its baked colour, and each batch's `flags` is the bStringHash
of the light material its subset names (3DS Files/source/model3d.c looks it up in
GLOBAL/LIGHTMATS.nfsl, tools/lightmat_pack.py).

Retail, by step (Speed.elf, the GameCube debug build, unless marked PC):
- The preset: FEPresetCars, FrontB chunk 0x30220 (LoaderFEPresetCars 0x800BF92C), resolved by
  BuildRideInfoFromPreset 0x800c0400 (tools/carparts.py preset_ride); GameMainMenuScreen's ctor
  builds the backdrop's RideInfo from FE_SKYLINE.
- Parts enabled: RideInfo::UpdatePartsEnabled 0x8018a0b0 (carparts.update_parts_enabled), run
  again on a copy of the ride with CarTypeInfo's own name and base, as carbuild.c does.
- Models: CarRenderInfo's ctor (0x8016e830) inits each part slot 0..0x1d's LOD models from the
  part's +0x20..+0x2c solid hashes; a hash whose solid is not loaded falls back to the one after
  (LOD B's for LOD A); a zero hash leaves the model empty. The front end draws LOD A. The solids
  are searched in the car's GEOMETRY.BIN (CARS/<CarTypeInfo +0x20>) and then the shared WHEELS,
  BRAKES, EXHAUST and PLATES ones, first found first.
- Smoothing: the ctor's eSmoothNormals pass is left out. On the PC (Speed.exe 0x53fd70 ->
  0x53fbc0) it sums and normalises each vertex's neighbours' normals and then drops the result;
  the GameCube's SetSmoothVertex (0x8001117c) is empty.
- Car solids are lit, not baked: the vertex is 36 bytes (pos3, normal3, D3DCOLOR, uv2; the colour is
  unused, mostly 0xFFFFFFFF or 0xFF000000); subset +0x20 picks the solid's light material out of its
  0x134013 list (docs/formats/geometry_bin.md).
- Textures: the replacement tables eModel::ApplyReplacementTextureTable (0x8015c3b0) applies --
  the car table (GetUsedCarTextureInfo 0x8018c6d4, SwitchSkin 0x801704bc) for most models, the
  decal zone tables (UpdateDecalTextures 0x801705b8) for slots 0x13..0x1d, the brakes' own two.
  Every texture of a solid is GetTextureInfo(hash, 1, 0) (0x801655c4): eSolid::FixTextureTable
  0x8015c888 for its own, the table for a replaced one. One no pack holds is DefaultTextureInfo
  (DEFAULTALPHA, hash 0x66994F4A: black, alpha 0, blended, no Z write), which draws nothing, so
  those subsets are left out (the KIT00 headlight / brakelight textures CIVIC, PEUGOT, MIATA and
  ECLIPSE name and no PC file holds).
- The composite skin and wheel: CompositeSkin(RideInfo) 0x801c2e80 and CompositeWheel(RideInfo)
  0x801c39fc, with the PC's texel arithmetic (CompositeSkin32 Speed.exe 0x5a8a50,
  CompositeWheel32 0x5aa680, GetBlendColour 0x5a8640, ScaleColours 0x5a8570). The PC's D3D9
  device is created without D3DCREATE_FPU_PRESERVE (Speed.exe 0x408a64), so its x87 runs in
  single precision: that arithmetic is done in float32 here.
- ps_Model mode 7 (0x8000f274) weights the car's specular and reflection by the texture's alpha,
  so a car texture keeps its alpha whatever its blend: RGB565 when it is all 255, else RGBA8.
- A lit model's batch texIndex is the s16 index in its low half and the subset's strip flags
  (+0x38) in its high half: eDataRender::Render 0x8025d738 turns the reflection on only where
  0x100 is set. The PC subset's flags are taken to be the GameCube mesh's (inference: same chunk,
  same bit pattern).
- Light materials: the ctor (paint, tint, rim, exhaust, brake and spoiler paints) and Render's
  ReplaceLightMaterial calls.
- Order and placement: CarRenderInfo::Render (0x80171cdc), assemble() below.
- The shadow, the flares and the wheel table: shadow_model, car_flares, wheel_table below.

Arithmetic, so that the bytes match carbuild.c: matrices and vertex transforms in double with
the sums in C's order; the composites, the shadow and the flares in float32.
"""
import argparse
import math
import os
import struct
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import carparts as cp  # noqa: E402
import scene_pack as sp  # noqa: E402

F32 = np.float32
CAR_VERTEX_STRIDE = 36
SHADING_LIT = 0
SHARED_PART_DIRS = ("WHEELS", "BRAKES", "EXHAUST", "PLATES")
MAX_PARTS = 64

H = sp.bstring_hash


def hash_extend(h, s):
    """bStringHash(s) seeded with h (h = h * 33 + c)."""
    for ch in s.encode("ascii"):
        h = (h * 33 + ch) & 0xFFFFFFFF
    return h


# ------------------------------------------------------------------ data

CHUNK_CAR_TYPE_INFO = 0x34600   # GlobalB: the CarTypeInfo array
CAR_TYPE_INFO_SIZE = 0xc90


def car_type_info(globalb, car):
    """The CarTypeInfo record named `car` (0xc90 bytes each, after the chunk's pad)."""
    def walk(p, q):
        for c, pp, s in sp.kids(globalb, p, q):
            if c & 0x80000000:
                r = walk(pp, pp + s)
                if r is not None:
                    return r
            elif c == CHUNK_CAR_TYPE_INFO:
                for r in range(pp + s % CAR_TYPE_INFO_SIZE, pp + s - CAR_TYPE_INFO_SIZE + 1,
                               CAR_TYPE_INFO_SIZE):
                    if globalb[r:r + 32].split(b"\0")[0].decode("ascii", "replace") == car:
                        return globalb[r:r + CAR_TYPE_INFO_SIZE]
        return None
    rec = walk(0, len(globalb))
    if rec is None:
        raise SystemExit("GlobalB has no CarTypeInfo %s" % car)
    return rec


def cstr(b):
    return b.split(b"\0")[0].decode("ascii", "replace")


def load_solids(pc, base):
    """solid hash -> solid, over the car's GEOMETRY.BIN and the shared part sets, first found
    first. Solids without a mesh are kept: a part whose solid has none draws nothing (and its
    markers and box still count). A solid whose mesh does not fit its leaves is left out, as
    carbuild.c solid_get() does (NFSUG-3DS; scene_pack.parse_solids `bad`)."""
    out = {}
    for d in (base,) + SHARED_PART_DIRS:
        path = os.path.join(pc, "CARS", d, "GEOMETRY.BIN")
        if not os.path.isfile(path):
            continue
        bad = []
        for s in sp.parse_solids(open(path, "rb").read(), CAR_VERTEX_STRIDE, by_hash=True,
                                 bad=bad).values():
            if "hash" in s:
                s.setdefault("markers", [])
                out.setdefault(s["hash"], s)
    return out


def load_textures(pc, base, globalb, log):
    """hash -> (name, w, h, rgba, TextureInfo record), first pack first: the car's, its vinyls,
    the shared CARS one, the part sets', GlobalB's."""
    tex = {}
    for rel in ("CARS/%s/TEXTURES.BIN" % base, "CARS/%s/VINYLS.BIN" % base, "CARS/TEXTURES.BIN") + \
            tuple("CARS/%s/TEXTURES.BIN" % d for d in SHARED_PART_DIRS):
        path = os.path.join(pc, *rel.split("/"))
        if os.path.isfile(path):
            t = {}
            sp.load_tpk(open(path, "rb").read(), t)
            log("  %s: %d textures" % (rel, len(t)))
            for h, v in t.items():
                tex.setdefault(h, v)
    t = {}
    sp.load_tpk(globalb, t)
    for h, v in t.items():
        tex.setdefault(h, v)
    return tex


def part_model(solids, p):
    """The front end's model for a part: LOD A, with the ctor's fallback to LOD B's."""
    if p is None or not p.tail[0]:
        return None
    s = solids.get(p.tail[0])
    if s is None and p.tail[1]:
        s = solids.get(p.tail[1])
    return s


def comp_type(rec):
    """TextureInfo +0x4a, the image type: ' ' 32-bit, '\\b' 8-bit."""
    return rec[0x4a]


# ------------------------------------------------------------------ the composite skin and wheel

K_1_255 = np.frombuffer(struct.pack("<I", 0x3B808081), "<f4")[0]   # 1/255f, Speed.exe 0x6cc970
K_1_128 = F32(0.0078125)                                          # Speed.exe 0x6cc7cc
SWATCH_MARKERS = (0xBFFF0000, 0xBF00FF00, 0xBF0000FF, 0xBFFF00FF)


def argb_of(img):
    q = img.astype(np.uint32).reshape(-1, 4)
    return (q[:, 3] << 24) | (q[:, 0] << 16) | (q[:, 1] << 8) | q[:, 2]


def rgba_of(argb, w, h):
    out = np.empty((argb.size, 4), np.uint8)
    out[:, 0] = (argb >> 16) & 0xFF
    out[:, 1] = (argb >> 8) & 0xFF
    out[:, 2] = argb & 0xFF
    out[:, 3] = argb >> 24
    return out.reshape(h, w, 4)


def byte(c, b):
    return (c >> np.uint32(8 * b)) & np.uint32(0xFF)


def blend_colour(cols, weights, alpha_max):
    """GetBlendColour, Speed.exe 0x5a8640, over arrays: each colour whose weight is over 1/255
    adds its bytes times the weight, each product truncated; byte 3 takes the largest product
    (as a u8) instead when `alpha_max`. Each sum is clamped to 255."""
    n = max(np.size(x) for x in list(cols) + list(weights))
    acc = [np.zeros(n, np.int64) for _ in range(4)]
    for c, w in zip(cols, weights):
        c = np.broadcast_to(np.asarray(c, np.uint32), (n,))
        w = np.broadcast_to(np.asarray(w, F32), (n,))
        on = w > K_1_255
        for b in range(3):
            acc[b] += np.where(on, (byte(c, b).astype(F32) * w).astype(np.int32), 0)
        a = (byte(c, 3).astype(F32) * w).astype(np.int32)
        if alpha_max:
            acc[3] = np.where(on, np.maximum(acc[3], a & 0xFF), acc[3])
        else:
            acc[3] += np.where(on, a, 0)
    r = np.zeros(n, np.uint32)
    for b in range(4):
        r |= np.minimum(acc[b], 255).astype(np.uint32) << np.uint32(8 * b)
    return r


def scale_colours(a, b):
    """ScaleColours, Speed.exe 0x5a8570: each byte of a times b's byte / 255 (b a scalar)."""
    r = np.zeros(a.size, np.uint32)
    for i in range(4):
        s = F32((b >> (8 * i)) & 0xFF) * K_1_255
        r |= ((s * byte(a, i).astype(F32)).astype(np.int32) & 0xFF).astype(np.uint32) << np.uint32(8 * i)
    return r


def paint_gbgr(db, p):
    """A paint part's colour as CompositeSkin reads it: GLOSS << 24 | BLUE << 16 | GREEN << 8 |
    RED, the four GetAppliedAttributeIParam values ORed unmasked as retail does."""
    a = db.attribute
    return ((a(p, H("GLOSS")) << 24) | (a(p, H("BLUE")) << 16) | (a(p, H("GREEN")) << 8) |
            a(p, H("RED"))) & 0xFFFFFFFF


def swizzle(g):
    return (g & 0xFF000000) | ((g & 0xFF) << 16) | (g & 0xFF00) | ((g >> 16) & 0xFF)


def composite_wheel(db, textures, ride, wheel_hash, log):
    """CompositeWheel(RideInfo) 0x801c39fc with the PC's CompositeWheel32 (Speed.exe 0x5aa680)."""
    dst = textures.get(wheel_hash) if wheel_hash else None
    if dst is None:
        return
    bits8 = comp_type(dst[4]) != 0x20
    wp = ride.get(0x11)
    if wp is None:
        log("  composite wheel: no wheel part")
        return
    name = db.attribute(wp, cp.ATTR_VINYL_NAME_HASH)
    wheel = textures.get(hash_extend(name, "_WHEEL"))
    mask = textures.get(hash_extend(name, "_WHEEL_INNER_MASK"))
    if wheel is None or mask is None:
        log("  composite wheel: wheel %s, mask %s -- not composited" % (
            "yes" if wheel else "no", "yes" if mask else "no"))
        return
    rim = ride.get(0x29)
    paint = paint_gbgr(db, rim) if rim else 0xFFFFFFFF
    if (comp_type(wheel[4]) == 0x20) == bits8 or (comp_type(mask[4]) == 0x20) == bits8:
        log("  composite wheel: image types differ -- not composited")
        return
    if dst[1:3] != wheel[1:3] or dst[1:3] != mask[1:3]:
        log("  composite wheel: sizes differ -- not composited")
        return
    if bits8:
        log("  composite wheel: 8-bit (CompositeWheel8) not yet")
        return
    w, h = wheel[1], wheel[2]
    wt, mt = argb_of(wheel[3]), argb_of(mask[3])
    m = mt & 0xFF
    t = m.astype(F32) * K_1_255
    mixed = (blend_colour([wt, scale_colours(wt, swizzle(paint))], [F32(1) - t, t], False) & 0xFFFFFF) | \
        (wt & 0xFF000000)
    out = np.where(m == 0, wt, mixed).astype(np.uint32)
    textures[wheel_hash] = (dst[0], w, h, rgba_of(out, w, h), dst[4])
    log("  composite wheel: rim paint 0x%08x" % paint)


def composite_skin(db, textures, ride, skin_hash, wheel_hash, base, log):
    """CompositeSkin(RideInfo) 0x801c2e80 with the PC's CompositeSkin32 (Speed.exe 0x5a8a50)."""
    skin = textures.get(skin_hash) if skin_hash else None
    bp = ride.get(0x1e)
    if skin is None or bp is None:
        log("  composite skin: %s -- not composited" % (
            "none" if not skin_hash else "no texture" if skin is None else "no base paint"))
        return
    basec = paint_gbgr(db, bp)
    # PAINT_ENGINE, _SPOILER, _BRAKE, _EXHAUST (0x8028b170)
    swatch = [paint_gbgr(db, ride[0x25 + k]) if ride.get(0x25 + k) else basec for k in range(4)]
    layers = []
    for i in range(8):
        lh, remap, colours, vinyl = 0, 0, [0, 0, 0, 0], False
        if 1 <= i <= 4:
            p = ride.get(0x1e + i)
            for j in range(1, i):
                if ride.get(0x1e + j) is p:
                    p = None
            if p is not None:
                # GetVinylLayerHash 0x801c2d14: <base>_<TEXTURE>.
                tx = db.attribute_string(p, H("TEXTURE"))
                if tx is not None:
                    lh = H("%s_%s" % (base, tx))
                if not db.attribute(p, H("NUMCOLOURS")):
                    log("  composite skin: vinyl %s has no NUMCOLOURS -- not composited" % p.name)
                    return
                vinyl = True
        elif i == 0:
            # GetHoodSpoilerHash 0x801c2aec.
            hood, spoiler = ride.get(0x23) is not None, ride.get(0x24) is not None
            if hood or spoiler:
                lh = H(base + ("_HOOD_SPOILER" if hood and spoiler else "_HOOD" if hood else "_SPOILER"))
        elif i == 5:
            # GetDoorLineHash 0x801c28d4.
            sfx = "_DOORLINE"
            if ride.get(6):
                sfx = "_DOORLINE_WIDEBODY"
            elif any(ride.get(k) and ride[k].level for k in (1, 2, 5)):
                sfx = "_DOORLINE_KIT"
            lh = H(base + sfx)
        if not lh or lh not in textures or hash_extend(lh, "_MASK") not in textures:
            continue
        if vinyl:
            p = ride[0x1e + i]
            remap = db.attribute(p, H("REMAP"))
            if remap:
                for k in range(4):
                    c = ride.get(0x2a + (i - 1) * 4 + k)
                    colours[k] = paint_gbgr(db, c) if c else 0xFF << (8 * k)
        layers.append((lh, remap, colours))
    composite_wheel(db, textures, ride, wheel_hash, log)
    ct = comp_type(skin[4])
    if ct == 0x08:
        log("  composite skin: 8-bit (CompositeSkin, Speed.exe 0x5a8e90) not yet")
        return
    if ct != 0x20:
        log("  composite skin: image type 0x%02x -- not composited" % ct)
        return
    w, h = skin[1], skin[2]
    orig = argb_of(skin[3])
    # The swatch markers, found once in the placeholder's texels: positions m * 16 + count in a
    # flat 64 (as carbuild.c, past 64 left out).
    pos, cnt = [0] * 64, [0, 0, 0, 0]
    hits = np.nonzero(np.isin(orig, np.array(SWATCH_MARKERS, np.uint32)))[0]
    for i in hits:
        m = SWATCH_MARKERS.index(int(orig[i]))
        if m * 16 + cnt[m] < 64:
            pos[m * 16 + cnt[m]] = int(i)
        cnt[m] += 1
    orig = np.full(orig.size, swizzle(basec), np.uint32)
    log("  composite skin %dx%d: base 0x%08x, %d layer(s)" % (w, h, swizzle(basec), len(layers)))
    for lh, remap, colours in layers:
        L, M = textures[lh], textures[hash_extend(lh, "_MASK")]
        if L[1:3] != (w, h) or M[1:3] != (w, h):
            log("  composite skin: layer 0x%08x is not the skin's size -- left out" % lh)
            continue
        c = argb_of(L[3])
        m = argb_of(M[3]) & 0xFF
        if remap:
            rc = [swizzle(x) for x in colours]
            wr = [byte(c, 2).astype(F32) * K_1_255, byte(c, 1).astype(F32) * K_1_255,
                  byte(c, 0).astype(F32) * K_1_255]
            c = np.where(m != 0, blend_colour(rc[:3], wr, True), c).astype(np.uint32)
        w1 = np.minimum(m.astype(F32) * K_1_128, F32(1))
        w2 = np.maximum(F32(1) - w1, F32(0))
        mix = blend_colour([c, orig], [w1, w2], False)
        orig = np.where(m >= 0x80, c, np.where(m != 0, mix, orig)).astype(np.uint32)
        log("  composite skin: layer 0x%08x%s" % (lh, " (remapped)" if remap else ""))
    for m in range(4):
        for j in range(cnt[m]):
            if m * 16 + j >= 64:
                break
            orig[pos[m * 16 + j]] = swizzle(swatch[m])
    textures[skin_hash] = (skin[0], w, h, rgba_of(orig, w, h), skin[4])


# ------------------------------------------------------------------ replacement tables

CAR_TABLE = 0x3a
WINDOW_HASHES = (0x7B220DDF, 0x1B0763A0, 0xE7E4EF49, 0x4CDEBFCA, 0x60F8B13C, 0x0AB88F5D)
WINDOW2_HASHES = (0x90E09671, 0x13EE21F2, 0xD689A31B, 0xB8F3415C, 0x2433DF4E, 0xF95D432F)


def car_table(db, ride, base, skin_hash, wheel_hash):
    """GetUsedCarTextureInfo 0x8018c6d4 / SwitchSkin 0x801704bc: [(from, to)] * 0x3a."""
    t = [(0, 0)] * CAR_TABLE
    skin1 = H(base + "_SKIN1")
    skin = skin_hash or skin1
    t[0] = (skin1, skin)
    t[1] = (H(base + "_SKIN1B"), 0)
    t[2] = (0xDDA11455, skin)                          # GLOBAL_SKIN1
    t[3] = (H(base + "_BADGING"), H(base + "_BADGING"))  # GetBuildRegion 0: the region's own
    if ride.get(0x11):
        t[4] = (hash_extend(db.attribute(ride[0x11], cp.ATTR_VINYL_NAME_HASH), "_WHEEL"), wheel_hash)
    t[6] = (0x5799E60B, 0xA244D489)                    # DRIVER -> DRIVER_MALE
    t[7] = (H(base + "_TIRE"), 0)
    t[8] = (H(base + "_WHEEL_BLUR"), 0)
    # The WINDOW_ and WINDOW2_ sixes -> DamagedWindowHashes[0] / DamagedWindow2Hashes[0].
    for i in range(6):
        t[9 + i] = (WINDOW_HASHES[i], H("WINDOW"))
        t[15 + i] = (WINDOW2_HASHES[i], H("WINDOW2"))
    return t   # 21..30 the lights, to 0; the rest unused


def decal_tables(db, ride):
    """UpdateDecalTextures 0x801705b8: seven zones of eight."""
    alpha = H("DEFAULTALPHA")
    zone = [[[H("DUMMY_DECAL%d" % (k + 1)), alpha] for k in range(8)] for _ in range(7)]
    size, shape_h, name_h = H("SIZE"), H("SHAPE"), H("NAME")
    sfx = ""   # carbuild.c: retail's buffer is uninitialised until a shape matches, then kept
    for z in range(0x13, 0x1a):
        p = ride.get(z)
        if p is None or (z == 0x13 and not ride.get(8)) or not db.has_attribute(p, size) or \
                not db.has_attribute(p, shape_h):
            continue
        shape = db.attribute(p, shape_h)
        for k in range(8):
            d = ride.get(0x3b + (z - 0x13) * 8 + k)
            if d is None:
                continue
            if shape == H("SQUARE"):
                sfx = "_SQUARE"
            elif shape == H("RECT"):
                sfx = "_RECT"
            elif shape == H("WIDE"):
                sfx = "_WIDE"
            zone[z - 0x13][k][1] = hash_extend(db.attribute(d, name_h), sfx)
    return [[tuple(e) for e in zz] for zz in zone]


def apply_table(table, h):
    """eModel::ApplyReplacementTextureTable: the first entry from `h` with a `to`."""
    for f, t in table:
        if f == h and t:
            return t, True
    return h, False


# ------------------------------------------------------------------ assembly

MAT_CARSKIN = 0xD6D6080A
MAT_WINDSHIELD = 0x471A1DCA
MAT_EXHAUST_TIP = 0x3B3A1F8D
MAT_MAGSILVER = 0x22719FA9
MAT_MAGCHROME = 0xFD102A92
MAT_RIM3 = 0x12049251          # Render's third rim material
MAT_BRAKE = 0xA3186E2B
MAT_CALIPER = 0xD6640DFF
ATTR_LIGHTMAT = 0x6BA02C05
WHEEL_STANDARD_WIDTH = 0.184    # WheelStandardWidth
CAR_SHADOW_ELEVATION_FE = 0.02  # CarShadowElevationFE
RENDER_LIFT = 0.01              # CarRenderInfo::Render's own +0.01
EXHAUST_MARKERS = ("EXHAUST", "EXHAUST_LEFT", "EXHAUST_RIGHT", "LEFT_EXHAUST", "RIGHT_EXHAUST",
                   "CENTRE_EXHAUST")
PLATE_MARKERS = ("LICENSE_PLATE_REAR", "REAR_LICENSE_PLATE")
ROT_Y90 = (0.0, 0.0, -1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0)


def mat_identity():
    return [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0]


def mat_mul(a, b):
    """bWare row-vector product, each element's sum in carbuild.c's order."""
    return [a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j]
            for i in range(4) for j in range(4)]


def mat_translate(x, y, z):
    m = mat_identity()
    m[12], m[13], m[14] = x, y, z
    return m


def mat_scale(x, y, z):
    m = mat_identity()
    m[0], m[5], m[10] = x, y, z
    return m


def side_shift(y, half):
    """The B / C term: the shift that puts a wheel's (a brake's) centre `half` inside its Y offset.
    y = -Yoff, as CarRenderInfo::Render negates it."""
    return -(y - half) if y >= 0 else -(y + half)


def light_material(db, p, dflt):
    return db.attribute(p, ATTR_LIGHTMAT) if p is not None else dflt


def upgrade_paint(db, part, paint):
    """The ctor's rim / exhaust / brake / spoiler paints: only on a part with an upgrade level."""
    return db.attribute(paint, ATTR_LIGHTMAT) if part is not None and part.level and paint is not None else 0


class Part:
    def __init__(self, solid, label, table, matrix=None):
        self.s, self.label, self.table, self.m, self.mats = solid, label, table, matrix, []

    def mat(self, f, t):
        if len(self.mats) < 3:
            self.mats.append((f, t))


def assemble(db, ride, en, solids, cti, ctab, zone, log):
    """CarRenderInfo::Render's parts and their model-space matrices, in its order: the body slots
    0..0x1d ascending (not 0xf..0x12; the mirrors whether enabled or not), then the exhausts and
    the plate at the body's markers, the brakes. The wheel is its own model: its A (scale Y by
    width / WheelStandardWidth, then -width / 2) is baked in and each wheel's [RotZ(180)],
    position and B go in the wheel table. Brakes: [diag(1, -1, 1) on the +Y side, brakes 0 and 3]
    times T(x, 0, z) times C (B with MARKER_BRAKE's Y times the width scale for width / 2)."""
    skin = ctab[0][1]
    brake_l = [(0x17F9F794, 0x85E9C79E), (0xDDA11455, skin)]   # BRAKE_GLOBAL -> BRAKE_GLOBAL_LEFT
    brake_r = [(0x17F9F794, 0x17F9F794), (0xDDA11455, skin)]
    paint = light_material(db, ride.get(0x1e), 0)
    tint = light_material(db, ride.get(0x73), MAT_WINDSHIELD)
    rim_paint = upgrade_paint(db, ride.get(0x11), ride.get(0x29))
    exhaust_paint = upgrade_paint(db, ride.get(0xf), ride.get(0x28))
    brake_paint = upgrade_paint(db, ride.get(0x10), ride.get(0x27))
    spoiler_paint = upgrade_paint(db, ride.get(0xb), ride.get(0x26))
    log("  paint 0x%08x, tint 0x%08x, rim 0x%08x, exhaust 0x%08x, brake 0x%08x, spoiler 0x%08x"
        % (paint, tint, rim_paint, exhaust_paint, brake_paint, spoiler_paint))
    parts, body = [], []
    for slot in range(0x1e):
        if 0xf <= slot <= 0x12:
            continue
        mirror = slot in (3, 4)
        if not mirror and not en[slot]:
            continue
        s = part_model(solids, ride.get(slot))
        if s is None:
            continue
        table = zone[slot - 0x17 if slot > 0x19 else slot - 0x13] if slot >= 0x13 else ctab
        P = Part(s, "%d %s" % (slot, s["name"]), table)
        P.mat(MAT_CARSKIN, spoiler_paint if slot == 0xb and spoiler_paint else paint)
        if not mirror:
            P.mat(MAT_WINDSHIELD, tint)
        parts.append(P)
        body.append(s)
    for which, slot, names in ((0, 0xf, EXHAUST_MARKERS), (1, 0x12, PLATE_MARKERS)):
        s = part_model(solids, ride.get(slot))
        if s is None:
            continue
        hs = {H(n) for n in names}
        for b in body:
            for mh, mm in b["markers"]:
                if mh not in hs or len(parts) == MAX_PARTS:
                    continue
                P = Part(s, "%s %s" % ("plate" if which else "exhaust", s["name"]), ctab,
                         mat_mul(ROT_Y90, [float(v) for v in mm]))
                if not which and exhaust_paint:
                    P.mat(MAT_EXHAUST_TIP, exhaust_paint)
                parts.append(P)
    wide = ride.get(6) is not None
    wheel = part_model(solids, ride.get(0x11))
    brake = part_model(solids, ride.get(0x10))
    brake_y = None
    if wheel is not None:
        for mh, mm in wheel["markers"]:
            if mh == H("MARKER_BRAKE"):
                brake_y = float(mm[13])
                break
        if brake_y is None:
            log("  %s has no MARKER_BRAKE -- brakes not drawn" % wheel["name"])

    def wheel_rec(i):
        f = struct.unpack_from("<12f", cti, 0x120 + 0x30 * i)
        width = f[5] if f[5] != 0 else WHEEL_STANDARD_WIDTH
        return f[0], f[2], f[4], width, -f[8 if wide else 7]

    wheel_part, table, width0 = None, [], 0.0
    for i in range(4):
        if wheel is None:
            break
        x0, z0, radius, width, y = wheel_rec(i)
        if wheel_part is None:
            wheel_part = Part(wheel, "wheel", ctab, mat_mul(mat_scale(1.0, width / WHEEL_STANDARD_WIDTH, 1.0),
                                                           mat_translate(0.0, -width * 0.5, 0.0)))
            if rim_paint:
                for m in (MAT_MAGSILVER, MAT_MAGCHROME, MAT_RIM3):
                    wheel_part.mat(m, rim_paint)
            width0 = width
        elif abs(width - width0) > 1e-6:
            log("  wheel %d is %.4f wide, wheel 0 %.4f -- drawn at wheel 0's" % (i, width, width0))
        table.append((1 if i in (0, 3) else 0, radius, x0, side_shift(y, width * 0.5), z0))
    for i in range(4):
        if brake is None or brake_y is None or len(parts) >= MAX_PARTS:
            break
        x0, z0, _radius, width, y = wheel_rec(i)
        mirror = mat_scale(1.0, -1.0, 1.0) if i in (0, 3) else mat_identity()
        m = mat_mul(mat_mul(mirror, mat_translate(x0, 0.0, z0)),
                    mat_translate(0.0, side_shift(y, brake_y * width / WHEEL_STANDARD_WIDTH), 0.0))
        P = Part(brake, "brake %d %s" % (i, brake["name"]), brake_l if i in (0, 3) else brake_r, m)
        if brake_paint:
            P.mat(MAT_BRAKE, brake_paint)
            P.mat(MAT_CALIPER, brake_paint)
        parts.append(P)
    return parts, wheel_part, table


# ------------------------------------------------------------------ the .nfsc

def build(parts, textures, maxdim, what, log):
    """The parts' solids as one lit .nfsc (carbuild.c build_model)."""
    alpha = H("DEFAULTALPHA")
    verts, indices, batches = [], [], []
    tex_order, tex_index = [], {}
    bbmin, bbmax = [1e30] * 3, [-1e30] * 3
    dropped = 0
    for P in parts:
        s = P.s
        if "verts" not in s:
            continue
        tex_of = []
        for h in s["textures"]:
            to, _rep = apply_table(P.table, h)
            # GetTextureInfo(to, 1, 0): DefaultTextureInfo (DEFAULTALPHA) when no pack holds it, the
            # solid's own textures as much as the table's (FixTextureTable).
            tex_of.append(alpha if to not in textures else to)
        keep = 0
        for sub in s["subsets"]:
            if sub[2] < len(tex_of) and tex_of[sub[2]] == alpha:
                dropped += 1
            else:
                keep += 1
        if not keep:
            continue
        base, ibase = len(verts), len(indices)
        if base + len(s["verts"]) > 65535:
            raise SystemExit("%s: too many vertices for u16 indices" % what)
        nm = None
        if P.m is not None:
            # Normals through the inverse transpose of the 3x3 (row vectors), from the cofactors.
            a = P.m
            a00, a01, a02, a10, a11, a12 = a[0], a[1], a[2], a[4], a[5], a[6]
            a20, a21, a22 = a[8], a[9], a[10]
            c00, c01, c02 = a11 * a22 - a12 * a21, a12 * a20 - a10 * a22, a10 * a21 - a11 * a20
            c10, c11, c12 = a02 * a21 - a01 * a22, a00 * a22 - a02 * a20, a01 * a20 - a00 * a21
            c20, c21, c22 = a01 * a12 - a02 * a11, a02 * a10 - a00 * a12, a00 * a11 - a01 * a10
            det = a00 * c00 + a01 * c01 + a02 * c02
            nm = mat_identity()
            nm[0], nm[1], nm[2] = c00 / det, c01 / det, c02 / det
            nm[4], nm[5], nm[6] = c10 / det, c11 / det, c12 / det
            nm[8], nm[9], nm[10] = c20 / det, c21 / det, c22 / det
        m = P.m
        for (x, y, z, nx, ny, nz, u, v) in s["verts"]:
            if m is not None:
                X = x * m[0] + y * m[4] + z * m[8] + 1.0 * m[12]
                Y = x * m[1] + y * m[5] + z * m[9] + 1.0 * m[13]
                Z = x * m[2] + y * m[6] + z * m[10] + 1.0 * m[14]
                NX = nx * nm[0] + ny * nm[4] + nz * nm[8] + 0.0 * nm[12]
                NY = nx * nm[1] + ny * nm[5] + nz * nm[9] + 0.0 * nm[13]
                NZ = nx * nm[2] + ny * nm[6] + nz * nm[10] + 0.0 * nm[14]
                nl = math.sqrt(NX * NX + NY * NY + NZ * NZ)
                if nl == 0.0:
                    nl = 1.0
                x, y, z, nx, ny, nz = X, Y, Z, NX / nl, NY / nl, NZ / nl
            for i, c in enumerate((x, y, z)):
                if c < bbmin[i]:
                    bbmin[i] = c
                if c > bbmax[i]:
                    bbmax[i] = c
            verts.append((x, y, z, nx, ny, nz, u, -v))
        indices.extend(i + base for i in s["indices"])
        for (first, count, slot, flags, mslot) in s["subsets"]:
            th = tex_of[slot] if slot < len(tex_of) else 0
            if th == alpha and slot < len(tex_of):
                continue
            mat = s["materials"][mslot] if mslot < len(s["materials"]) else 0
            for f, t in P.mats:
                if mat == f:
                    mat = t
                    break
            ti = -1
            if th and th in textures:
                if th not in tex_index:
                    tex_index[th] = len(tex_order)
                    tex_order.append(th)
                ti = tex_index[th]
            elif th:
                log("  texture 0x%08x does not decode (%s) -- its batches are not drawn" % (th, P.label))
            packed = (ti & 0xFFFF) | ((flags & 0xFFFF) << 16)
            batches.append((ibase + first, count, packed - (1 << 32) if packed & 0x80000000 else packed, mat))
    entries, blob = [], bytearray()
    for th in tex_order:
        _name, _w, _h, img, rec = textures[th]
        img = sp.box_downscale(img, maxdim)
        fmt, px, maxlvl = sp.encode_texture_chain(img, rgba8=True)
        entries.append((th, img.shape[1], img.shape[0], fmt | (maxlvl << 8), len(blob), sp.texture_material(rec)))
        blob += px
    out = sp.pack_nfsc(entries, bytes(blob), batches, verts, indices, bbmin, bbmax, SHADING_LIT)
    log("  %s: %d bytes, %d verts, %d tris, %d batches, %d textures, %d subsets on DEFAULTALPHA left out"
        % (what, len(out), len(verts), len(indices) // 3, len(batches), len(entries), dropped))
    return out, (len(verts), len(indices) // 3, len(batches), len(entries), bbmin, bbmax)


# ------------------------------------------------------------------ the front-end shadow

# CarRenderInfo::Render (0x80171cdc), the simple shadow (0x80173374..0x80173d10), which is the
# front end's (the convex-hull "fancy" one, 0x80172a0c, is skipped in the front end, 0x80172a1c).
# It is drawn only when the car has a BODY model (slot 5, CRI+0x1058) and the texture
# "%s_SHADOWFE" (the ctor, 0x8016f1f8: bStringHash of CarTypeInfo's base name, NULL when missing)
# exists. A 4x4 grid built each frame over the car's box -- the ctor's (0x8016f040): the LOD-A
# boxes of part slots 0..11, a part without a solid counting as (0,0,0), each side pushed out 0.1
# (0x80282f30) -- scaled about the car's origin by 1.115 in X (0x802831dc) and 1.0 in Y
# (0x802831a4) in the front end (the (1 + 0.75 f21) factor is 1 there: no ground probe). Vertex
# (row i, column j): x0 + j (x1 - x0) / 3, y0 + i (y1 - y0) / 3, uv (j / 3, i / 3); every z is the
# world's CarShadowElevationFE 0.02, the four inner vertices ((k ^ k >> 1) & 5 == 5, k = 4i + j)
# 0.08 higher (0x802831ec). Three strips, rows 0-1, 1-2, 2-3. The front end's vertex colour
# 0x5C808080 saturates in psModulate's 2x, so the texture comes through as it is: its RGB is black,
# its alpha the oval. Blend and depth from its TPK record (alpha blend, no Z write); the ctor
# forces its RenderingOrder to 2 (0x8016f400). Float32 throughout, as retail.
SHADOW_ORDER = 2
# The neon (#70) is the grid's second layer: texture "%s_NEON" (the ctor, 0x8016f244:
# GetTextureInfo(hash, 1, 0), DEFAULTALPHA -- which draws nothing -- when missing), RenderingOrder
# forced to 4 (0x8016f450), coloured each frame from the neon part's (slot 0x74) RED, GREEN, BLUE,
# ALPHA and RED2..ALPHA2 (miniworld.c neon_colour). Built only with a BODY model and a neon part
# whose attributes are not all 0 (No Neon's alpha stays 0, so Render skips it every frame).
NEON_ORDER = 4
NEON_ATTRS = ("RED", "GREEN", "BLUE", "ALPHA", "RED2", "GREEN2", "BLUE2", "ALPHA2")


def shadow_model(base, ride, solids, textures, maxdim, log):
    """The %s_SHADOWFE grid as a baked .nfsc, or None when retail draws no shadow."""
    th = H("%s_SHADOWFE" % base)
    body = part_model(solids, ride.get(5))
    if body is None or th not in textures:
        log("  no shadow (BODY model %s, %s_SHADOWFE %s)" % (
            "yes" if body is not None else "no", base, "yes" if th in textures else "no"))
        return None
    return grid_model(th, SHADOW_ORDER, "shadow", ride, solids, textures, maxdim, log)


def neon_model(db, base, ride, solids, textures, maxdim, log):
    """The %s_NEON grid as a baked .nfsc, or None when there is none to draw."""
    th = H("%s_NEON" % base)
    neon = ride.get(0x74)
    body = part_model(solids, ride.get(5))
    c = [db.attribute(neon, H(n)) & 0xFF for n in NEON_ATTRS] if neon is not None else [0] * 8
    if neon is None or body is None or th not in textures or not any(c):
        log("  no neon (part %s%s, BODY model %s, %s_NEON %s)" % (
            neon.name if neon is not None else "none", ", colour 0" if neon is not None and not any(c) else "",
            "yes" if body is not None else "no", base, "yes" if th in textures else "no (DEFAULTALPHA)"))
        return None
    log("  neon %s: RGBA %d %d %d %d, pulse %+d %+d %+d %+d" % (
        (neon.name,) + tuple(c[:4]) + tuple(c[4 + i] - c[i] for i in range(4))))
    return grid_model(th, NEON_ORDER, "neon", ride, solids, textures, maxdim, log)


def grid_model(th, order, what, ride, solids, textures, maxdim, log):
    fmax = F32(np.finfo(F32).max)
    lo, hi = [fmax] * 3, [-fmax] * 3
    for slot in range(12):
        if not ride.get(slot):
            continue
        s = part_model(solids, ride[slot])
        for i in range(3):
            mn = F32(s["bbmin"][i]) if s else F32(0)
            mx = F32(s["bbmax"][i]) if s else F32(0)
            if mn < lo[i]:
                lo[i] = mn
            if mx > hi[i]:
                hi[i] = mx
    lo = [v - F32(0.1) for v in lo]
    hi = [v + F32(0.1) for v in hi]
    x0, x1 = F32(1.115) * lo[0], F32(1.115) * hi[0]
    y0, y1 = F32(1.0) * lo[1], F32(1.0) * hi[1]
    grey = F32(64.0 / 255.0)
    elev, dome = F32(CAR_SHADOW_ELEVATION_FE), F32(0.08)
    verts = []
    for i in range(4):
        for j in range(4):
            k = 4 * i + j
            z = elev + (dome if ((k ^ (k >> 1)) & 5) == 5 else F32(0))
            verts.append(tuple(float(c) for c in (
                x0 + F32(j) * (x1 - x0) / F32(3), y0 + F32(i) * (y1 - y0) / F32(3), z,
                grey, grey, grey, F32(j) / F32(3), -(F32(i) / F32(3)))))
    indices = []
    for row in range(3):
        strip = []
        for j in range(4):
            strip += [4 * row + j, 4 * (row + 1) + j]
        for t in range(6):
            a, b, cc = strip[t], strip[t + 1], strip[t + 2]
            indices += [a, b, cc] if t % 2 == 0 else [b, a, cc]
    name, w, h, img, rec = textures[th]
    img = sp.box_downscale(img, maxdim)
    fmt, px, maxlvl = sp.encode_texture_chain(img, rgba8=True)
    mat = (sp.texture_material(rec) & ~(7 << 5)) | (order << 5)
    entries = [(th, img.shape[1], img.shape[0], fmt | (maxlvl << 8), 0, mat)]
    log("  %s: grid x %.3f..%.3f, y %.3f..%.3f, %s %dx%d mat 0x%02x" % (what, x0, x1, y0, y1, name, w, h, mat))
    return sp.pack_nfsc(entries, bytes(px), [(0, len(indices), 0, 0)], verts, indices,
                        [float(x0), float(y0), float(elev)], [float(x1), float(y1), float(elev + dome)],
                        sp.SHADING_BAKED)


# ------------------------------------------------------------------ the car's light flares

# CarRenderInfo::CreateCarLightFlares (0x80170cc0), from the ctor: over the LOD-A models of part
# slots 0..29, each position marker named LEFT/RIGHT_HEADLIGHT (Type 0) or LEFT/RIGHT/CENTRE_
# BRAKELIGHT (Type 1) -- CENTRE_HEADLIGHT is made too but RenderFlare gives it intensity 0 -- at the
# marker's row 3 less the BODY solid's pivot (CRI+0x30, GetPivotPosition 0x8015c56c: the solid's
# +0x70, its matrix's translation), Direction its row 2. RenderFlare (0x801717cc) in the front end
# (no Car): headlights 1.0 always, brake lights 0.7 (0x80283128). Not checked: RideInfo part slot
# 180, which can turn either set off (its meaning is not known; the preset leaves it unset).
FLARE_TYPES = (("LEFT_HEADLIGHT", 0, 1.0), ("RIGHT_HEADLIGHT", 0, 1.0), ("LEFT_BRAKELIGHT", 1, 0.7),
               ("RIGHT_BRAKELIGHT", 1, 0.7), ("CENTRE_BRAKELIGHT", 1, 0.7))


def car_flares(ride, solids, log):
    body = part_model(solids, ride.get(5))
    pivot = [F32(body["matrix"][12 + i]) if body else F32(0) for i in range(3)]
    out = []
    for slot in range(30):
        s = part_model(solids, ride.get(slot))
        if s is None:
            continue
        for mh, mm in s["markers"]:
            for name, t, inten in FLARE_TYPES:
                if mh == H(name):
                    pos = tuple(float(F32(mm[12 + i]) - pivot[i]) for i in range(3))
                    out.append((t, 0, inten, pos, tuple(mm[8:11])))
                    log("  flare type %d at %.1f: %s (%.3f %.3f %.3f)" % ((t, inten, s["name"]) + pos))
                    break
    return out


WHEEL_TABLE_MAGIC = b"NFSW"
WHEEL_TABLE_VERSION = 1


def wheel_table(table):
    """<preset>.WHL, little-endian: char magic[4] "NFSW"; u32 version 1; u32 count; then per
    wheel u32 flip (1: RotZ(180) first, the +Y side), f32 radius, f32 x, f32 y, f32 z. The
    wheel's model matrix is [RotZ(180)] RotY(spin) T(x, y, z) in the car's space (bWare row
    vectors), y being B's side shift; <preset>_WHEEL.NFSC has A baked in."""
    out = bytearray(WHEEL_TABLE_MAGIC + struct.pack("<II", WHEEL_TABLE_VERSION, len(table)))
    for flip, radius, x, y, z in table:
        out += struct.pack("<I4f", flip, radius, x, y, z)
    return bytes(out)


def write_if_changed(path, blob):
    old = open(path, "rb").read() if os.path.isfile(path) else None
    if old != blob:
        with open(path + ".tmp", "wb") as f:
            f.write(blob)
        os.replace(path + ".tmp", path)
    return old != blob


def build_car(pc, preset, maxdim, log, skin_name="DUMMY_SKIN1", wheel_name="DUMMY_WHEEL1",
              config=None, player=0):
    """{file name: bytes} for the preset (carbuild_build's six outputs). With `config` (a
    0x348-byte FECarConfig, carparts.save_configs) the ride is that car config's
    (FECarConfig::BuildRide, which also picks the composite names) and `preset` only names the
    files."""
    globalb = sp.load_lzc(sp.find_ci(pc, "Global/GlobalB.lzc"))
    db = cp.CarPartDB(globalb)
    if config is not None:
        r = cp.config_ride(db, globalb, config, player)
        if r is None:
            raise SystemExit("%s: GlobalB has no car type 0x%08x" % (preset, struct.unpack_from("<I", config, 8)[0]))
        car, ride_in, skin_name, wheel_name = r
    else:
        frontb = sp.load_lzc(sp.find_ci(pc, "FrontEnd/FrontB.lzc"))
        car, ride_in = cp.preset_ride(db, frontb, preset)
    cti = car_type_info(globalb, car)
    name, base = cstr(cti[0:0x20]), cstr(cti[0x20:0x40])
    ride = dict(ride_in)
    en = cp.update_parts_enabled(db, name, H(base), ride)
    log("%s: car %s (%s)" % (preset, name, base))
    solids = load_solids(pc, base)
    textures = load_textures(pc, base, globalb, log)
    skin_hash, wheel_hash = H(skin_name) if skin_name else 0, H(wheel_name) if wheel_name else 0
    composite_skin(db, textures, ride, skin_hash, wheel_hash, base, log)
    ctab = car_table(db, ride, base, skin_hash, wheel_hash)
    zone = decal_tables(db, ride)
    parts, wheel_part, table = assemble(db, ride, en, solids, cti, ctab, zone, log)
    out = {}
    out["%s.NFSC" % preset] = build(parts, textures, maxdim, "body", log)[0]
    if wheel_part is not None:
        out["%s_WHEEL.NFSC" % preset] = build([wheel_part], textures, maxdim, "wheel", log)[0]
    flares = car_flares(ride, solids, log)
    log("  %d light flares" % len(flares))
    out["%s.FLR" % preset] = sp.pack_flares(flares)
    shadow = shadow_model(base, ride, solids, textures, maxdim, log)
    if shadow is not None:
        out["%s_SHADOW.NFSC" % preset] = shadow
    neon = neon_model(db, base, ride, solids, textures, maxdim, log)
    if neon is not None:
        out["%s_NEON.NFSC" % preset] = neon
    if table:
        out["%s.WHL" % preset] = wheel_table(table)
    x0, z0, r0 = struct.unpack_from("<f4xf4xf", cti, 0x120)
    log("  ride height z = %.4f (wheel 0 radius - z + CarShadowElevationFE + Render's 0.01)" % (
        r0 - z0 + CAR_SHADOW_ELEVATION_FE + RENDER_LIFT))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--pc", default=sp.PC)
    ap.add_argument("--out-dir", required=True, help="where <preset>.NFSC goes (the game's FRONTEND)")
    ap.add_argument("--preset", default="FE_SKYLINE")
    ap.add_argument("--max-texture", type=int, default=128)
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()
    log = print if args.verbose else (lambda *a: None)
    out = build_car(args.pc, args.preset, args.max_texture, log)
    os.makedirs(args.out_dir, exist_ok=True)
    for fn, blob in out.items():
        changed = write_if_changed(os.path.join(args.out_dir, fn), blob)
        print("%s %s: %d bytes" % ("packed  " if changed else "same    ", fn, len(blob)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
