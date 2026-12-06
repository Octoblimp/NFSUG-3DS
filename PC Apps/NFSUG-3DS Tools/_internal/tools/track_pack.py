#!/usr/bin/env python3
"""Tracks/STREAML1R?.BUN -> per-section .nfsc world models and a WORLD.NFSX index (TASKS.md #67).

New for NFSUG-3DS. NFSU2-3DS's tools/track_pack.py did this for UG2's L4RA; UG1's formats differ
in every record, so this is a new reader that writes the .nfsc v3 container tools/scene_pack.py
writes (and 3DS Files/source/model3d.c reads). Checked against the PC data and Speed.elf (the
GameCube debug build) on 2026-11-14.

Where the world is
- Tracks/TRACKB<race>.lzc (one JDLZ block) holds the track's resident chunks. Its 0x00034107
  (TrackStreamer::Loader 0x80042b94) is the section table: 0x38-byte TrackStreamingSection
  records, entry 0 "--":
      +0x00 char[8] name ("A1", "Z17"; the letter is the hundreds: A1 = 101, Z17 = 2617)
      +0x08 u16 section number (+0x0a u16: 1 on some sections, not yet known)
      +0x10 u32 file index       +0x14 u32 offset in that file
      +0x18 u32 length           +0x1c u32 resident length   +0x20 u32 id
  (GC's record is 0x34.) The file index picks TrackStreamer's file name at this + 0x14 +
  0x40 * index (TrackStreamer::LoadSection 0x80043248); Init (0x80043110) copies the region
  stream's name to index 1 and the per-track stream's to index 2. Entry 0 is index 0. Checked on
  all 31 TRACKBs: L1RA's 400 sections are all index 1; every other region has exactly one index-2
  section, held in Tracks/STREAM<region>_<race>.BUN.
  0x00034108 is the three files' sizes {TRACKB's resident part, STREAM<region>.BUN,
  STREAM<region>_<race>.BUN}; a stream's races are the TRACKBs whose second size is its size.
- Each section's bytes in STREAML1R?.BUN are a bChunk stream: SolidLists (0x80134000, the same
  UG1 tree tools/scene_pack.py parse_solids reads; vertices are 24-byte pos3/D3DCOLOR/uv2 with
  the light baked in), TPKs (0xb3300000) and one scenery group (0x80034100).

The scenery group (LoaderScenery 0x800447a0; layouts from the DWARF, docs/gc_symbols/structs.txt)
- 0x00034101 ScenerySectionHeader, at (chunk + 0x17) & ~0xf: +0x0c SectionNumber.
- 0x00034102 SceneryInfo x n, 0x48 each, no filler:
      +0x00 u32 NameHash[6]  the models: [0..3] the player view's LODs, [4] the reflection view's
                             (0x800), [5] the 0x1000 view's. 0, 0xbe43edbb and 0x72923c81 are
                             "no model" (LoaderScenery skips them).
      +0x18 s16 FarClipSize[4]  DrawAScenery's per-LOD pixel thresholds
      +0x20 s16 / +0x22 s16     the same for models [4] and [5]
      +0x44 f32 Radius
- 0x00034103 SceneryInstance x n, 0x30 each, after filler to 16:
      +0x00 s16 BBoxMin[3], BBoxMax[3] (whole metres)
      +0x0c s16 SceneryInfoNumber   +0x0e u16 ExcludeFlags
      +0x10 f32 Position[3]         +0x1c s16 Rotation[9], 1/8192 (DAT_8026c010)
  DrawAScenery (0x800458bc; the paired-singles listing SpeedPS.elf) puts Rotation[0..2],
  [3..5], [6..8] in the bMatrix4's rows 0..2 and Position in row 3, and bWare's matrices take
  row vectors, so a vertex goes to x*row0 + y*row1 + z*row2 + Position. An instance with flag
  0x200 has no matrix at all (its solid's vertices are world space; all 2,061 in L1RA are at
  identity).
- 0x00034104 SceneryTreeNode x n, 0x18 each (TreeCull's culling tree; not needed here).

What the player view draws (SetupSceneryCullInfo 0x8015ad2c, DrawAScenery 0x800458bc)
- ExcludeFlags for the player views (eView 1, 2) = 0x10 | 0x02 | (forward race: 0x08, reverse:
  0x04; TheRaceParameters+4 (0x802f56dc)). An instance is skipped when ((flags & 0xff) ^ 0x60) & Exclude.
  So an instance with 0x02 or 0x10 is never drawn here, one with 0x08 only on reverse races and
  one with 0x04 only on forward races.
- FlipObjectsOnBackwardsTrack (0x80045ed0): on a reverse race every 0x400 instance has its
  rotation multiplied by diag(-1, 1, 1) -- Rotation[0], [3], [6] negated.
So each file's batches are laid out in three runs that the index records: [always], [forward
races only], [reverse races only]; a 0x400 instance goes into the forward run as it is and into
the reverse run flipped.

The LODs (DrawAScenery 0x800458bc): R = Radius + 4.0 (DAT_8026bffc), d the distance from the
view (SceneryCullInfo +0x94) to the instance's Position; P = R * H / (d - R) (H = SceneryCullInfo
+0xb4, the view's 256 / tan(fov / 2); P = H when d - R <= R; P = 0 behind the view). P < 2 draws
nothing; else model i for the first i with P >= FarClipSize[i] whose model is loaded, none if no
i passes (6,566 L1RA instances have only (16, 0, 0, 0): gone under 16 px).
PORT: per instance would be thousands of draws, so each LOD's distance band, d in (lo, hi] with
d = R + R * H / T at H = LOD_H, rounded to the LADDER, goes with the instance's CELL (by its box's
centre) into one group: (run, cell, lo, hi). The batches go group by group, and each file ends with
the group table (header +0x3c, see GROUP_*) that trackworld.c draws from: a group is drawn when
its box is in view and the camera's distance to the box's nearest point, times LOD_H / H, is in
(lo, hi]. The nearest point keeps every instance at retail's detail or finer.

The views' own bits (SetupSceneryCullInfo 0x8015ad2c): every view excludes 0x10; the player views
(eView 1, 2) 0x02 as well; the reflection view (cull flag 0x800) adds 0x40 and the env views
(eView 10..15, cull flag 0x1000) 0x20 -- and since the test is ((flags & 0xff) ^ 0x60) & Exclude,
those two draw only the instances that HAVE 0x40 / 0x20 (L1RA: 8,658 of the 12,504 with an env
model). The env views' Exclude also gets 0x100, and DrawAScenery lifts an instance with 0x100 by
DAT_8026c014 = 2.0 in z there (its matrix's row 3; a 0x200 instance has none and stays).

The smokeables (TASKS.md #107, docs/retail_smokeables.md)
- A SmokeableSpawner (TRACKB chunk 0x34027, 0x70 each: +4 s16 section, +6 s16 instance) names a
  scenery instance that its VirginSmokeable draws while it stands and hides (ExcludeFlags 0x10)
  once a car knocks it loose (SetSceneryVisibility 0x801a8c28); a spawner FilterSmokeablePerTrack
  drops is hidden for the whole race (SmokeableNotifySceneryLoader 0x801a8420).
- PORT: the sections are packed once for every race of the stream, but each race has its own
  spawners (L1RA: 1,113 instances are some race's, none every race's). So every instance that is
  a spawner in any race of the stream is left out here, and tools/smoke_pack.py packs them
  (TRACKS/<stream>/SMOKE.BIN) for smokeable.c to draw: as a virgin or a smokeable in the races
  that spawn it, as plain scenery in the rest.

The wet road (docs/retail_wet_road.md, TASKS.md #56)
- The reflection view (eView 4, the player's camera, cull flag 0x800) draws SceneryInfo
  NameHash[4] when P >= FarClipSize[4] (+0x20), the instance's matrix with its [10] (m22)
  negated: the model mirrored in z about the instance's Position (a 0x200 instance as it is).
  Those go into runs 3, 4 and 5 (RUN_REFLECT + the player run), the instances with 0x40 by the
  reflection view's exclude rules, banded to the reflection view's far plane (DAT_80266570 =
  450). trackworld.c draws them into the reflection picture only.

The env views (WORLDENVMAP, #100)
- eDisplayFrame (0x8000474c) draws StuffScenery with cull flag 0x1000 into the six env views when
  EnableMinimalEnvMap is 0: SceneryInfo NameHash[5] when P >= FarClipSize[5] (+0x22), at the
  instance's own matrix (+2.0 z for 0x100). Those go into runs 6, 7 and 8 (RUN_ENV + the player
  run), banded as the player LODs are (trackworld.c scales by the env view's H).
- A solid whose part record +0x0c has 0x00400000 (GC eSolid +2 flag 0x40) is a wet road: its
  batches (the player runs) get ROAD_FLAG in their flags, and their textures keep their alpha
  (the wetness, 0 dry .. 221; ps_Model 2 blends road x (2 - a) + reflection x a, a = alpha / 2).

Textures: from the stream's own TPKs first, then Tracks/TEX<race>TRACK.BIN, then
Global/GLOBALB.lzc, then Global/InGameB.lzc (the barriers'; 1,380 of the 1,398 L1RA asks resolved
before InGameB was added; the rest draw as nothing, as
model3d.c does for any missing texture). Each file carries its own (embedded), at --max-texture.

Texture animations (the barriers' neon chevrons, traffic lights, neon signs, water...)
- A texture pack may hold a TextureAnimPack chunk 0xB0300100 (LoaderTexturePack 0x80164360):
  +0x0c the offset of its first sub-chunk from +0x10; +0x10 version (1). Sub-chunk 0x30300102
  holds 0x34-byte TextureAnim records: char[24] name, u32 hash (+0x18), u32 frames (+0x1c),
  u32 fps (+0x20), u32 time base (+0x24: 0 RealTimeFrames, 1 the other counter), +0x28..+0x33
  runtime. Sub-chunk 0x30300103 the frames, 0x10 each (u32 texture hash), record by record.
- UpdateTextureAnimations 0x80164f50 (every eDisplayFrame): f = (int)(fps * ticks / 60) % frames;
  frame texture i shows frame (i + f) % frames's pixels (TextureInfoPlatInterface::SetAnimData).
- Here every frame of an animation any batch uses is packed into that file too (no batch names
  them; model3d.c swaps them in), and TEXANIM.BIN lists the stream's animations:
  header 0x10: "NFTA", u32 version 1, u32 count, u32 0; record 0x50: u32 frames, u32 fps,
  u32 time base, u32 0, u32 frame hash[16] (unused ones 0).

WORLD<race>.NFSX, one for each of the stream's races (little-endian)
  header 0x40: "NFSW", u32 version 1, u32 count, u32 record size 0x40, f32 bbmin[3], bbmax[3],
               char[8] stream ("L1RA"), u32 race, u32 reserved[3]
  record 0x40: char[16] file stem ("A1", "D2.1", "X3_1201"), s32 section number, f32 bbmin[3],
               bbmax[3], u32 file size, u32 vertices, u32 batches, u32 fwdFirst, u32 revFirst
               (batch indices where the forward and reverse runs start)
The region's sections are packed once and named for themselves; a race's own (index-2) section
is "<name>_<race>". A section too big for u16 indices is split into "<stem>.nfsc",
"<stem>.1.nfsc", ...

usage:
    python tools/track_pack.py --out-dir <gamedir>/TRACKS/L1RA [--stream L1RA]
                               [--max-texture 64] [--sections A1,G4] [--force] [-v]
"""
import argparse
import os
import struct
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import scene_pack as sp  # noqa: E402

PC = os.path.join(ROOT, "PC Files")

SECTION_TABLE_TAG = 0x00034107
SECTION_RECORD_SIZE = 0x38
SCENERY_GROUP_TAG = 0x80034100
SCENERY_HEADER_TAG = 0x00034101
SCENERY_INFO_TAG = 0x00034102
SCENERY_INSTANCE_TAG = 0x00034103
SCENERY_INFO_SIZE = 0x48
SCENERY_INSTANCE_SIZE = 0x30
ROT_ONE = 8192.0                       # DAT_8026c010 = 1/8192
NO_MODEL = (0, 0xBE43EDBB, 0x72923C81)  # LoaderScenery's skipped hashes
# SkyRender.cpp: NotifySkyLoader 0x80177220 -> SkyInitModel 0x80177054 takes the SKYDOME solid
# (0xbe43edbb; Z0 = 2600 in L1RA) and its scenery instance's matrix, and StuffSky 0x801772c0
# draws it at that place (eViewPlatInterface::Render) -- so it is packed apart, as SKY_<race>
# (section 2600), with the race's own TEX<race>TRACK.BIN sky textures first. 0x72923c81 is the
# sky's envmap model (the car reflections' view), not in any L1R? stream: not packed.
SKYDOME = 0xBE43EDBB
SKY_SECTION = 2600
SKY_MAX_TEXTURE = 128

INST_NOT_PLAYER = 0x02 | 0x10          # SetupSceneryCullInfo's player-view bits
INST_REVERSE_ONLY = 0x08               # excluded on forward races
INST_FORWARD_ONLY = 0x04               # excluded on reverse races
INST_NO_MATRIX = 0x200
INST_FLIP_ON_REVERSE = 0x400           # FlipObjectsOnBackwardsTrack

RUN_ALWAYS, RUN_FORWARD, RUN_REVERSE = 0, 1, 2
RUN_REFLECT = 3                        # + the run above: the reflection view's (3, 4, 5)
RUN_ENV = 6                            # + the run above: the env views' (6, 7, 8)
NUM_RUNS = 9
VIEW_PLAYER, VIEW_REFLECT, VIEW_ENV = 0, 1, 2
VIEW_EXCLUDE = (0x02 | 0x10, 0x10 | 0x40, 0x10 | 0x20)  # SetupSceneryCullInfo, less the direction
ENV_LIFT = 2.0                         # DAT_8026c014: a 0x100 instance's z in the env views
INST_ENV_LIFT = 0x100
REFLECT_FAR = 450.0                    # DAT_80266570: views 4 / 5's far plane
SOLID_WET_ROAD = 0x00400000            # part record +0x0c (GC eSolid +2 0x40)
ROAD_FLAG = 0x80000000                 # in a batch's flags: draw with the reflection

# The LOD groups (see the docstring). LOD_H: the H the bands are worked out at (fov 80 degrees);
# trackworld.c scales the camera's distance by LOD_H / H. LADDER: the band edges, 25% apart.
LOD_H = 256.0 / 0.8390996        # 256 / tan(40 degrees)
LOD_RADIUS_PAD = 4.0             # DAT_8026bffc
LOD_MIN_PIXELS = 2               # P < 2: not drawn
CELL = 64.0
LADDER = [0.0] + [16.0 * 1.25 ** k for k in range(32)] + [float("inf")]
GROUP_FAR = 1.0e9                # an open band's far edge
GROUP_MAGIC = b"GRPS"
GROUP_RECORD = "<6f2fHHBB2x"     # bbmin[3] bbmax[3] lo hi firstBatch numBatches run kind
# A group's kind, for WorldLOD 0 / 1's swap (Speed.exe 0x40a580 sets 0x736128 = 2; DrawAScenery
# 0x445ec0 then draws, for a LOD-0 pick in the player view, the first loaded model of [1..3]
# instead, at any distance): KIND_ALWAYS drawn either way; KIND_NORMAL a LOD-0 band that has such a
# model (not drawn with the swap); KIND_EXTEND that model's own band right after it (with the swap
# its near edge is 0, the LOD-0 band's start); KIND_SWAP that model over the LOD-0 band when its own
# band is not the next one (drawn only with the swap). trackworld.c reads it.
KIND_ALWAYS, KIND_NORMAL, KIND_EXTEND, KIND_SWAP = 0, 1, 2, 3
MAX_VERTS = 65535

TEXANIM_TAG = 0xB0300100
TEXANIM_MAX_FRAMES = 16
TEXANIM_FILE = "TEXANIM.BIN"

INDEX_MAGIC = b"NFSW"
INDEX_VERSION = 1
INDEX_RECORD_SIZE = 0x40


def section_name(n):
    return "%s%d" % (chr(ord("A") - 1 + n // 100), n % 100)


FILE_REGION, FILE_TRACK = 1, 2           # TrackStreamingSection file indices (see above)


def read_section_table(trackb):
    """[(name, number, file index, offset, length)] for the sections in the streams (index 1, 2)."""
    for c, p, s in sp.kids(trackb, 0, len(trackb)):
        if c == SECTION_TABLE_TAG:
            out = []
            for r in range(1, s // SECTION_RECORD_SIZE):
                b = p + r * SECTION_RECORD_SIZE
                name = trackb[b:b + 8].split(b"\0")[0].decode("ascii")
                num, _hi, _z, fi, off, ln = struct.unpack_from("<HH4I", trackb, b + 8)
                if fi in (FILE_REGION, FILE_TRACK):
                    out.append((name, num, fi, off, ln))
            return out
    raise SystemExit("TRACKB has no section table (0x34107)")


def stream_sizes(trackb):
    """0x34108: the sizes of {TRACKB's resident part, the region stream, the per-track stream}."""
    for c, p, s in sp.kids(trackb, 0, len(trackb)):
        if c == 0x00034108:
            return struct.unpack_from("<3I", trackb, p)
    raise SystemExit("TRACKB has no 0x34108")


def stream_races(pc, stream_size):
    """{race: TRACKB bytes} for every TRACKB whose region stream is `stream_size` bytes."""
    tdir = sp.find_ci(pc, "Tracks")
    out = {}
    for fn in sorted(os.listdir(tdir)):
        u = fn.upper()
        if u.startswith("TRACKB") and u.endswith(".LZC") and u[6:-4].isdigit():
            d = sp.load_lzc(os.path.join(tdir, fn))
            if stream_sizes(d)[1] == stream_size:
                out[int(u[6:-4])] = d
    return out


SCENERY_HEADER_TAG = 0x00034101


class Info(tuple):
    """A SceneryInfo: the six NameHashes, with .clip (FarClipSize[4]) and .radius."""

    def __new__(cls, d, b):
        t = super().__new__(cls, struct.unpack_from("<6I", d, b))
        t.clip = struct.unpack_from("<4h", d, b + 0x18)
        t.clip4 = struct.unpack_from("<h", d, b + 0x20)[0]
        t.clip5 = struct.unpack_from("<h", d, b + 0x22)[0]
        t.radius = struct.unpack_from("<f", d, b + 0x44)[0]
        return t


def ladder_index(dist):
    """The LADDER edge nearest `dist` (by ratio)."""
    if dist <= 0.0:
        return 0
    if dist == float("inf"):
        return len(LADDER) - 1
    best, err = 1, None
    for k in range(1, len(LADDER) - 1):
        e = abs(np.log(dist / LADDER[k]))
        if err is None or e < err:
            best, err = k, e
    return best


def lod_bands(info, have):
    """DrawAScenery's choice as distance bands at LOD_H: [(model hash, lo, hi)] as LADDER
    indices, the model drawn for lo < d <= hi. `have(h)`: the model is loaded (retail passes
    over a null one to the next i)."""
    r = info.radius + LOD_RADIUS_PAD

    def far(t):   # the largest d with P >= t
        return r + r * LOD_H / max(t, LOD_MIN_PIXELS)
    out, lo = [], 0.0
    for i in range(4):
        h = info[i]
        if h in NO_MODEL or not have(h):
            continue
        hi = far(info.clip[i])
        if hi > lo:
            a, b = ladder_index(lo), ladder_index(hi)
            if b > a:
                out.append((h, a, b))
            lo = hi
        if info.clip[i] <= LOD_MIN_PIXELS:
            break   # every later model is passed over
    return out


def lod_kinds(info, bands, have):
    """`bands` (lod_bands) as [(model hash, lo, hi, kind)] with WorldLOD's swap (GROUP_RECORD's
    kinds): the LOD-0 band's swap model is the first loaded of NameHash[1..3]."""
    out = [(h, a, b, KIND_ALWAYS) for h, a, b in bands]
    if not bands or bands[0][0] != info[0]:
        return out   # model 0 is never picked
    alt = next((info[i] for i in range(1, 4) if info[i] not in NO_MODEL and have(info[i])), None)
    if alt is None or alt == info[0]:
        return out   # nothing to swap to: model 0 stays
    h0, a0, b0, _ = out[0]
    out[0] = (h0, a0, b0, KIND_NORMAL)
    if len(out) > 1 and out[1][0] == alt and out[1][1] == b0:
        out[1] = (alt, out[1][1], out[1][2], KIND_EXTEND)
    else:
        out.append((alt, a0, b0, KIND_SWAP))
    return out


def read_scenery(d, numbers=None):
    """[(infos, instances)] of a section's scenery groups.

    `numbers`, when a list, gets each group's own section number: LoaderScenery (0x800447a0)
    files each 0x34101 ScenerySectionHeader in ScenerySectionHeaderTable by the u32 at +0xc of its
    16-aligned data, not by the stream table's number. L1RA's X99 (2499) holds ~100 small groups
    filed as 1316, 1249, 1023, ... -- sections the visibility lists name that the stream table has
    no entry for (backdrop buildings beside the roads)."""
    groups = []
    for c, p, s in sp.kids(d, 0, len(d)):
        if c != SCENERY_GROUP_TAG:
            continue
        ch = {cc: (pp, zz) for cc, pp, zz in sp.kids(d, p, p + s)}
        if SCENERY_INFO_TAG not in ch or SCENERY_INSTANCE_TAG not in ch:
            continue
        if numbers is not None:
            num = None
            if SCENERY_HEADER_TAG in ch:
                hp, hz = ch[SCENERY_HEADER_TAG]
                hs = (hp - 8 + 0x17) & ~0xF   # LoaderScenery: (chunk + 0x17) & ~0xf
                if hs + 0x10 <= hp + hz:
                    num = struct.unpack_from("<I", d, hs + 0xC)[0]
            numbers.append(num)
        ip, iz = ch[SCENERY_INFO_TAG]
        infos = [Info(d, ip + i * SCENERY_INFO_SIZE) for i in range(iz // SCENERY_INFO_SIZE)]
        np_, nz = ch[SCENERY_INSTANCE_TAG]
        st = (np_ - 8 + 0x17) & ~0xF   # the same 16 alignment LoaderScenery applies
        insts = []
        for i in range((nz - (st - np_)) // SCENERY_INSTANCE_SIZE):
            b = st + i * SCENERY_INSTANCE_SIZE
            idx, fl = struct.unpack_from("<hH", d, b + 0xC)
            bb = struct.unpack_from("<6h", d, b)
            insts.append((idx, fl, struct.unpack_from("<3f", d, b + 0x10),
                          struct.unpack_from("<9h", d, b + 0x1C),
                          ((bb[0] + bb[3]) * 0.5, (bb[1] + bb[4]) * 0.5)))
        groups.append((infos, insts))
    return groups


def nearest_model(info):
    for h in info[:4]:
        if h not in NO_MODEL:
            return h
    return None


def runs_for(fl, view=VIEW_PLAYER):
    """The runs an instance is baked into for `view`, as (run, flipped); add RUN_REFLECT / RUN_ENV
    for those views. DrawAScenery's ((flags & 0xff) ^ 0x60) & Exclude."""
    lo = fl & 0xFF
    if ((lo ^ 0x60) & VIEW_EXCLUDE[view]) or (lo & INST_FORWARD_ONLY and lo & INST_REVERSE_ONLY):
        return []
    fwd = not lo & INST_REVERSE_ONLY
    rev = not lo & INST_FORWARD_ONLY
    if fl & INST_FLIP_ON_REVERSE and not fl & INST_NO_MATRIX:
        return ([(RUN_FORWARD, False)] if fwd else []) + ([(RUN_REVERSE, True)] if rev else [])
    if fwd and rev:
        return [(RUN_ALWAYS, False)]
    return [(RUN_FORWARD, False)] if fwd else [(RUN_REVERSE, False)]


def reflect_band(info, have):
    """DrawAScenery for the reflection view: (model, lo, hi) for NameHash[4] drawn while
    P >= FarClipSize[4], to the view's far plane; None if it has none."""
    h = info[4]
    if h in NO_MODEL or not have(h):
        return None
    r = info.radius + LOD_RADIUS_PAD
    hi = min(r + r * LOD_H / max(info.clip4, LOD_MIN_PIXELS), REFLECT_FAR + r)
    b = ladder_index(hi)
    return (h, 0, b) if b > 0 else None


def env_band(info, have):
    """DrawAScenery for the env views: (model, lo, hi) for NameHash[5] drawn while
    P >= FarClipSize[5], at LOD_H (trackworld.c scales by the env view's own H)."""
    h = info[5]
    if h in NO_MODEL or not have(h):
        return None
    r = info.radius + LOD_RADIUS_PAD
    b = ladder_index(r + r * LOD_H / max(info.clip5, LOD_MIN_PIXELS))
    return (h, 0, b) if b > 0 else None


def place(solid, fl, pos, rot, flipped, mirror=False, lift=0.0):
    """The solid's vertices in world space, as an (n, 6) array: x y z r g b, and its uvs.
    `mirror`: the reflection view's matrix (m22 negated, DrawAScenery 0x800458bc); `lift`: added
    to the matrix's z (the env views' 0x100 instances)."""
    v = np.array([q[:3] for q in solid["verts"]], np.float64)
    if not fl & INST_NO_MATRIX:
        m = np.array(rot, np.float64).reshape(3, 3) / ROT_ONE
        if flipped:
            m[:, 0] = -m[:, 0]
        if mirror:
            m[2, 2] = -m[2, 2]
        v = v @ m + np.array(pos) + np.array([0.0, 0.0, lift])
    col = np.array([q[3] for q in solid["verts"]], np.uint32)
    rgb = np.stack([(col >> 16) & 0xFF, (col >> 8) & 0xFF, col & 0xFF], 1) / 255.0
    uv = np.array([(q[4], -q[5]) for q in solid["verts"]], np.float64)  # V negated (car_pack)
    return np.concatenate([v, rgb, uv], 1)


class Part:
    def __init__(self):
        self.verts = []
        self.nverts = 0
        self.groups = {}   # (run, texHash, flags) -> [indices]


SPAWNER_TAG = 0x00034027
SPAWNER_SIZE = 0x70


def smokeable_spawners(trackb):
    """TRACKB's SmokeableSpawners (chunk 0x34027, 16-aligned): [(section, instance, record)]."""
    out = []

    def walk(lo, hi):
        for c, p, s in sp.kids(trackb, lo, hi):
            if p + s > hi:
                break
            if c & 0x80000000:
                walk(p, p + s)
            elif c == SPAWNER_TAG:
                q = (p + 15) & ~15
                for i in range((p + s - q) // SPAWNER_SIZE):
                    r = trackb[q + i * SPAWNER_SIZE:q + (i + 1) * SPAWNER_SIZE]
                    sec, idx = struct.unpack_from("<hh", r, 4)
                    out.append((sec, idx, r))
    walk(0, len(trackb))
    return out


def bake_section(groups, solids, missing, pick=None, skip=()):
    """The section's placed geometry as a list of Parts (each within u16 indices), grouped by
    (run, cell, lo, hi) (see the docstring). `pick`: one model for every distance instead (the
    sky). `skip`: the instance indices left out (the smokeables, tools/smoke_pack.py)."""
    items = []
    last = len(LADDER) - 1

    def have(h, count=True):
        so = solids.get(h)
        if so is None or "verts" not in so:
            if count:
                missing[h] = missing.get(h, 0) + 1
            return False
        return True
    for infos, insts in groups:
        for ii, (idx, fl, pos, rot, ctr) in enumerate(insts):
            if idx < 0 or idx >= len(infos) or ii in skip:
                continue
            if pick:
                h = pick(infos[idx])
                bands = [(h, 0, last, KIND_ALWAYS)] if h is not None and have(h) else []
            else:
                bands = lod_kinds(infos[idx], lod_bands(infos[idx], have), lambda h: have(h, False))
            cell = (int(np.floor(ctr[0] / CELL)), int(np.floor(ctr[1] / CELL)))
            for h, lo, hi, kind in bands:
                so = solids[h]
                if not so["verts"]:
                    continue   # a solid with an empty mesh draws nothing
                for run, flipped in runs_for(fl):
                    items.append(((run, cell, lo, hi, kind), so, fl, pos, rot, flipped))
            rb = None if pick else reflect_band(infos[idx], lambda h: have(h, False))
            if rb and solids[rb[0]]["verts"]:
                for run, flipped in runs_for(fl, VIEW_REFLECT):
                    items.append(((RUN_REFLECT + run, cell, rb[1], rb[2], KIND_ALWAYS), solids[rb[0]], fl, pos, rot, flipped))
            eb = None if pick else env_band(infos[idx], lambda h: have(h, False))
            if eb and solids[eb[0]]["verts"]:
                for run, flipped in runs_for(fl, VIEW_ENV):
                    items.append(((RUN_ENV + run, cell, eb[1], eb[2], KIND_ALWAYS), solids[eb[0]], fl, pos, rot, flipped))
    items.sort(key=lambda t: t[0])
    parts = [Part()]
    for g, so, fl, pos, rot, flipped in items:
        n = len(so["verts"])
        if parts[-1].nverts + n > MAX_VERTS:
            parts.append(Part())
        pt = parts[-1]
        base = pt.nverts
        refl = g[0] >= RUN_REFLECT
        env = g[0] >= RUN_ENV
        lift = ENV_LIFT if env and fl & INST_ENV_LIFT else 0.0
        pt.verts.append(place(so, fl, pos, rot, flipped, mirror=refl and not env, lift=lift))
        pt.nverts += n
        ind = so["indices"]
        road = ROAD_FLAG if not refl and so.get("flags", 0) & SOLID_WET_ROAD else 0
        for (first, count, slot, sflags, _mat) in so["subsets"]:
            th = so["textures"][slot] if slot < len(so["textures"]) else 0
            pt.groups.setdefault((g, th, sflags | road), []).extend(i + base for i in ind[first:first + count])
    return [p for p in parts if p.nverts]


class TextureSource:
    """Texture hash -> RGBA, looked up lazily over the stream's TPK sections, then the extras."""

    def __init__(self, maxdim):
        self.maxdim = maxdim
        self.have = {}
        self.sources = []   # callables that return a buffer holding TPKs

    def index(self, wanted):
        for get in self.sources:
            todo = wanted - set(self.have)
            if not todo:
                break
            buf = get()
            found = {}
            sp.load_tpk(buf, found)
            for th in todo & set(found):
                name, w, h, img, rec = found[th]
                self.have[th] = (name, w, h, sp.box_downscale(img, self.maxdim), rec)


def load_anims(buf, out):
    """Every TextureAnimPack in `buf` (any depth): out[base hash] = (name, fps, time base, frames)."""
    def walk(p, q):
        while p + 8 <= q:
            cid, size = struct.unpack_from("<II", buf, p)
            if size > q - p - 8:
                return
            if cid == TEXANIM_TAG:
                ch = buf[p:p + 8 + size]
                off = struct.unpack_from("<I", ch, 0xc)[0]
                rec_size = struct.unpack_from("<I", ch, off + 0x14)[0]
                ent = rec_size + off + 0x10 + 0x10
                for k in range(rec_size // 0x34):
                    r = off + 0x18 + k * 0x34
                    name = ch[r:r + 0x18].split(b"\0")[0].decode("latin1")
                    h, nf, fps, tb = struct.unpack_from("<4I", ch, r + 0x18)
                    frames = [struct.unpack_from("<I", ch, ent + 16 * j)[0] for j in range(nf)]
                    ent += 16 * nf
                    if 1 < nf <= TEXANIM_MAX_FRAMES:
                        out.setdefault(h, (name, fps, tb, frames))
            elif cid & 0x80000000 and size:
                walk(p + 8, p + 8 + size)
            p += 8 + size
    walk(0, len(buf))


def encode_part(pt, textures, unresolved, anim_frames=None):
    tex_order, tex_index = [], {}
    batches, indices = [], []
    keys = sorted(pt.groups)
    run_first = [None] * NUM_RUNS
    grp = []   # [group key, first batch, count]
    for key in keys:
        g, th, sflags = key
        run = g[0]
        if run_first[run] is None:
            run_first[run] = len(batches)
        if not grp or grp[-1][0] != g:
            grp.append([g, len(batches), 0])
        grp[-1][2] += 1
        ti = -1
        if th in textures:
            if th not in tex_index:
                tex_index[th] = len(tex_order)
                tex_order.append(th)
            ti = tex_index[th]
        elif th:
            unresolved[th] = unresolved.get(th, 0) + 1
        ind = pt.groups[key]
        batches.append((len(indices), len(ind), ti, sflags))
        indices.extend(ind)
    # An animated texture's other frames, which no batch names (model3d.c swaps them in).
    for th in list(tex_order):
        for f in (anim_frames or {}).get(th, ()):
            if f in textures and f not in tex_index:
                tex_index[f] = len(tex_order)
                tex_order.append(f)
    nb = len(batches)
    # The reflection and env runs (3..8) sort after the player runs: the index's fallback ranges
    # stop there.
    refl_first = next((run_first[k] for k in range(RUN_REFLECT, NUM_RUNS) if run_first[k] is not None), nb)
    fwd_first = run_first[1] if run_first[1] is not None else (run_first[2] if run_first[2] is not None else refl_first)
    rev_first = run_first[2] if run_first[2] is not None else refl_first
    # PORT: a wet-road solid's batch whose texture has no alpha usage (AlphaUsageType +0x55 0:
    # the crowd and flag people some road solids carry, alpha 255) has no wetness map; retail
    # would give it a = 0.5. Drawn dry here.
    for k in range(nb):
        fi, ic, ti, fl = batches[k]
        if fl & ROAD_FLAG and (ti < 0 or textures[tex_order[ti]][4][0x55] == 0):
            batches[k] = (fi, ic, ti, fl & ~ROAD_FLAG)
    wet = {batches[k][2] for k in range(nb) if batches[k][3] & ROAD_FLAG and batches[k][2] >= 0}
    v = np.concatenate(pt.verts, 0).astype(np.float32)
    bbmin, bbmax = v[:, :3].min(0).tolist(), v[:, :3].max(0).tolist()
    entries, blob = [], bytearray()
    for ti_, th in enumerate(tex_order):
        name, w, h, img, rec = textures[th]
        # A wet road's texture keeps its alpha: there it is the wetness, not coverage.
        if rec[0x56] == 0 and rec[0x55] != 1 and ti_ not in wet:
            img = img.copy()   # opaque, no punch-through: the alpha is not coverage (scene_pack)
            img[..., 3] = 255
        # PORT: the PICA200 tiles textures in 8x8 blocks, so a side under 8 (a 64x4 strip) is
        # repeated up to 8; the UVs are unchanged, so it samples the same.
        if img.shape[0] < 8:
            img = np.repeat(img, 8 // img.shape[0], 0)
        if img.shape[1] < 8:
            img = np.repeat(img, 8 // img.shape[1], 1)
        fmt, px, maxlvl = sp.encode_texture_chain(img)
        entries.append((th, img.shape[1], img.shape[0], fmt | (maxlvl << 8), len(blob),
                        sp.texture_material(rec)))
        blob += px
    body = bytearray()
    for th, w, h, fmt, off, mat in entries:
        body += struct.pack("<IHHHHI", th, w, h, fmt, mat, off)
    for (fi, ic, ti, fl) in batches:
        body += struct.pack("<IIiI", fi, ic, ti, fl)
    body += v.astype("<f4").tobytes()
    ib = np.array(indices, "<u2").tobytes()
    body += ib + b"\0" * (-len(ib) % 4)
    tex_off = 0x40 + len(body)
    body += blob
    body += b"\0" * (-len(body) % 4)
    grp_off = 0x40 + len(body)
    body += struct.pack("<4sI", GROUP_MAGIC, len(grp))
    ia = np.array(indices, np.int64)
    for (run, _cell, lo, hi, kind), fb, nbt in grp:
        a0, a1 = batches[fb][0], batches[fb + nbt - 1][0] + batches[fb + nbt - 1][1]
        gv = v[np.unique(ia[a0:a1]), :3]
        body += struct.pack(GROUP_RECORD, *gv.min(0).tolist(), *gv.max(0).tolist(), LADDER[lo],
                            LADDER[hi] if hi < len(LADDER) - 1 else GROUP_FAR, fb, nbt, run, kind)
    hdr = struct.pack("<4sIIIII3f3fIIII", b"NFSC", sp.NFSC_VERSION, len(entries), len(batches),
                      len(v), len(indices), *bbmin, *bbmax, tex_off, len(blob), sp.SHADING_BAKED, grp_off)
    return hdr + bytes(body), dict(verts=len(v), batches=nb, fwd=fwd_first, rev=rev_first,
                                   bbmin=bbmin, bbmax=bbmax, tex=len(entries), groups=len(grp))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pc", default=PC)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--stream", default="L1RA")
    ap.add_argument("--max-texture", type=int, default=64)
    ap.add_argument("--sections", help="comma-separated names (default: every section)")
    ap.add_argument("-v", "--verbose", action="store_true")
    ap.add_argument("--force", action="store_true", help="pack even when the indices are newer than their inputs")
    a = ap.parse_args()

    region_path = sp.find_ci(a.pc, "Tracks/STREAM%s.BUN" % a.stream)
    races = stream_races(a.pc, os.path.getsize(region_path))
    if not races:
        raise SystemExit("no TRACKB addresses STREAM%s.BUN" % a.stream)
    first = min(races)

    def track_path(race):
        return sp.find_ci(a.pc, "Tracks/STREAM%s_%d.BUN" % (a.stream, race))

    # PORT: a full stream takes minutes, so skip when every index is newer than everything it is
    # made from (the streams, the TRACKBs, this packer and its helpers).
    worlds = [os.path.join(a.out_dir, "WORLD%d.NFSX" % r) for r in races]
    if not a.force and not a.sections and all(os.path.isfile(w) for w in worlds) and \
            os.path.isfile(os.path.join(a.out_dir, TEXANIM_FILE)):
        inputs = [region_path, os.path.abspath(__file__), os.path.abspath(sp.__file__)]
        for r in races:
            inputs.append(sp.find_ci(a.pc, "Tracks/TRACKB%d.lzc" % r))
            if stream_sizes(races[r])[2]:
                inputs.append(track_path(r))
        if min(os.path.getmtime(w) for w in worlds) >= max(os.path.getmtime(p) for p in inputs):
            print("%s: WORLD*.NFSX are up to date (--force packs them again)" % a.stream)
            return 0

    with open(region_path, "rb") as f:
        region = f.read()

    # The region's sections (index 1) are the same in every race's table (checked here); each race
    # adds its own index-2 section from STREAM<region>_<race>.BUN.
    shared = [t for t in read_section_table(races[first]) if t[2] == FILE_REGION]
    own = {}      # race -> [(stem, num, bytes)]
    for r, tb in races.items():
        tab = read_section_table(tb)
        if [t for t in tab if t[2] == FILE_REGION] != shared:
            raise SystemExit("TRACKB%d's region sections differ from TRACKB%d's" % (r, first))
        mine = [t for t in tab if t[2] == FILE_TRACK]
        if mine:
            with open(track_path(r), "rb") as f:
                tr = f.read()
            own[r] = [("%s_%d" % (n, r), num, tr[off:off + ln]) for n, num, _fi, off, ln in mine]
        else:
            own[r] = []
    sections = [(n, num, region[off:off + ln]) for n, num, _fi, off, ln in shared]
    for r in sorted(own):
        sections += own[r]
    print("%s: races %s; %d region sections, %d per-race" % (
        a.stream, " ".join(map(str, sorted(races))), len(shared), sum(len(v) for v in own.values())))

    # Every solid in the streams by hash: props are instanced from library sections (X0 = 2400).
    # The region's come first; a race's own section adds its solids after them.
    # A solid whose mesh does not fit its leaves is left out and named (one in L1RX's Z2 claims
    # 0xffffb004 vertices); its instances then count as missing models below.
    solids, scenery, stems_of = {}, {}, {}
    for stem, num, d in sections:
        bad = []
        for h, so in sp.parse_solids(d, by_hash=True, bad=bad).items():
            solids.setdefault(h, so)
        for so in bad:
            print("  %s: solid %s's mesh does not fit its leaves -- left out" % (stem, so.get("name", "?")))
        nums = []
        g = read_scenery(d, nums)
        # Each group under its own header's number (LoaderScenery); a group whose number differs
        # from the stream table's is packed apart as <stem>_<number>.
        by = {}
        for grp, hn in zip(g, nums):
            by.setdefault(hn if hn else num, []).append(grp)
        for hn in sorted(by, key=lambda x: (x != num, x)):
            st = stem if hn == num else "%s_%d" % (stem, hn)
            scenery[st] = (hn, by[hn])
            stems_of.setdefault(stem, []).append(st)
    want = set(a.sections.split(",")) if a.sections else None
    names = [st for s0, *_ in sections for st in stems_of.get(s0, [])
             if want is None or st in want or s0 in want]
    print("%d solids, %d sections with scenery, packing %d" % (len(solids), len(scenery), len(names)))

    # The smokeables' instances: every race's spawners, by section number (see the docstring).
    smoke = {}
    for r in races:
        for sec, idx, _rec in smokeable_spawners(races[r]):
            smoke.setdefault(sec, set()).add(idx)
    print("%d smokeable instances left for smoke_pack.py" % sum(len(v) for v in smoke.values()))

    missing = {}
    baked = {}
    need = set()
    for n in names:
        hn, groups = scenery[n]
        skip = smoke.get(hn, ()) if len(groups) == 1 else ()
        parts = bake_section(groups, solids, missing, skip=skip)
        baked[n] = parts
        for pt in parts:
            need.update(k[1] for k in pt.groups if k[1])

    tex = TextureSource(a.max_texture)
    for _st, _num, d in sections:
        tex.sources.append(lambda d=d: d)

    cache = {}

    def extra(rel):
        def get():
            if rel not in cache:
                try:
                    path = sp.find_ci(a.pc, rel)
                except SystemExit:
                    cache[rel] = b""
                    return b""
                raw = open(path, "rb").read()
                cache[rel] = sp.jdlz_block(raw) if path.lower().endswith(".lzc") else raw
            return cache[rel]
        return get
    for r in sorted(races):
        tex.sources.append(extra("Tracks/TEX%dTRACK.BIN" % r))
    tex.sources.append(extra("Global/GLOBALB.lzc"))
    # The track-specific barrier sections (Z1, Z3, ...) use InGameB's textures (loaded in every race:
    # LoadGlobalAChunks / InGameB). Without it race 1003's Z3 drew 7 of its textures as nothing.
    tex.sources.append(extra("Global/InGameB.lzc"))
    # The texture animations in all of them; every frame of one a batch uses is wanted too.
    anims = {}
    for get in tex.sources:
        load_anims(get(), anims)
    used = {h: an for h, an in anims.items() if need & set(an[3])}
    anim_frames = {}
    for _name, _fps, _tb, frames in used.values():
        for f in frames:
            anim_frames[f] = frames
        need.update(frames)
    tex.index(need)
    print("texture animations: %d in the sources, %d used (%s)" % (
        len(anims), len(used), " ".join(sorted(an[0] for an in used.values()))))
    print("textures: %d wanted, %d found" % (len(need), len(need & set(tex.have))))

    os.makedirs(a.out_dir, exist_ok=True)
    unresolved = {}
    records = {}
    changed = 0
    for n in names:
        num = scenery[n][0]
        recs = []
        for k, pt in enumerate(baked[n]):
            stem = n if k == 0 else "%s.%d" % (n, k)
            assert len(stem) < 16, stem
            blob, info = encode_part(pt, tex.have, unresolved, anim_frames)
            if sp.write_if_changed(os.path.join(a.out_dir, stem + ".nfsc"), blob):
                changed += 1
            recs.append((stem, num, info, len(blob)))
            if a.verbose:
                print("  %-10s v=%-6d batches=%-4d groups=%-4d fwd@%d rev@%d tex=%d %d bytes" % (
                    stem, info["verts"], info["batches"], info["groups"], info["fwd"], info["rev"],
                    info["tex"], len(blob)))
        records[n] = recs

    # The sky, once for each race (its textures are the race's own).
    sky_groups = [g for st, (num, gs) in scenery.items() for g in gs
                  if any(inf[0] == SKYDOME for inf in g[0])]
    sky_parts = []
    for g in sky_groups:
        sky_parts += bake_section([g], solids, missing, pick=lambda inf: SKYDOME if inf[0] == SKYDOME else None)
    sky_recs = {}
    if sky_parts and not a.sections:
        sky_need = set(k[1] for pt in sky_parts for k in pt.groups if k[1])
        for r in sorted(races):
            st = TextureSource(SKY_MAX_TEXTURE)
            st.sources.append(extra("Tracks/TEX%dTRACK.BIN" % r))
            st.sources.append(extra("Global/GLOBALB.lzc"))
            for _st, _num, d in sections:
                st.sources.append(lambda d=d: d)
            st.index(sky_need)
            stem = "SKY_%d" % r
            blob, info = encode_part(sky_parts[0], st.have, unresolved)
            if sp.write_if_changed(os.path.join(a.out_dir, stem + ".nfsc"), blob):
                changed += 1
            sky_recs[r] = [(stem, SKY_SECTION, info, len(blob))]
        print("sky: %d vertices, %d of %d textures found (race %d)" % (
            sky_recs[min(races)][0][2]["verts"], len(sky_need & set(st.have)), len(sky_need), r))
    else:
        print("sky: no SKYDOME instance in the stream")

    # The animations' table (model3d.c): those with every frame packed somewhere.
    ta = bytearray(struct.pack("<4sIII", b"NFTA", 1, 0, 0))
    n_ta = 0
    for h in sorted(used):
        name, fps, tb, frames = used[h]
        if not all(f in tex.have for f in frames):
            print("  animation %s: %d of %d frames found -- left out" % (
                name, sum(f in tex.have for f in frames), len(frames)))
            continue
        ta += struct.pack("<4I%dI" % TEXANIM_MAX_FRAMES, len(frames), fps, tb, 0,
                          *(frames + [0] * (TEXANIM_MAX_FRAMES - len(frames))))
        n_ta += 1
    struct.pack_into("<I", ta, 8, n_ta)
    if not a.sections:
        sp.write_if_changed(os.path.join(a.out_dir, TEXANIM_FILE), bytes(ta))

    shared_stems = [st for n, *_ in shared for st in stems_of.get(n, []) if st in records]
    for r in sorted(races):
        mine = [st for s0, *_ in own[r] for st in stems_of.get(s0, []) if st in records]
        rs = [x for n in shared_stems + mine for x in records[n]]
        rs += sky_recs.get(r, [])
        lo = [min(x[2]["bbmin"][i] for x in rs) for i in range(3)] if rs else [0] * 3
        hi = [max(x[2]["bbmax"][i] for x in rs) for i in range(3)] if rs else [0] * 3
        idx = bytearray(struct.pack("<4sIII3f3f8s4I", INDEX_MAGIC, INDEX_VERSION, len(rs),
                                    INDEX_RECORD_SIZE, *lo, *hi, a.stream.encode("ascii"), r, 0, 0, 0))
        for stem, num, info, size in rs:
            idx += struct.pack("<16si3f3fIIIII", stem.encode("ascii"), num, *info["bbmin"], *info["bbmax"],
                               size, info["verts"], info["batches"], info["fwd"], info["rev"])
        assert len(idx) == 0x40 + len(rs) * INDEX_RECORD_SIZE
        # Written even when unchanged, so its time marks this pack as up to date.
        with open(os.path.join(a.out_dir, "WORLD%d.NFSX" % r), "wb") as f:
            f.write(bytes(idx))
    allrecs = [x for v in records.values() for x in v] + [x for v in sky_recs.values() for x in v]
    print("%d files (%d changed), %.1f MB, %d vertices, %d batches in %d LOD groups; %d indices" % (
        len(allrecs), changed, sum(x[3] for x in allrecs) / 1e6, sum(x[2]["verts"] for x in allrecs),
        sum(x[2]["batches"] for x in allrecs), sum(x[2]["groups"] for x in allrecs), len(races)))
    if missing:
        print("%d model hashes not in the stream (%d instances not drawn)" % (len(missing), sum(missing.values())))
    if unresolved:
        print("%d texture hashes not found (drawn as nothing)" % len(unresolved))
    return 0


if __name__ == "__main__":
    sys.exit(main())
